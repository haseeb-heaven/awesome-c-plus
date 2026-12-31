/*
 * cleveldb — an embedded ordered key-value database (LSM-tree) in Modern C+.
 *
 *   cleveldb <command> [arguments] [options]
 *
 * Engine: cldb.util.hp (CRC32C, varints, buffers, internal keys),
 *         cldb.skiplist.hp (memtable), cldb.wal.hp (write-ahead log),
 *         cldb.sst.hp (bloom filter, blocks, SSTables), cldb.db.hp (LSM DB).
 */
#include "cldb.db.hp"

#define CLDB_VERSION "1.0.0"
#define CLDB_EXIT_OK 0
#define CLDB_EXIT_ERR 1
#define CLDB_EXIT_USAGE 2
#define CLDB_EXIT_NOTFOUND 3
#define CLDB_EXIT_CORRUPT 4

static void emit_bytes(const void *p, size_t n) {
    if (n == 0) return;
    size_t w = fwrite(p, 1, n, stdout);
    if (w != n) {
        /* stdout write failure surfaces through the process exit status */
    }
}

static char *arg_at(char **v, int i) {
    return *(v + i);
}

static void arg_set(char **v, int i, char *val) {
    *(v + i) = val;
}


/* ------------------------------------------------------------------ */
/* CLI option parsing                                                  */
/* ------------------------------------------------------------------ */

static int parse_u64_arg(const char *s, uint64_t *out) {
    if (!s || cldb_byte_at(s, 0) == 0) return 0;
    CPLUS_NULLABLE char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno != 0 || !end || *end != 0) return 0;
    *out = (uint64_t)v;
    return 1;
}

static int parse_size_arg(const char *s, uint64_t *out) {
    if (!s || cldb_byte_at(s, 0) == 0) return 0;
    char buf[64];
    size_t n = strlen(s);
    if (n == 0 || n >= sizeof(buf)) return 0;
    memcpy(buf, s, n + 1);
    uint64_t mult = 1;
    char last = buf[n - 1];
    if (last == 'k' || last == 'K') {
        mult = 1024u;
        buf[n - 1] = 0;
    } else if (last == 'm' || last == 'M') {
        mult = 1024u * 1024u;
        buf[n - 1] = 0;
    } else if (last == 'g' || last == 'G') {
        mult = 1024u * 1024u * 1024u;
        buf[n - 1] = 0;
    }
    uint64_t v = 0;
    if (!parse_u64_arg(buf, &v)) return 0;
    if (v > (uint64_t)1 << 50 || v * mult > (uint64_t)1 << 52) return 0;
    *out = v * mult;
    return 1;
}

class CliOpts {
public:
    size_t write_buffer;
    int has_write_buffer;
    int block_size;
    int has_block_size;
    uint64_t target_file_size;
    int has_target_file;
    uint64_t base_level_size;
    int has_base_level;
    int bloom_bits;
    int has_bloom_bits;
    int no_bloom;
    int max_l0_files;
    int has_max_l0;
    int no_sync;
    int no_flush;
    uint64_t snapshot;
    int has_snapshot;
    int raw;
    int json;
    int keys_only;
    int reverse;
    int limit;
    int has_limit;
    const char *from;
    const char *to;
    int yes;
    int all;
    int keep;
    int verbose;
    int entries;
    int value_size;
    int gets;
    int chunk;
    int force;

    CliOpts() {
        this->write_buffer = 0;
        this->has_write_buffer = 0;
        this->block_size = 0;
        this->has_block_size = 0;
        this->target_file_size = 0;
        this->has_target_file = 0;
        this->base_level_size = 0;
        this->has_base_level = 0;
        this->bloom_bits = 0;
        this->has_bloom_bits = 0;
        this->no_bloom = 0;
        this->max_l0_files = 0;
        this->has_max_l0 = 0;
        this->no_sync = 0;
        this->no_flush = 0;
        this->snapshot = 0;
        this->has_snapshot = 0;
        this->raw = 0;
        this->json = 0;
        this->keys_only = 0;
        this->reverse = 0;
        this->limit = 0;
        this->has_limit = 0;
        this->from = (const char *)0;
        this->to = (const char *)0;
        this->yes = 0;
        this->all = 0;
        this->keep = 0;
        this->verbose = 0;
        this->entries = 50000;
        this->value_size = 100;
        this->gets = 20000;
        this->chunk = 2000;
        this->force = 0;
    }

    int parse(int argc, char **argv, int start, char **pos, int maxpos, int *npos) {

    int endopts = 0;
    *npos = 0;
    for (int i = start; i < argc; i++) {
        const char *a = arg_at(argv, i);
        if (!endopts && strcmp(a, "--") == 0) {
            endopts = 1;
            continue;
        }
        if (!endopts && a[0] == '-' && a[1] != 0) {
            uint64_t v = 0;
            if (strcmp(a, "--write-buffer") == 0 || strcmp(a, "-w") == 0) {
                if (i + 1 >= argc || !parse_size_arg(arg_at(argv, i + 1), &v) || v < 1) {
                    fprintf(stderr, "cleveldb: --write-buffer needs a size\n");
                    return -1;
                }
                this->write_buffer = (size_t)v;
                this->has_write_buffer = 1;
                i++;
            } else if (strcmp(a, "--block-size") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v) || v < 64 ||
                    v > (uint64_t)1 << 24) {
                    fprintf(stderr, "cleveldb: --block-size needs 64..16777216\n");
                    return -1;
                }
                this->block_size = (int)v;
                this->has_block_size = 1;
                i++;
            } else if (strcmp(a, "--target-file") == 0) {
                if (i + 1 >= argc || !parse_size_arg(arg_at(argv, i + 1), &v) || v < 1024) {
                    fprintf(stderr, "cleveldb: --target-file needs a size >= 1024\n");
                    return -1;
                }
                this->target_file_size = v;
                this->has_target_file = 1;
                i++;
            } else if (strcmp(a, "--base-level") == 0) {
                if (i + 1 >= argc || !parse_size_arg(arg_at(argv, i + 1), &v) || v < 1024) {
                    fprintf(stderr, "cleveldb: --base-level needs a size >= 1024\n");
                    return -1;
                }
                this->base_level_size = v;
                this->has_base_level = 1;
                i++;
            } else if (strcmp(a, "--bloom-bits") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v) || v > 30) {
                    fprintf(stderr, "cleveldb: --bloom-bits needs a number 0..30\n");
                    return -1;
                }
                this->bloom_bits = (int)v;
                this->has_bloom_bits = 1;
                i++;
            } else if (strcmp(a, "--no-bloom") == 0) {
                this->no_bloom = 1;
            } else if (strcmp(a, "--max-l0") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v) || v == 0 || v > 1000) {
                    fprintf(stderr, "cleveldb: --max-l0 needs a number 1..1000\n");
                    return -1;
                }
                this->max_l0_files = (int)v;
                this->has_max_l0 = 1;
                i++;
            } else if (strcmp(a, "--sync") == 0) {
                this->no_sync = 0;
            } else if (strcmp(a, "--no-sync") == 0) {
                this->no_sync = 1;
            } else if (strcmp(a, "--no-flush") == 0) {
                this->no_flush = 1;
            } else if (strcmp(a, "--snapshot") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v)) {
                    fprintf(stderr, "cleveldb: --snapshot needs a sequence number\n");
                    return -1;
                }
                this->snapshot = v;
                this->has_snapshot = 1;
                i++;
            } else if (strcmp(a, "--raw") == 0) {
                this->raw = 1;
            } else if (strcmp(a, "--json") == 0) {
                this->json = 1;
            } else if (strcmp(a, "--keys-only") == 0) {
                this->keys_only = 1;
            } else if (strcmp(a, "--reverse") == 0) {
                this->reverse = 1;
            } else if (strcmp(a, "--limit") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v) || v > 100000000u) {
                    fprintf(stderr, "cleveldb: --limit needs a non-negative count\n");
                    return -1;
                }
                this->limit = (int)v;
                this->has_limit = 1;
                i++;
            } else if (strcmp(a, "--from") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "cleveldb: --from needs a key\n");
                    return -1;
                }
                this->from = arg_at(argv, ++i);
            } else if (strcmp(a, "--to") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "cleveldb: --to needs a key\n");
                    return -1;
                }
                this->to = arg_at(argv, ++i);
            } else if (strcmp(a, "--yes") == 0) {
                this->yes = 1;
            } else if (strcmp(a, "--all") == 0) {
                this->all = 1;
            } else if (strcmp(a, "--keep") == 0) {
                this->keep = 1;
            } else if (strcmp(a, "--verbose") == 0) {
                this->verbose = 1;
            } else if (strcmp(a, "--force") == 0) {
                this->force = 1;
            } else if (strcmp(a, "--entries") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v) || v < 1 || v > 50000000u) {
                    fprintf(stderr, "cleveldb: --entries needs a positive count\n");
                    return -1;
                }
                this->entries = (int)v;
                i++;
            } else if (strcmp(a, "--value-size") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v) || v > 1048576u) {
                    fprintf(stderr, "cleveldb: --value-size needs 0..1048576\n");
                    return -1;
                }
                this->value_size = (int)v;
                i++;
            } else if (strcmp(a, "--gets") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v) || v < 1 || v > 5000000u) {
                    fprintf(stderr, "cleveldb: --gets needs a positive count\n");
                    return -1;
                }
                this->gets = (int)v;
                i++;
            } else if (strcmp(a, "--chunk") == 0) {
                if (i + 1 >= argc || !parse_u64_arg(arg_at(argv, i + 1), &v) || v < 1 || v > 1000000u) {
                    fprintf(stderr, "cleveldb: --chunk needs a positive count\n");
                    return -1;
                }
                this->chunk = (int)v;
                i++;
            } else {
                fprintf(stderr, "cleveldb: unknown option '%s' (see --help)\n", a);
                return -1;
            }
            continue;
        }
        if (*npos >= maxpos) {
            fprintf(stderr, "cleveldb: too many arguments\n");
            return -1;
        }
        arg_set(pos, *npos, (char *)a);
        (*npos)++;
    }
    return 0;
    }

    Options to_engine(void) {

    Options op = Options();
    if (this->has_write_buffer) op.write_buffer_size = this->write_buffer;
    if (this->has_block_size) op.block_size = this->block_size;
    if (this->has_target_file) op.target_file_size = this->target_file_size;
    if (this->has_base_level) op.base_level_size = this->base_level_size;
    if (this->has_bloom_bits) op.bloom_bits = this->bloom_bits;
    if (this->no_bloom) op.bloom_bits = 0;
    if (this->has_max_l0) op.max_l0_files = this->max_l0_files;
    if (this->no_sync) op.sync_writes = 0;
    return op;
    }
};


static const char *rc_name(int rc) {
    if (rc == CLDB_OK) return "ok";
    if (rc == CLDB_NOT_FOUND) return "not found";
    if (rc == CLDB_CORRUPT) return "corruption detected";
    if (rc == CLDB_IO) return "I/O error";
    if (rc == CLDB_INVALID) return "invalid argument or database";
    if (rc == CLDB_OOM) return "out of memory";
    if (rc == CLDB_DELETED) return "deleted";
    return "unknown error";
}

static int rc_exit(int rc) {
    if (rc == CLDB_OK) return CLDB_EXIT_OK;
    if (rc == CLDB_NOT_FOUND) return CLDB_EXIT_ERR;
    if (rc == CLDB_CORRUPT) return CLDB_EXIT_CORRUPT;
    if (rc == CLDB_INVALID) return CLDB_EXIT_USAGE;
    return CLDB_EXIT_ERR;
}

static DB *open_db(const char *dir, const CliOpts *o, int create, int readonly, int *exit_code) {
    Options op = o->to_engine();
    DB *db = (DB *)0;
    uint64_t corrupt = 0;
    int rc = db_open(dir, &op, create, readonly, &db, &corrupt);
    if (rc != CLDB_OK) {
        if (rc == CLDB_NOT_FOUND) {
            fprintf(stderr, "cleveldb: database '%s' does not exist (run: cleveldb init %s)\n", dir,
                    dir);
        } else if (rc == CLDB_CORRUPT) {
            fprintf(stderr, "cleveldb: database '%s' is corrupt (%s)\n", dir, rc_name(rc));
        } else {
            fprintf(stderr, "cleveldb: cannot open '%s': %s\n", dir, rc_name(rc));
        }
        *exit_code = rc_exit(rc);
        return (DB *)0;
    }
    if (corrupt > 0) {
        if (db->m.recover_truncated_bytes > 0) {
            fprintf(stderr,
                    "cleveldb: recovered %llu corrupt/torn WAL record(s); truncated %llu trailing "
                    "bytes\n",
                    (unsigned long long)corrupt,
                    (unsigned long long)db->m.recover_truncated_bytes);
        } else {
            fprintf(stderr, "cleveldb: recovered %llu corrupt/torn WAL record(s)\n",
                    (unsigned long long)corrupt);
        }
    }
    return db;
}

/* ------------------------------------------------------------------ */
/* JSON helpers                                                        */
/* ------------------------------------------------------------------ */

static void json_escape_fwrite(const char *s, int n) {
    for (int i = 0; i < n; i++) {
        unsigned char c = cldb_byte_at(s, (size_t)i);
        if (c == '"') {
            fputs("\\\"", stdout);
        } else if (c == '\\') {
            fputs("\\\\", stdout);
        } else if (c == '\n') {
            fputs("\\n", stdout);
        } else if (c == '\r') {
            fputs("\\r", stdout);
        } else if (c == '\t') {
            fputs("\\t", stdout);
        } else if (c < 0x20 || c == 0x7F) {
            printf("\\u%04x", (unsigned int)c);
        } else {
            fputc((int)c, stdout);
        }
    }
}

static void json_escape_buf(Buf *b, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        unsigned char c = cldb_byte_at(s, (size_t)i);
        if (c == '"' || c == '\\') {
            b->append_byte('\\');
            b->append_byte(c);
        } else if (c == '\n') {
            b->append("\\n", 2);
        } else if (c == '\r') {
            b->append("\\r", 2);
        } else if (c == '\t') {
            b->append("\\t", 2);
        } else if (c < 0x20 || c == 0x7F) {
            char tmp[8];
            snprintf(tmp, sizeof(tmp), "\\u%04x", (unsigned int)c);
            b->append(tmp, 6);
        } else {
            b->append_byte(c);
        }
    }
}

/* ------------------------------------------------------------------ */
/* batch / export line format                                          */
/* ------------------------------------------------------------------ */

static int parse_batch_line(const char *line, int len, OpList *ops, int lineno, char *err,
                            size_t errlen) {
    int end = len;
    while (end > 0) {
        char c = (char)cldb_byte_at(line, (size_t)(end - 1));
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t') end--;
        else break;
    }
    int i = 0;
    while (i < end) {
        char c = (char)cldb_byte_at(line, (size_t)i);
        if (c == ' ' || c == '\t') i++;
        else break;
    }
    if (i >= end) return 0;
    if ((char)cldb_byte_at(line, (size_t)i) == '#') return 0;
    int cs = i;
    while (i < end) {
        char c = (char)cldb_byte_at(line, (size_t)i);
        if (c == ' ' || c == '\t') break;
        i++;
    }
    int clen = i - cs;
    int is_put = 0;
    int is_del = 0;
    if (clen == 3 && memcmp(line + cs, "put", 3) == 0) {
        is_put = 1;
    } else if (clen == 3 && memcmp(line + cs, "del", 3) == 0) {
        is_del = 1;
    } else if (clen == 6 && memcmp(line + cs, "delete", 6) == 0) {
        is_del = 1;
    } else {
        snprintf(err, errlen, "line %d: unknown operation (expected put/del)", lineno);
        return -1;
    }
    while (i < end) {
        char c = (char)cldb_byte_at(line, (size_t)i);
        if (c == ' ' || c == '\t') i++;
        else break;
    }
    if (i >= end) {
        snprintf(err, errlen, "line %d: missing key", lineno);
        return -1;
    }
    int ks = i;
    while (i < end) {
        char c = (char)cldb_byte_at(line, (size_t)i);
        if (c == ' ' || c == '\t') break;
        i++;
    }
    int kl = i - ks;
    CPLUS_NULLABLE char *key = NULL;
    int kout = 0;
    if (cldb_unescape_alloc(line + ks, kl, &key, &kout) != 0) {
        snprintf(err, errlen, "line %d: invalid escape in key", lineno);
        return -1;
    }
    if (kout <= 0) {
        free(key);
        snprintf(err, errlen, "line %d: empty key", lineno);
        return -1;
    }
    if (is_del) {
        while (i < end) {
            char c = (char)cldb_byte_at(line, (size_t)i);
            if (c == ' ' || c == '\t') i++;
            else break;
        }
        if (i < end) {
            free(key);
            snprintf(err, errlen, "line %d: trailing token after delete", lineno);
            return -1;
        }
        int rc = ops->add( CLDB_KIND_DELETE, key, kout, "", 0);
        free(key);
        return rc == 0 ? 0 : -2;
    }
    CPLUS_NULLABLE char *val = NULL;
    int vout = 0;
    while (i < end) {
        char c = (char)cldb_byte_at(line, (size_t)i);
        if (c == ' ' || c == '\t') i++;
        else break;
    }
    if (i < end) {
        int vs = i;
        int vl = end - vs;
        if (cldb_unescape_alloc(line + vs, vl, &val, &vout) != 0) {
            free(key);
            snprintf(err, errlen, "line %d: invalid escape in value", lineno);
            return -1;
        }
    }
    int rc = ops->add( CLDB_KIND_PUT, key, kout, val ? val : "", vout);
    free(key);
    free(val);
    return rc == 0 ? 0 : -2;
}

static int load_ops_stream(FILE *fp, OpList *ops, char *err, size_t errlen) {
    CPLUS_NULLABLE char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    int lineno = 0;
    while ((n = getline(&line, &cap, fp)) != -1) {
        lineno++;
        int rc = parse_batch_line(line, (int)n, ops, lineno, err, errlen);
        if (rc < 0) {
            free(line);
            return rc;
        }
    }
    free(line);
    return 0;
}

/* ------------------------------------------------------------------ */
/* scan printing                                                       */
/* ------------------------------------------------------------------ */

static void print_scan_entry(const IEntry *e, const CliOpts *o) {
    if (o->json) {
        fputs("{\"key\":\"", stdout);
        json_escape_fwrite(e->ukey, e->uklen);
        fputs("\",\"value\":\"", stdout);
        json_escape_fwrite(e->val, e->vlen);
        printf("\",\"seq\":%llu}\n", (unsigned long long)e->seq);
    } else if (o->keys_only) {
        if (e->uklen > 0) emit_bytes(e->ukey, (size_t)e->uklen);
        fputc('\n', stdout);
    } else {
        if (e->uklen > 0) emit_bytes(e->ukey, (size_t)e->uklen);
        fputc('\t', stdout);
        if (e->vlen > 0) emit_bytes(e->val, (size_t)e->vlen);
        fputc('\n', stdout);
    }
}

static int scan_and_print(DB *db, const CliOpts *o) {
    UserIter u;
    int rc = db->iter_init(&u, o->has_snapshot ? o->snapshot : 0);
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: scan failed: %s\n", rc_name(rc));
        return rc_exit(rc);
    }
    db->m.scans++;
    int count = 0;
    int from_len = o->from ? (int)strlen(o->from) : 0;
    int to_len = o->to ? (int)strlen(o->to) : 0;
    if (o->reverse) {
        u.seek_to_last();
        for (;;) {
            if (!u.next()) break;
            const IEntry *e = u.entry();
            if (o->to && cldb_cmp_bytes(e->ukey, e->uklen, o->to, to_len) >= 0) continue;
            if (o->from && cldb_cmp_bytes(e->ukey, e->uklen, o->from, from_len) < 0) break;
            print_scan_entry(e, o);
            count++;
            if (o->has_limit && count >= o->limit) break;
        }
    } else {
        if (o->from) {
            unsigned char *target = (unsigned char *)malloc((size_t)from_len + CLDB_TAG_SIZE);
            if (!target) {
                u.destroy();
                return CLDB_EXIT_ERR;
            }
            int tlen = cldb_ikey_put(target, o->from, from_len, UINT64_MAX >> 8, 0xFF);
            u.seek((const char *)target, tlen);
            free(target);
        } else {
            u.seek_to_first();
        }
        for (;;) {
            if (!u.next()) break;
            const IEntry *e = u.entry();
            if (o->to && cldb_cmp_bytes(e->ukey, e->uklen, o->to, to_len) >= 0) break;
            print_scan_entry(e, o);
            count++;
            if (o->has_limit && count >= o->limit) break;
        }
    }
    int err = u.error;
    db->m.scan_entries += (uint64_t)count;
    u.destroy();
    if (err != 0) {
        fprintf(stderr, "cleveldb: scan failed: %s\n", rc_name(err));
        return rc_exit(err);
    }
    return CLDB_EXIT_OK;
}

/* ------------------------------------------------------------------ */
/* commands                                                            */
/* ------------------------------------------------------------------ */

static int cmd_init(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb init <db>\n");
        return CLDB_EXIT_USAGE;
    }
    struct stat st;
    if (stat(arg_at(pos, 0), &st) == 0) {
        char cur[1024];
        cldb_file_path(cur, sizeof(cur), arg_at(pos, 0), "CURRENT");
        if (stat(cur, &st) == 0 && !o->force) {
            fprintf(stderr, "cleveldb: database '%s' already exists\n", arg_at(pos, 0));
            return CLDB_EXIT_ERR;
        }
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 1, 0, &exit_code);
    if (!db) return exit_code;
    int rc = db->close_db(1);
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: close failed: %s\n", rc_name(rc));
        return CLDB_EXIT_ERR;
    }
    printf("initialized database at %s\n", arg_at(pos, 0));
    return CLDB_EXIT_OK;
}

static int cmd_put(char **pos, int npos, const CliOpts *o) {
    if (npos != 3) {
        fprintf(stderr, "usage: cleveldb put <db> <key> <value> [--no-flush]\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 0, &exit_code);
    if (!db) return exit_code;
    int rc = db->put(arg_at(pos, 1), (int)strlen(arg_at(pos, 1)), arg_at(pos, 2), (int)strlen(arg_at(pos, 2)), 1);
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: put failed: %s\n", rc_name(rc));
        db->close_db(0);
        return rc_exit(rc);
    }
    uint64_t seq = db->last_sequence;
    rc = db->close_db(o->no_flush ? 0 : 1);
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: close failed: %s\n", rc_name(rc));
        return CLDB_EXIT_ERR;
    }
    if (o->verbose) printf("OK seq=%llu\n", (unsigned long long)seq);
    return CLDB_EXIT_OK;
}

static int cmd_del(char **pos, int npos, const CliOpts *o) {
    if (npos != 2) {
        fprintf(stderr, "usage: cleveldb del <db> <key>\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 0, &exit_code);
    if (!db) return exit_code;
    int rc = db->del(arg_at(pos, 1), (int)strlen(arg_at(pos, 1)), 1);
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: delete failed: %s\n", rc_name(rc));
        db->close_db(0);
        return rc_exit(rc);
    }
    rc = db->close_db(o->no_flush ? 0 : 1);
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: close failed: %s\n", rc_name(rc));
        return CLDB_EXIT_ERR;
    }
    return CLDB_EXIT_OK;
}

static int cmd_get(char **pos, int npos, const CliOpts *o) {
    if (npos != 2) {
        fprintf(stderr, "usage: cleveldb get <db> <key> [--raw] [--snapshot N]\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 1, &exit_code);
    if (!db) return exit_code;
    CPLUS_NULLABLE char *val = NULL;
    int vlen = 0;
    int rc = db->get(arg_at(pos, 1), (int)strlen(arg_at(pos, 1)), o->has_snapshot ? o->snapshot : 0, &val,
                    &vlen);
    db->close_db(0);
    if (rc == CLDB_NOT_FOUND) {
        fprintf(stderr, "cleveldb: key not found: %s\n", arg_at(pos, 1));
        return CLDB_EXIT_NOTFOUND;
    }
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: get failed: %s\n", rc_name(rc));
        return rc_exit(rc);
    }
    if (vlen > 0) emit_bytes(val, (size_t)vlen);
    if (!o->raw) fputc('\n', stdout);
    free(val);
    return CLDB_EXIT_OK;
}

static int cmd_batch(char **pos, int npos, const CliOpts *o) {
    if (npos != 2) {
        fprintf(stderr, "usage: cleveldb batch <db> <file|-> [--no-sync] [--no-flush]\n");
        return CLDB_EXIT_USAGE;
    }
    FILE *fp = stdin;
    if (strcmp(arg_at(pos, 1), "-") != 0) {
        fp = fopen(arg_at(pos, 1), "r");
        if (!fp) {
            fprintf(stderr, "cleveldb: cannot read '%s': %s\n", arg_at(pos, 1), strerror(errno));
            return CLDB_EXIT_ERR;
        }
    }
    OpList ops;
    ops.init();
    char err[256];
    err[0] = 0;
    int lrc = load_ops_stream(fp, &ops, err, sizeof(err));
    if (fp != stdin) fclose(fp);
    if (lrc != 0) {
        fprintf(stderr, "cleveldb: %s (no changes applied)\n", err);
        ops.drop();
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 0, &exit_code);
    if (!db) {
        ops.drop();
        return exit_code;
    }
    int rc = db->write_batch(&ops, 1);
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: batch failed: %s\n", rc_name(rc));
        ops.drop();
        db->close_db(0);
        return rc_exit(rc);
    }
    int applied = ops.len;
    ops.drop();
    rc = db->close_db(o->no_flush ? 0 : 1);
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: close failed: %s\n", rc_name(rc));
        return CLDB_EXIT_ERR;
    }
    if (o->verbose) printf("applied %d operation(s)\n", applied);
    return CLDB_EXIT_OK;
}

static int cmd_import(char **pos, int npos, const CliOpts *o) {
    if (npos != 2) {
        fprintf(stderr, "usage: cleveldb import <db> <file|-> [--chunk N] [--no-sync]\n");
        return CLDB_EXIT_USAGE;
    }
    FILE *fp = stdin;
    if (strcmp(arg_at(pos, 1), "-") != 0) {
        fp = fopen(arg_at(pos, 1), "r");
        if (!fp) {
            fprintf(stderr, "cleveldb: cannot read '%s': %s\n", arg_at(pos, 1), strerror(errno));
            return CLDB_EXIT_ERR;
        }
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 0, &exit_code);
    if (!db) {
        if (fp != stdin) fclose(fp);
        return exit_code;
    }
    OpList ops;
    ops.init();
    CPLUS_NULLABLE char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    int lineno = 0;
    char err[256];
    err[0] = 0;
    int rc = CLDB_OK;
    uint64_t total = 0;
    double t0 = cldb_now_ms();
    for (;;) {
        n = getline(&line, &cap, fp);
        if (n == -1) break;
        lineno++;
        int prc = parse_batch_line(line, (int)n, &ops, lineno, err, sizeof(err));
        if (prc < 0) {
            fprintf(stderr, "cleveldb: %s\n", err);
            rc = CLDB_INVALID;
            break;
        }
        if (ops.len >= o->chunk) {
            rc = db->write_batch(&ops, 0);
            if (rc != CLDB_OK) {
                fprintf(stderr, "cleveldb: import failed at line %d: %s\n", lineno, rc_name(rc));
                break;
            }
            total += (uint64_t)ops.len;
            ops.drop();
            ops.init();
        }
    }
    free(line);
    if (fp != stdin) fclose(fp);
    if (rc == CLDB_OK && ops.len > 0) {
        rc = db->write_batch(&ops, 0);
        if (rc != CLDB_OK) {
            fprintf(stderr, "cleveldb: import failed: %s\n", rc_name(rc));
        } else {
            total += (uint64_t)ops.len;
        }
    }
    ops.drop();
    double elapsed = cldb_now_ms() - t0;
    if (rc == CLDB_OK) rc = db->close_db(1);
    else db->close_db(0);
    if (rc != CLDB_OK) return rc_exit(rc);
    if (o->verbose) {
        printf("imported %llu operation(s) in %.1f ms\n", (unsigned long long)total, elapsed);
    }
    return CLDB_EXIT_OK;
}

static int cmd_export(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb export <db> [--snapshot N]\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 1, &exit_code);
    if (!db) return exit_code;
    UserIter u;
    int rc = db->iter_init(&u, o->has_snapshot ? o->snapshot : 0);
    if (rc != CLDB_OK) {
        db->close_db(0);
        return rc_exit(rc);
    }
    u.seek_to_first();
    Buf line;
    line.init();
    for (;;) {
        if (!u.next()) break;
        const IEntry *e = u.entry();
        line.clear();
        line.append("put ", 4);
        cldb_escape_append(&line, e->ukey, e->uklen);
        line.append_byte(' ');
        cldb_escape_append(&line, e->val, e->vlen);
        line.append_byte('\n');
        emit_bytes(line.data, line.len);
    }
    int err = u.error;
    line.drop();
    u.destroy();
    db->close_db(0);
    if (err != 0) return rc_exit(err);
    return CLDB_EXIT_OK;
}

static void print_level_line(int level, int files, uint64_t bytes, uint64_t entries) {
    printf("  L%d  %4d file%s  %12llu bytes  %10llu entries\n", level, files, files == 1 ? " " : "s",
           (unsigned long long)bytes, (unsigned long long)entries);
}

static int cmd_stats(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb stats <db> [--json]\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 1, &exit_code);
    if (!db) return exit_code;
    Version *ver = db->ver;
    uint64_t total_bytes = 0;
    uint64_t total_files = 0;
    uint64_t total_entries = 0;
    for (int l = 0; l < CLDB_MAX_LEVELS; l++) {
        for (int i = 0; i < db->ver->counts[l]; i++) {
            total_bytes += db->ver->levels[l][i].size;
            total_entries += db->ver->levels[l][i].entries;
        }
        total_files += (uint64_t)db->ver->counts[l];
    }
    if (o->json) {
        printf("{\n");
        printf("  \"database\": \"%s\",\n", db->dir);
        printf("  \"sequence\": %llu,\n", (unsigned long long)db->last_sequence);
        printf("  \"next_file_number\": %llu,\n", (unsigned long long)db->next_file_number);
        printf("  \"log_number\": %llu,\n", (unsigned long long)db->log_number);
        printf("  \"manifest_number\": %llu,\n", (unsigned long long)db->manifest_number);
        printf("  \"write_buffer_bytes\": %llu,\n",
               (unsigned long long)db->opt.write_buffer_size);
        printf("  \"block_size\": %d,\n", db->opt.block_size);
        printf("  \"bloom_bits_per_key\": %d,\n", db->opt.bloom_bits);
        printf("  \"target_file_size\": %llu,\n", (unsigned long long)db->opt.target_file_size);
        printf("  \"open_ms\": %.3f,\n", db->open_ms);
        printf("  \"levels\": [");
        for (int l = 0; l < CLDB_MAX_LEVELS; l++) {
            uint64_t bytes = ver->level_bytes(l);
            uint64_t entries = 0;
            for (int i = 0; i < db->ver->counts[l]; i++) entries += db->ver->levels[l][i].entries;
            printf("%s{\"level\":%d,\"files\":%d,\"bytes\":%llu,\"entries\":%llu}", l == 0 ? "" : ",",
                   l, db->ver->counts[l], (unsigned long long)bytes, (unsigned long long)entries);
        }
        printf("],\n");
        printf("  \"files\": %llu,\n", (unsigned long long)total_files);
        printf("  \"bytes\": %llu,\n", (unsigned long long)total_bytes);
        printf("  \"entries\": %llu,\n", (unsigned long long)total_entries);
        printf("  \"persisted\": {\"flushes\":%llu,\"compactions\":%llu,\"compact_bytes_read\":%llu,"
               "\"compact_bytes_written\":%llu,\"wal_bytes\":%llu,\"sst_bytes\":%llu},\n",
               (unsigned long long)db->ps.flushes, (unsigned long long)db->ps.compactions,
               (unsigned long long)db->ps.comp_bytes_read,
               (unsigned long long)db->ps.comp_bytes_written,
               (unsigned long long)db->ps.wal_bytes, (unsigned long long)db->ps.sst_bytes);
        printf("  \"runtime\": {\"puts\":%llu,\"deletes\":%llu,\"gets\":%llu,\"get_hits\":%llu,"
               "\"get_misses\":%llu,\"wal_bytes_written\":%llu,\"wal_records\":%llu,"
               "\"sst_bytes_written\":%llu,\"sst_blocks_read\":%llu,\"bloom_checks\":%llu,"
               "\"bloom_hits\":%llu,\"bloom_misses\":%llu,\"memtable_hits\":%llu,"
               "\"sst_lookups\":%llu,\"flushes\":%llu,\"compactions\":%llu,"
               "\"compact_bytes_read\":%llu,\"compact_bytes_written\":%llu,"
               "\"snapshot_reads\":%llu,\"corruptions_recovered\":%llu,"
               "\"recover_truncated_bytes\":%llu,\"scans\":%llu,\"scan_entries\":%llu}\n",
               (unsigned long long)db->m.puts, (unsigned long long)db->m.deletes,
               (unsigned long long)db->m.gets, (unsigned long long)db->m.get_hits,
               (unsigned long long)db->m.get_misses, (unsigned long long)db->m.wal_bytes_written,
               (unsigned long long)db->m.wal_records,
               (unsigned long long)db->m.bytes_written_sst,
               (unsigned long long)db->m.blocks_read, (unsigned long long)db->m.bloom_checks,
               (unsigned long long)db->m.bloom_hits, (unsigned long long)db->m.bloom_misses,
               (unsigned long long)db->m.memtable_hits, (unsigned long long)db->m.sst_lookups,
               (unsigned long long)db->m.flushes, (unsigned long long)db->m.compactions,
               (unsigned long long)db->m.compact_bytes_read,
               (unsigned long long)db->m.compact_bytes_written,
               (unsigned long long)db->m.snapshot_reads,
               (unsigned long long)db->m.corruptions_recovered,
               (unsigned long long)db->m.recover_truncated_bytes,
               (unsigned long long)db->m.scans, (unsigned long long)db->m.scan_entries);
        printf("}\n");
    } else {
        printf("database:          %s\n", db->dir);
        printf("sequence:          %llu\n", (unsigned long long)db->last_sequence);
        printf("next file number:  %llu\n", (unsigned long long)db->next_file_number);
        printf("wal log number:    %llu\n", (unsigned long long)db->log_number);
        printf("manifest number:   %llu\n", (unsigned long long)db->manifest_number);
        printf("write buffer:      %llu bytes\n",
               (unsigned long long)db->opt.write_buffer_size);
        printf("block size:        %d bytes\n", db->opt.block_size);
        printf("bloom bits/key:    %d%s\n", db->opt.bloom_bits,
               db->opt.bloom_bits == 0 ? " (disabled)" : "");
        printf("target file size:  %llu bytes\n", (unsigned long long)db->opt.target_file_size);
        printf("levels:\n");
        for (int l = 0; l < CLDB_MAX_LEVELS; l++) {
            uint64_t entries = 0;
            for (int i = 0; i < db->ver->counts[l]; i++) entries += db->ver->levels[l][i].entries;
            print_level_line(l, db->ver->counts[l], ver->level_bytes(l), entries);
        }
        printf("total:             %llu files, %llu bytes, %llu entries\n",
               (unsigned long long)total_files, (unsigned long long)total_bytes,
               (unsigned long long)total_entries);
        printf("persisted:         flushes=%llu compactions=%llu compact_read=%llu "
               "compact_written=%llu wal_bytes=%llu sst_bytes=%llu\n",
               (unsigned long long)db->ps.flushes, (unsigned long long)db->ps.compactions,
               (unsigned long long)db->ps.comp_bytes_read,
               (unsigned long long)db->ps.comp_bytes_written,
               (unsigned long long)db->ps.wal_bytes, (unsigned long long)db->ps.sst_bytes);
        printf("runtime:           puts=%llu deletes=%llu gets=%llu (hits=%llu misses=%llu) "
               "bloom=%llu/%llu memtable_hits=%llu flushes=%llu compactions=%llu "
               "corruptions_recovered=%llu\n",
               (unsigned long long)db->m.puts, (unsigned long long)db->m.deletes,
               (unsigned long long)db->m.gets, (unsigned long long)db->m.get_hits,
               (unsigned long long)db->m.get_misses, (unsigned long long)db->m.bloom_hits,
               (unsigned long long)db->m.bloom_checks, (unsigned long long)db->m.memtable_hits,
               (unsigned long long)db->m.flushes, (unsigned long long)db->m.compactions,
               (unsigned long long)db->m.corruptions_recovered);
    }
    db->close_db(0);
    return CLDB_EXIT_OK;
}

static int cmd_flush(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb flush <db>\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 0, &exit_code);
    if (!db) return exit_code;
    int rc = db->flush_mem();
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: flush failed: %s\n", rc_name(rc));
        db->close_db(0);
        return rc_exit(rc);
    }
    rc = db->close_db(1);
    if (rc != CLDB_OK) return rc_exit(rc);
    if (o->verbose) printf("flushed memtable to a new L0 SSTable\n");
    return CLDB_EXIT_OK;
}

static int cmd_compact(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb compact <db>\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 0, &exit_code);
    if (!db) return exit_code;
    int rc = db->flush_mem();
    if (rc == CLDB_OK) rc = db->compact_all();
    if (rc != CLDB_OK) {
        fprintf(stderr, "cleveldb: compact failed: %s\n", rc_name(rc));
        db->close_db(0);
        return rc_exit(rc);
    }
    uint64_t files = 0;
    for (int l = 0; l < CLDB_MAX_LEVELS; l++) files += (uint64_t)db->ver->counts[l];
    rc = db->close_db(1);
    if (rc != CLDB_OK) return rc_exit(rc);
    if (o->verbose) printf("compacted to %llu file(s)\n", (unsigned long long)files);
    return CLDB_EXIT_OK;
}

static int cmd_dump(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb dump <db>\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 1, &exit_code);
    if (!db) return exit_code;
    UserIter u;
    int rc = db->iter_init(&u, 0);
    if (rc != CLDB_OK) {
        db->close_db(0);
        return rc_exit(rc);
    }
    InternalIter *ii = &u.ii;
    ii->seek_to_first();
    int err = 0;
    for (;;) {
        const IEntry *e = ii->current();
        if (!e) {
            err = ii->error;
            break;
        }
        printf("%s %llu ", e->kind == CLDB_KIND_PUT ? "PUT" : "DEL", (unsigned long long)e->seq);
        if (e->uklen > 0) emit_bytes(e->ukey, (size_t)e->uklen);
        fputc('\t', stdout);
        if (e->vlen > 0) emit_bytes(e->val, (size_t)e->vlen);
        fputc('\n', stdout);
        if (!ii->next()) {
            err = ii->error;
            break;
        }
    }
    u.destroy();
    db->close_db(0);
    if (err != 0) return rc_exit(err);
    return CLDB_EXIT_OK;
}

static int cmd_destroy(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb destroy <db> --yes\n");
        return CLDB_EXIT_USAGE;
    }
    struct stat st;
    if (stat(arg_at(pos, 0), &st) != 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "cleveldb: '%s' is not a database directory\n", arg_at(pos, 0));
        return CLDB_EXIT_ERR;
    }
    char cur[1024];
    cldb_file_path(cur, sizeof(cur), arg_at(pos, 0), "CURRENT");
    if (stat(cur, &st) != 0) {
        fprintf(stderr, "cleveldb: '%s' has no CURRENT file; refusing to delete\n", arg_at(pos, 0));
        return CLDB_EXIT_ERR;
    }
    if (!o->yes) {
        fprintf(stderr, "cleveldb: destroy deletes '%s' and all its data; pass --yes to confirm\n",
                arg_at(pos, 0));
        return CLDB_EXIT_USAGE;
    }
    DIR *d = opendir(arg_at(pos, 0));
    if (!d) {
        fprintf(stderr, "cleveldb: cannot open '%s'\n", arg_at(pos, 0));
        return CLDB_EXIT_ERR;
    }
    struct dirent *de;
    int removed = 0;
    while ((de = readdir(d)) != NULL) {
        const char *name = de->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char path[1024];
        cldb_file_path(path, sizeof(path), arg_at(pos, 0), name);
        struct stat fst;
        if (stat(path, &fst) == 0 && S_ISDIR(fst.st_mode)) continue;
        if (unlink(path) == 0) removed++;
    }
    closedir(d);
    if (rmdir(arg_at(pos, 0)) != 0) {
        fprintf(stderr, "cleveldb: could not remove directory '%s'\n", arg_at(pos, 0));
        return CLDB_EXIT_ERR;
    }
    if (o->verbose) printf("removed %d file(s) from %s\n", removed, arg_at(pos, 0));
    return CLDB_EXIT_OK;
}

/* ------------------------------------------------------------------ */
/* verify                                                              */
/* ------------------------------------------------------------------ */

static int cmd_verify(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb verify <db> [--json]\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 1, &exit_code);
    if (!db) return exit_code;
    int bad = 0;
    uint64_t tables = 0;
    uint64_t blocks_total = 0;
    uint64_t entries_total = 0;
    uint64_t wal_records = 0;
    int wal_corrupt = 0;
    if (!o->json) printf("verify %s\n", db->dir);
    for (int l = 0; l < CLDB_MAX_LEVELS; l++) {
        for (int i = 0; i < db->ver->counts[l]; i++) {
            FileMeta *fm = &db->ver->levels[l][i];
            char tname[64];
            char tpath[1024];
            cldb_num_name(tname, sizeof(tname), fm->number, "sst");
            cldb_file_path(tpath, sizeof(tpath), db->dir, tname);
            SstTable t;
            int trc = t.open_table(tpath, fm->number);
            if (trc != CLDB_OK) {
                if (!o->json)
                    printf("  FAIL L%d %s: %s\n", l, tname, rc_name(trc));
                bad = 1;
                if (trc == CLDB_CORRUPT) break;
                continue;
            }
            TableIter ti;
            ti.init(&t);
            uint64_t count = 0;
            int order_ok = 1;
            int bloom_ok = 1;
            int size_ok = 1;
            Buf prev_key;
            prev_key.init();
            uint64_t blocks = (uint64_t)t.nidx;
            int valid = ti.seek_to_first();
            while (valid) {
                const IEntry *e = &ti.ent;
                if (prev_key.len > 0 &&
                    cldb_ikey_cmp((const char *)prev_key.data, (int)prev_key.len, e->ikey,
                                  e->ilen) >= 0)
                    order_ok = 0;
                prev_key.clear();
                prev_key.append(e->ikey, (size_t)e->ilen);
                if (!t.may_contain(e->ukey, e->uklen)) bloom_ok = 0;
                count++;
                valid = ti.next();
                if (!valid && ti.err != 0) break;
            }
            if (ti.err != 0) size_ok = 0;
            prev_key.drop();
            int counts_ok = (count == fm->entries);
            int bounds_ok = 1;
            if (t.nidx > 0) {
                /* verify smallest/largest against manifest metadata */
                CPLUS_NULLABLE unsigned char *blk = NULL;
                const IdxEntry *e0 = &t.idx[0];
                int rc0 = t.read_block(e0->offset, e0->size, e0->crc, &blk);
                if (rc0 == CLDB_OK) {
                    BlockIter bi;
                    if (bi.init(blk, (int)e0->size) == 0 && bi.first()) {
                        if (cldb_ikey_cmp(bi.key, bi.key_len, fm->smallest, fm->smallest_len) != 0)
                            bounds_ok = 0;
                    } else {
                        bounds_ok = 0;
                    }
                    bi.clear();
                    free(blk);
                } else {
                    bounds_ok = 0;
                }
                if (cldb_ikey_cmp(t.largest, t.largest_len, fm->largest, fm->largest_len) != 0)
                    bounds_ok = 0;
            }
            int file_ok = order_ok && bloom_ok && size_ok && counts_ok && bounds_ok;
            if (!file_ok) bad = 1;
            tables++;
            blocks_total += blocks;
            entries_total += count;
            if (!o->json) {
                if (file_ok) {
                    printf("  ok   L%d %s  entries=%llu blocks=%llu bloom=ok crc=ok\n", l, tname,
                           (unsigned long long)count, (unsigned long long)blocks);
                } else {
                    printf("  FAIL L%d %s  order=%s bloom=%s count=%s(%llu/%llu) bounds=%s\n", l,
                           tname, order_ok ? "ok" : "bad", bloom_ok ? "ok" : "bad",
                           counts_ok ? "ok" : "mismatch", (unsigned long long)count,
                           (unsigned long long)fm->entries, bounds_ok ? "ok" : "bad");
                }
            }
            ti.clear();
            t.close_table();
        }
    }
    /* overlapping files inside L1..L6 are invalid */
    for (int l = 1; l < CLDB_MAX_LEVELS; l++) {
        for (int i = 0; i + 1 < db->ver->counts[l]; i++) {
            FileMeta *a = &db->ver->levels[l][i];
            FileMeta *b = &db->ver->levels[l][i + 1];
            if (cldb_ikey_cmp(a->largest, a->largest_len, b->smallest, b->smallest_len) >= 0) {
                if (!o->json) printf("  FAIL L%d files %06llu and %06llu overlap\n", l,
                                     (unsigned long long)a->number,
                                     (unsigned long long)b->number);
                bad = 1;
            }
        }
    }
    /* WAL: record framing + checksums + decodability of every batch */
    DIR *d = opendir(db->dir);
    if (d) {
        struct dirent *de;
        Buf rec;
        rec.init();
        while ((de = readdir(d)) != NULL) {
            const char *name = de->d_name;
            int len = (int)strlen(name);
            if (len > 4 && strcmp(name + len - 4, ".log") == 0) {
                char wpath[1024];
                cldb_file_path(wpath, sizeof(wpath), db->dir, name);
                WalReader r;
                if (r.open_file(wpath) == 0) {
                    int rr;
                    while ((rr = r.next(&rec)) == 1) {
                        if (rec.len < 12 || cldb_load32(rec.data + 8) > 100000000u) wal_corrupt = 1;
                        wal_records++;
                    }
                    if (rr < 0 || r.corrupt) {
                        wal_corrupt = 1;
                        if (!o->json)
                            printf("  FAIL WAL %s corrupt at offset %llu\n", name,
                                   (unsigned long long)r.pos);
                    }
                    r.close_file();
                } else {
                    wal_corrupt = 1;
                }
            }
        }
        closedir(d);
        rec.drop();
    }
    if (wal_corrupt) bad = 1;
    if (o->json) {
        printf("{\"ok\":%s,\"tables\":%llu,\"blocks\":%llu,\"entries\":%llu,"
               "\"wal_records\":%llu,\"wal_corrupt\":%s}\n",
               bad ? "false" : "true", (unsigned long long)tables, (unsigned long long)blocks_total,
               (unsigned long long)entries_total, (unsigned long long)wal_records,
               wal_corrupt ? "true" : "false");
    } else {
        printf("  WAL records=%llu corrupt=%s\n", (unsigned long long)wal_records,
               wal_corrupt ? "yes" : "no");
        printf("verify: %s (%llu tables, %llu blocks, %llu entries)\n",
               bad ? "FAILED" : "OK", (unsigned long long)tables,
               (unsigned long long)blocks_total, (unsigned long long)entries_total);
    }
    db->close_db(0);
    return bad ? CLDB_EXIT_CORRUPT : CLDB_EXIT_OK;
}

/* ------------------------------------------------------------------ */
/* session (interactive / scripted)                                    */
/* ------------------------------------------------------------------ */

class STok {
public:
    const char *p;
    int len;

    STok() {
        this->p = (const char *)0;
        this->len = 0;
    }

    int eq(const char *lit) {
        int n = (int)strlen(lit);
        return this->len == n && memcmp(this->p, lit, (size_t)n) == 0;
    }

    int unquote(char **out, int *outlen) {
        return cldb_unescape_alloc(this->p, this->len, out, outlen);
    }

    int u64(int off, uint64_t *out) {
        int n = this->len - off;
        if (n <= 0 || n > 20) return 0;
        char tmp[24];
        memcpy(tmp, this->p + off, (size_t)n);
        tmp[n] = 0;
        return parse_u64_arg(tmp, out);
    }
};

static int tokenize_line(const char *line, int n, STok *toks, int max) {
    int nt = 0;
    int i = 0;
    while (i < n) {
        char c = (char)cldb_byte_at(line, (size_t)i);
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            i++;
            continue;
        }
        if (nt >= max) break;
        int s = i;
        while (i < n) {
            c = (char)cldb_byte_at(line, (size_t)i);
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') break;
            i++;
        }
        toks[nt].p = line + s;
        toks[nt].len = i - s;
        nt++;
    }
    return nt;
}

static int session_get(DB *db, const STok *keyt, uint64_t snapshot, int has_snapshot) {
    CPLUS_NULLABLE char *key = NULL;
    int klen = 0;
    if (keyt->unquote(&key, &klen) != 0) {
        free(key);
        printf("ERR invalid escape\n");
        return 0;
    }
    if (!key) {
        printf("ERR invalid escape\n");
        return 0;
    }
    CPLUS_NULLABLE char *val = NULL;
    int vlen = 0;
    int rc = db->get(key, klen, has_snapshot ? snapshot : 0, &val, &vlen);
    free(key);
    if (rc == CLDB_NOT_FOUND) {
        printf("NOT_FOUND\n");
        return 1;
    }
    if (rc != CLDB_OK) {
        printf("ERR %s\n", rc_name(rc));
        return 0;
    }
    if (vlen > 0) emit_bytes(val, (size_t)vlen);
    fputc('\n', stdout);
    free(val);
    return 1;
}

static int session_scan(DB *db, STok *toks, int nt) {
    CliOpts o = CliOpts();
    ;
    for (int i = 2; i < nt; i++) {
        STok *t = &toks[i];
        if (t->eq("--reverse")) {
            o.reverse = 1;
        } else if (t->eq("--keys-only")) {
            o.keys_only = 1;
        } else if (t->eq("--json")) {
            o.json = 1;
        } else if (t->len > 11 && memcmp(t->p, "--snapshot=", 11) == 0) {
            uint64_t v = 0;
            if (t->u64(11, &v)) {
                o.snapshot = v;
                o.has_snapshot = 1;
            }
        } else if (t->len > 8 && memcmp(t->p, "--limit=", 8) == 0) {
            uint64_t v = 0;
            if (t->u64(8, &v)) {
                o.limit = (int)v;
                o.has_limit = 1;
            }
        } else if (t->len > 7 && memcmp(t->p, "--from=", 7) == 0) {
            o.from = t->p + 7;
        } else if (t->len > 5 && memcmp(t->p, "--to=", 5) == 0) {
            o.to = t->p + 5;
        }
    }
    /* --from/--to with '=' copy into scratch buffers */
    char from_buf[512];
    char to_buf[512];
    if (o.from) {
        /* find the --from= token length */
        for (int i = 2; i < nt; i++) {
            if (toks[i].len > 7 && memcmp(toks[i].p, "--from=", 7) == 0) {
                int l = toks[i].len - 7;
                if (l > 500) l = 500;
                memcpy(from_buf, toks[i].p + 7, (size_t)l);
                from_buf[l] = 0;
                o.from = from_buf;
            }
        }
    }
    if (o.to) {
        for (int i = 2; i < nt; i++) {
            if (toks[i].len > 5 && memcmp(toks[i].p, "--to=", 5) == 0) {
                int l = toks[i].len - 5;
                if (l > 500) l = 500;
                memcpy(to_buf, toks[i].p + 5, (size_t)l);
                to_buf[l] = 0;
                o.to = to_buf;
            }
        }
    }
    return scan_and_print(db, &o);
}

static int cmd_session(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr, "usage: cleveldb session <db>\n");
        return CLDB_EXIT_USAGE;
    }
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), o, 0, 0, &exit_code);
    if (!db) return exit_code;
    CPLUS_NULLABLE char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    int last_rc = CLDB_EXIT_OK;
    for (;;) {
        fflush(stdout);
        n = getline(&line, &cap, stdin);
        if (n == -1) break;
        STok toks[64];
        int nt = tokenize_line(line, (int)n, toks, 64);
        if (nt == 0) continue;
        if (toks[0].eq("quit") || toks[0].eq("exit")) break;
        if (toks[0].eq("put") || toks[0].eq("set")) {
            if (nt < 3) {
                printf("ERR usage: put <key> <value>\n");
                last_rc = CLDB_EXIT_USAGE;
                continue;
            }
            CPLUS_NULLABLE char *key = NULL;
            int klen = 0;
            CPLUS_NULLABLE char *val = NULL;
            int vlen = 0;
            if (toks[1].unquote(&key, &klen) != 0 ||
                toks[2].unquote(&val, &vlen) != 0 || !key || !val) {
                free(key);
                free(val);
                printf("ERR invalid escape\n");
                last_rc = CLDB_EXIT_USAGE;
                continue;
            }
            int rc = db->put(key, klen, val, vlen, 1);
            free(key);
            free(val);
            if (rc == CLDB_OK) {
                printf("OK\n");
                last_rc = CLDB_EXIT_OK;
            } else {
                printf("ERR %s\n", rc_name(rc));
                last_rc = rc_exit(rc);
            }
        } else if (toks[0].eq("del") || toks[0].eq("delete")) {
            if (nt < 2) {
                printf("ERR usage: del <key>\n");
                last_rc = CLDB_EXIT_USAGE;
                continue;
            }
            CPLUS_NULLABLE char *key = NULL;
            int klen = 0;
            if (toks[1].unquote(&key, &klen) != 0 || !key) {
                free(key);
                printf("ERR invalid escape\n");
                last_rc = CLDB_EXIT_USAGE;
                continue;
            }
            int rc = db->del(key, klen, 1);
            free(key);
            if (rc == CLDB_OK) {
                printf("OK\n");
                last_rc = CLDB_EXIT_OK;
            } else {
                printf("ERR %s\n", rc_name(rc));
                last_rc = rc_exit(rc);
            }
        } else if (toks[0].eq("get")) {
            if (nt < 2) {
                printf("ERR usage: get <key> [--snapshot=N]\n");
                last_rc = CLDB_EXIT_USAGE;
                continue;
            }
            uint64_t snap = 0;
            int hs = 0;
            for (int i = 2; i < nt; i++) {
                if (toks[i].len > 11 && memcmp(toks[i].p, "--snapshot=", 11) == 0) {
                    if (toks[i].u64(11, &snap)) hs = 1;
                }
            }
            int ok = session_get(db, &toks[1], snap, hs);
            last_rc = ok ? CLDB_EXIT_OK : CLDB_EXIT_NOTFOUND;
        } else if (toks[0].eq("scan")) {
            last_rc = session_scan(db, toks, nt);
        } else if (toks[0].eq("snapshot")) {
            uint64_t seq = 0;
            int rc = db->snapshot_add(&seq);
            if (rc == CLDB_OK) printf("snapshot %llu\n", (unsigned long long)seq);
            else printf("ERR snapshot limit reached\n");
        } else if (toks[0].eq("release")) {
            if (nt >= 2 && toks[1].eq("all")) {
                db->nsnapshots = 0;
                printf("OK\n");
            } else if (nt >= 2) {
                uint64_t seq = 0;
                if (parse_u64_arg(toks[1].p, &seq) && db->snapshot_release(seq) == CLDB_OK)
                    printf("OK\n");
                else
                    printf("ERR no such snapshot\n");
            } else {
                printf("ERR usage: release <seq|all>\n");
            }
        } else if (toks[0].eq("flush")) {
            int rc = db->flush_mem();
            if (rc == CLDB_OK) printf("OK\n");
            else printf("ERR %s\n", rc_name(rc));
        } else if (toks[0].eq("compact")) {
            int rc = db->flush_mem();
            if (rc == CLDB_OK) rc = db->compact_all();
            if (rc == CLDB_OK) printf("OK\n");
            else printf("ERR %s\n", rc_name(rc));
        } else if (toks[0].eq("stats")) {
            printf("sequence %llu files %d/%d/%d/%d/%d/%d/%d mem_bytes %zu\n",
                   (unsigned long long)db->last_sequence, db->ver->counts[0], db->ver->counts[1],
                   db->ver->counts[2], db->ver->counts[3], db->ver->counts[4],
                   db->ver->counts[5], db->ver->counts[6], db->mem.bytes);
        } else {
            printf("ERR unknown command (put/get/del/scan/snapshot/release/flush/compact/stats/quit)\n");
            last_rc = CLDB_EXIT_USAGE;
        }
    }
    free(line);
    int rc = db->close_db(1);
    if (rc != CLDB_OK) return rc_exit(rc);
    return last_rc == CLDB_EXIT_USAGE ? CLDB_EXIT_OK : CLDB_EXIT_OK;
}

/* ------------------------------------------------------------------ */
/* bench                                                               */
/* ------------------------------------------------------------------ */

static uint64_t bench_rng(uint64_t *state) {
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static int cmd_bench(char **pos, int npos, const CliOpts *o) {
    if (npos != 1) {
        fprintf(stderr,
                "usage: cleveldb bench <db-dir> [--entries N] [--value-size N] [--gets N] "
                "[--json] [--keep]\n");
        return CLDB_EXIT_USAGE;
    }
    struct stat st;
    if (stat(arg_at(pos, 0), &st) == 0) {
        fprintf(stderr, "cleveldb: bench needs a new directory; '%s' already exists\n", arg_at(pos, 0));
        return CLDB_EXIT_ERR;
    }
    CliOpts bo = *o;
    int exit_code = CLDB_EXIT_OK;
    DB *db = open_db(arg_at(pos, 0), &bo, 1, 0, &exit_code);
    if (!db) return exit_code;
    int n = o->entries;
    int vsize = o->value_size;
    int ng = o->gets;
    char *value = (char *)malloc((size_t)vsize + 1);
    if (!value) {
        db->close_db(0);
        return CLDB_EXIT_ERR;
    }
    for (int i = 0; i < vsize; i++) value[i] = (char)('a' + (i % 26));
    value[vsize] = 0;
    int chunk = 1000;
    char *keys = (char *)malloc((size_t)chunk * 24);
    if (!keys) {
        free(value);
        db->close_db(0);
        return CLDB_EXIT_ERR;
    }
    double t0 = cldb_now_ms();
    for (int base = 0; base < n; base += chunk) {
        int cnt = n - base;
        if (cnt > chunk) cnt = chunk;
        OpList ops;
        ops.init();
        for (int i = 0; i < cnt; i++) {
            char kb[32];
            snprintf(kb, sizeof(kb), "key%08d", base + i);
            int kl = (int)strlen(kb);
            if (ops.add(CLDB_KIND_PUT, kb, kl, value, vsize) != 0) {
                ops.drop();
                free(keys);
                free(value);
                db->close_db(0);
                return CLDB_EXIT_ERR;
            }
        }
        int rc = db->write_batch(&ops, 0);
        ops.drop();
        if (rc != CLDB_OK) {
            fprintf(stderr, "cleveldb: bench write failed: %s\n", rc_name(rc));
            free(keys);
            free(value);
            db->close_db(0);
            return rc_exit(rc);
        }
    }
    double put_ms = cldb_now_ms() - t0;
    uint64_t wal_bytes = db->m.wal_bytes_written;
    uint64_t sst_bytes = db->ps.sst_bytes;
    uint64_t flushes = db->m.flushes;
    uint64_t compactions = db->m.compactions;

    int mask_n = 1;
    while (mask_n < n) mask_n <<= 1;
    /* point lookups: 90% hits, 10% misses */
    uint64_t rng = 0x123456789abcdefULL;
    double g0 = cldb_now_ms();
    int hits = 0;
    for (int i = 0; i < ng; i++) {
        char kb[32];
        uint64_t r = bench_rng(&rng);
        int miss = (int)(r % 10u) == 0;
        int idx = (int)((r >> 8) & (uint64_t)(mask_n - 1));
        if (idx >= n) idx -= n;
        if (miss) {
            snprintf(kb, sizeof(kb), "miss%08d", idx);
        } else {
            snprintf(kb, sizeof(kb), "key%08d", idx);
        }
        CPLUS_NULLABLE char *val = NULL;
        int vlen = 0;
        int rc = db->get(kb, (int)strlen(kb), 0, &val, &vlen);
        if (rc == CLDB_OK) {
            hits++;
            free(val);
        } else if (rc != CLDB_NOT_FOUND) {
            fprintf(stderr, "cleveldb: bench get failed: %s\n", rc_name(rc));
            free(keys);
            free(value);
            db->close_db(0);
            return rc_exit(rc);
        }
    }
    double get_ms = cldb_now_ms() - g0;

    /* full forward scan and reverse scan */
    UserIter u;
    int rc = db->iter_init(&u, 0);
    if (rc != CLDB_OK) {
        free(keys);
        free(value);
        db->close_db(0);
        return rc_exit(rc);
    }
    double s0 = cldb_now_ms();
    uint64_t scanned = 0;
    u.seek_to_first();
    while (u.next()) scanned++;
    double scan_ms = cldb_now_ms() - s0;
    double r0 = cldb_now_ms();
    uint64_t rscanned = 0;
    u.seek_to_last();
    while (u.next()) rscanned++;
    double rscan_ms = cldb_now_ms() - r0;
    u.destroy();

    rc = db->close_db(1);
    if (rc != CLDB_OK) {
        free(keys);
        free(value);
        return CLDB_EXIT_ERR;
    }
    /* reopen + compact timings */
    double o0 = cldb_now_ms();
    db = open_db(arg_at(pos, 0), &bo, 0, 0, &exit_code);
    if (!db) {
        free(keys);
        free(value);
        return exit_code;
    }
    double reopen_ms = cldb_now_ms() - o0;
    double c0 = cldb_now_ms();
    rc = db->compact_all();
    double compact_ms = cldb_now_ms() - c0;
    int compact_ok = rc == CLDB_OK;
    uint64_t final_bytes = 0;
    Version *ver = db->ver;
    for (int l = 0; l < CLDB_MAX_LEVELS; l++) final_bytes += ver->level_bytes(l);
    /* post-compaction point lookups (bloom + index on SSTs) */
    double g2 = cldb_now_ms();
    int hits2 = 0;
    for (int i = 0; i < ng; i++) {
        char kb[32];
        uint64_t r = bench_rng(&rng);
        int idx = (int)((r >> 8) & (uint64_t)(mask_n - 1));
        if (idx >= n) idx -= n;
        snprintf(kb, sizeof(kb), "key%08d", idx);
        CPLUS_NULLABLE char *val = NULL;
        int vlen = 0;
        if (db->get(kb, (int)strlen(kb), 0, &val, &vlen) == CLDB_OK) {
            hits2++;
            free(val);
        }
    }
    double get2_ms = cldb_now_ms() - g2;
    db->close_db(0);

    double put_s = put_ms / 1000.0;
    double get_s = get_ms / 1000.0;
    double get2_s = get2_ms / 1000.0;
    double scan_s = scan_ms / 1000.0;
    double rscan_s = rscan_ms / 1000.0;
    double put_ops = put_s > 0 ? (double)n / put_s : 0.0;
    double get_ops = get_s > 0 ? (double)ng / get_s : 0.0;
    double get2_ops = get2_s > 0 ? (double)ng / get2_s : 0.0;
    double scan_ops = scan_s > 0 ? (double)scanned / scan_s : 0.0;
    double rscan_ops = rscan_s > 0 ? (double)rscanned / rscan_s : 0.0;
    double put_mb = put_s > 0 ? (double)n * (double)vsize / (1024.0 * 1024.0) / put_s : 0.0;
    if (o->json) {
        printf("{\n");
        printf("  \"entries\": %d,\n", n);
        printf("  \"value_size\": %d,\n", vsize);
        printf("  \"gets\": %d,\n", ng);
        printf("  \"put_ms\": %.2f,\n", put_ms);
        printf("  \"put_ops_per_sec\": %.0f,\n", put_ops);
        printf("  \"put_mb_per_sec\": %.2f,\n", put_mb);
        printf("  \"get_ms\": %.2f,\n", get_ms);
        printf("  \"get_ops_per_sec\": %.0f,\n", get_ops);
        printf("  \"get_hits\": %d,\n", hits);
        printf("  \"scan_ms\": %.2f,\n", scan_ms);
        printf("  \"scan_entries\": %llu,\n", (unsigned long long)scanned);
        printf("  \"scan_entries_per_sec\": %.0f,\n", scan_ops);
        printf("  \"reverse_scan_ms\": %.2f,\n", rscan_ms);
        printf("  \"reverse_scan_entries\": %llu,\n", (unsigned long long)rscanned);
        printf("  \"reverse_scan_entries_per_sec\": %.0f,\n", rscan_ops);
        printf("  \"reopen_ms\": %.2f,\n", reopen_ms);
        printf("  \"compact_ms\": %.2f,\n", compact_ms);
        printf("  \"compact_ok\": %s,\n", compact_ok ? "true" : "false");
        printf("  \"get_after_compact_ms\": %.2f,\n", get2_ms);
        printf("  \"get_after_compact_ops_per_sec\": %.0f,\n", get2_ops);
        printf("  \"get_after_compact_hits\": %d,\n", hits2);
        printf("  \"wal_bytes\": %llu,\n", (unsigned long long)wal_bytes);
        printf("  \"sst_bytes_before_compact\": %llu,\n", (unsigned long long)sst_bytes);
        printf("  \"sst_bytes_after_compact\": %llu,\n", (unsigned long long)final_bytes);
        printf("  \"memtable_flushes\": %llu,\n", (unsigned long long)flushes);
        printf("  \"auto_compactions\": %llu\n", (unsigned long long)compactions);
        printf("}\n");
    } else {
        printf("cleveldb bench: %d entries x %d-byte values, %d random point lookups\n", n, vsize,
               ng);
        printf("  write (batches of 1000)  %9.2f ms  %10.0f ops/s  %8.2f MB/s\n", put_ms, put_ops,
               put_mb);
        printf("  random get               %9.2f ms  %10.0f ops/s  (hits %d/%d)\n", get_ms, get_ops,
               hits, ng);
        printf("  forward scan             %9.2f ms  %10.0f entries/s (%llu entries)\n", scan_ms,
               scan_ops, (unsigned long long)scanned);
        printf("  reverse scan             %9.2f ms  %10.0f entries/s (%llu entries)\n", rscan_ms,
               rscan_ops, (unsigned long long)rscanned);
        printf("  reopen                   %9.2f ms\n", reopen_ms);
        printf("  compact                  %9.2f ms  %s\n", compact_ms, compact_ok ? "ok" : "FAILED");
        printf("  get after compact        %9.2f ms  %10.0f ops/s  (hits %d/%d)\n", get2_ms,
               get2_ops, hits2, ng);
        printf("  bytes: wal=%llu sst_before_compact=%llu sst_after_compact=%llu\n",
               (unsigned long long)wal_bytes, (unsigned long long)sst_bytes,
               (unsigned long long)final_bytes);
        printf("  memtable flushes=%llu auto compactions=%llu\n", (unsigned long long)flushes,
               (unsigned long long)compactions);
    }
    free(keys);
    free(value);
    if (!o->keep) {
        CliOpts d = CliOpts();
        ;
        d.yes = 1;
        char *dp[1];
        dp[0] = arg_at(pos, 0);
        cmd_destroy(dp, 1, &d);
    }
    return compact_ok ? CLDB_EXIT_OK : CLDB_EXIT_ERR;
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

static int st_failures = 0;
static int st_checks = 0;

static void st_check(int cond, const char *name) {
    st_checks++;
    if (cond) {
        printf("  ok   %s\n", name);
    } else {
        st_failures++;
        printf("  FAIL %s\n", name);
    }
}

static int st_get_equals(DB *db, const char *k, int klen, uint64_t snap, const char *want,
                         int wlen) {
    CPLUS_NULLABLE char *val = NULL;
    int vlen = 0;
    int rc = db->get(k, klen, snap, &val, &vlen);
    int ok = 0;
    if (rc == CLDB_OK) {
        if (vlen == wlen && val != NULL) {
            ok = 1;
            for (int i = 0; i < wlen; i++) {
                if ((char)cldb_byte_at(val, (size_t)i) != (char)cldb_byte_at(want, (size_t)i)) {
                    ok = 0;
                    break;
                }
            }
        }
        free(val);
    }
    return ok;
}

static int st_get_missing(DB *db, const char *k, int klen, uint64_t snap) {
    CPLUS_NULLABLE char *val = NULL;
    int vlen = 0;
    int rc = db->get(k, klen, snap, &val, &vlen);
    if (rc == CLDB_OK) {
        free(val);
    }
    return rc == CLDB_NOT_FOUND;
}

static int selftest_run(void) {
    st_failures = 0;
    st_checks = 0;
    uint64_t dummy_corrupt = 0;
    char tmpl[256];
    snprintf(tmpl, sizeof(tmpl), "/tmp/cldb-selftest-%d-XXXXXX", (int)getpid());
    char *root = mkdtemp(tmpl);
    if (!root) {
        fprintf(stderr, "selftest: mkdtemp failed\n");
        return 1;
    }
    printf("cleveldb selftest (dir %s)\n", root);
    /* ---- test 1: basic put/get/overwrite/delete + flush/reopen ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t1", root);
        Options op = Options();
        DB *db1 = (DB *)0;
        int rc = db_open(dir, &op, 1, 0, &db1, &dummy_corrupt);
        st_check(rc == CLDB_OK && db1 != (DB *)0, "open fresh database");
        if (db1) {
            st_check(db1->put("alpha", 5, "one", 3, 1) == CLDB_OK, "put alpha");
            st_check(db1->put("beta", 4, "two", 3, 1) == CLDB_OK, "put beta");
            st_check(st_get_equals(db1, "alpha", 5, 0, "one", 3), "get alpha returns one");
            st_check(db1->put("alpha", 5, "ONE!", 4, 1) == CLDB_OK, "overwrite alpha");
            st_check(st_get_equals(db1, "alpha", 5, 0, "ONE!", 4),
                     "get alpha returns overwritten value");
            st_check(db1->del("beta", 4, 1) == CLDB_OK, "delete beta");
            st_check(st_get_missing(db1, "beta", 4, 0), "deleted key is not found");
            st_check(st_get_missing(db1, "missing", 7, 0), "missing key is not found");
            st_check(db1->close_db(1) == CLDB_OK, "clean close flushes memtable");
            DB *db2 = (DB *)0;
            rc = db_open(dir, &op, 0, 0, &db2, &dummy_corrupt);
            st_check(rc == CLDB_OK && db2 != (DB *)0 && db2->ver->counts[0] == 1,
                     "reopen sees one L0 SSTable from the flush");
            if (db2) {
                st_check(st_get_equals(db2, "alpha", 5, 0, "ONE!", 4),
                         "value survives flush + reopen");
                db2->close_db(1);
            }
        }
    }
    /* ---- test 2: atomic batch ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t2", root);
        Options op = Options();
        DB *db = (DB *)0;
        if (db_open(dir, &op, 1, 0, &db, &dummy_corrupt) == CLDB_OK && db) {
            OpList ops;
            ops.init();
            ops.add(CLDB_KIND_PUT, "b1", 2, "v1", 2);
            ops.add(CLDB_KIND_PUT, "b2", 2, "v2", 2);
            ops.add(CLDB_KIND_PUT, "b1", 2, "v3", 2);
            int rc = db->write_batch(&ops, 1);
            ops.drop();
            st_check(rc == CLDB_OK, "write batch of 3 ops");
            st_check(st_get_equals(db, "b1", 2, 0, "v3", 2), "batch applies ops in order");
            st_check(st_get_equals(db, "b2", 2, 0, "v2", 2), "batch second key present");
            st_check(db->last_sequence == 3, "batch advances sequence by op count");
            db->close_db(1);
        }
    }
    /* ---- test 3: iterator ordering property ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t3", root);
        Options op = Options();
        op.write_buffer_size = 2048;
        DB *db = (DB *)0;
        if (db_open(dir, &op, 1, 0, &db, &dummy_corrupt) == CLDB_OK && db) {
            int nk = 600;
            int trc = CLDB_OK;
            OpList ops;
            ops.init();
            for (int i = 0; i < nk; i++) {
                int idx = (i * 37 + 11) % nk;
                char kb[24];
                char vb[16];
                snprintf(kb, sizeof(kb), "k%04d", idx);
                snprintf(vb, sizeof(vb), "v%d", i);
                ops.add(CLDB_KIND_PUT, kb, (int)strlen(kb), vb, (int)strlen(vb));
                if (ops.len >= 37 || i == nk - 1) {
                    trc = db->write_batch(&ops, 0);
                    ops.drop();
                    ops.init();
                    if (trc != CLDB_OK) break;
                }
            }
            ops.drop();
            st_check(trc == CLDB_OK, "out-of-order batches insert 600 keys");
            UserIter u;
            int irc = db->iter_init(&u, 0);
            int sorted = 1;
            int count = 0;
            char prev[32];
            prev[0] = 0;
            u.seek_to_first();
            while (u.next()) {
                const IEntry *e = u.entry();
                char kb[32];
                int kl = e->uklen < 31 ? e->uklen : 31;
                memcpy(kb, e->ukey, (size_t)kl);
                kb[kl] = 0;
                if (count > 0 && strcmp(prev, kb) >= 0) sorted = 0;
                memcpy(prev, kb, (size_t)kl + 1);
                count++;
            }
            int ferr = u.error;
            u.destroy();
            st_check(irc == CLDB_OK && ferr == 0 && sorted && count == nk,
                     "forward iterator is strictly ordered and returns every key");
            irc = db->iter_init(&u, 0);
            char first_rev[32];
            first_rev[0] = 0;
            int rev_count = 0;
            int rev_sorted = 1;
            char prevr[32];
            prevr[0] = 0;
            u.seek_to_last();
            while (u.next()) {
                const IEntry *e = u.entry();
                char kb[32];
                int kl = e->uklen < 31 ? e->uklen : 31;
                memcpy(kb, e->ukey, (size_t)kl);
                kb[kl] = 0;
                if (rev_count == 0) memcpy(first_rev, kb, (size_t)kl + 1);
                if (rev_count > 0 && strcmp(prevr, kb) <= 0) rev_sorted = 0;
                memcpy(prevr, kb, (size_t)kl + 1);
                rev_count++;
            }
            int rerr = u.error;
            u.destroy();
            st_check(irc == CLDB_OK && rerr == 0 && rev_sorted && rev_count == nk,
                     "reverse iterator is strictly descending and returns every key");
            st_check(strcmp(first_rev, "k0599") == 0,
                     "reverse iterator starts at the largest key");
            st_check(db->m.flushes > 0, "small write buffer triggered memtable flushes");
            st_check(db->m.compactions > 0, "flushes triggered automatic compaction");
            db->close_db(1);
        }
    }
    /* ---- test 4: snapshot isolation ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t4", root);
        Options op = Options();
        op.write_buffer_size = 256;
        DB *db = (DB *)0;
        if (db_open(dir, &op, 1, 0, &db, &dummy_corrupt) == CLDB_OK && db) {
            for (int i = 0; i < 40; i++) {
                char vb[16];
                snprintf(vb, sizeof(vb), "old%d", i);
                db->put("snapkey", 7, vb, (int)strlen(vb), 0);
                char kb[24];
                snprintf(kb, sizeof(kb), "pad%03d", i);
                db->put(kb, (int)strlen(kb), "padding-padding-padding-padding", 31, 0);
            }
            uint64_t snap = 0;
            st_check(db->snapshot_add(&snap) == CLDB_OK, "take snapshot");
            for (int i = 0; i < 40; i++) {
                char vb[16];
                snprintf(vb, sizeof(vb), "new%d", i);
                db->put("snapkey", 7, vb, (int)strlen(vb), 0);
                char kb[24];
                snprintf(kb, sizeof(kb), "padx%03d", i);
                db->put(kb, (int)strlen(kb), "padding-padding-padding-padding", 31, 0);
            }
            st_check(st_get_equals(db, "snapkey", 7, snap, "old39", 5),
                     "snapshot read sees the old value");
            st_check(st_get_equals(db, "snapkey", 7, 0, "new39", 5),
                     "latest read sees the new value");
            int crc = db->flush_mem();
            if (crc == CLDB_OK) crc = db->compact_all();
            st_check(crc == CLDB_OK && st_get_equals(db, "snapkey", 7, snap, "old39", 5),
                     "snapshot read survives compaction");
            db->snapshot_release(snap);
            st_check(db->nsnapshots == 0, "snapshot release");
            db->close_db(1);
        }
    }
    /* ---- test 5: manual compaction merges levels ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t5", root);
        Options op = Options();
        op.write_buffer_size = 512;
        op.base_level_size = 4096;
        DB *db = (DB *)0;
        if (db_open(dir, &op, 1, 0, &db, &dummy_corrupt) == CLDB_OK && db) {
            for (int i = 0; i < 300; i++) {
                char kb[24];
                snprintf(kb, sizeof(kb), "user:%05d", i);
                char vb[64];
                snprintf(vb, sizeof(vb), "record-%d-%s", i,
                         "0123456789abcdef0123456789abcdef");
                db->put(kb, (int)strlen(kb), vb, (int)strlen(vb), 0);
            }
            int crc = db->flush_mem();
            if (crc == CLDB_OK) crc = db->compact_all();
            st_check(crc == CLDB_OK && db->ver->counts[0] == 0 && db->ver->counts[1] >= 1,
                     "manual compaction leaves data in L1 only");
            int found = 0;
            for (int i = 0; i < 300; i++) {
                char kb[24];
                snprintf(kb, sizeof(kb), "user:%05d", i);
                char vb[64];
                snprintf(vb, sizeof(vb), "record-%d-%s", i,
                         "0123456789abcdef0123456789abcdef");
                if (st_get_equals(db, kb, (int)strlen(kb), 0, vb, (int)strlen(vb))) found++;
            }
            st_check(found == 300, "all 300 keys intact after compaction");
            db->close_db(1);
        }
    }
    /* ---- test 6: WAL crash recovery ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t6", root);
        Options op = Options();
        DB *a = (DB *)0;
        if (db_open(dir, &op, 1, 0, &a, &dummy_corrupt) == CLDB_OK && a) {
            a->put("crash:a", 7, "durable-a", 9, 1);
            a->put("crash:b", 7, "durable-b", 9, 1);
            /* simulate a crash: skip the clean-close flush so only the WAL holds data */
            a->close_db(0);
            uint64_t corrupt = 0;
            DB *b = (DB *)0;
            int rc = db_open(dir, &op, 0, 0, &b, &corrupt);
            int ok = rc == CLDB_OK && b != (DB *)0 && corrupt == 0 &&
                     st_get_equals(b, "crash:a", 7, 0, "durable-a", 9) &&
                     st_get_equals(b, "crash:b", 7, 0, "durable-b", 9);
            if (b) b->close_db(1);
            st_check(ok, "WAL replay recovers unflushed writes after a simulated crash");
        }
    }
    /* ---- test 7: corrupt WAL tail is truncated, good records survive ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t7", root);
        Options op = Options();
        DB *a = (DB *)0;
        if (db_open(dir, &op, 1, 0, &a, &dummy_corrupt) == CLDB_OK && a) {
            a->put("good1", 5, "value1", 6, 1);
            a->put("good2", 5, "value2", 6, 1);
            char wname[64];
            char wpath[1024];
            cldb_num_name(wname, sizeof(wname), a->log_number, "log");
            cldb_file_path(wpath, sizeof(wpath), a->dir, wname);
            a->close_db(0);
            int fd = open(wpath, O_WRONLY | O_APPEND);
            if (fd >= 0) {
                unsigned char junk[23];
                memset(junk, 0xAB, sizeof(junk));
                ssize_t wr = write(fd, junk, sizeof(junk));
                (void)wr;
                close(fd);
            }
            uint64_t corrupt = 0;
            DB *b = (DB *)0;
            int rc = db_open(dir, &op, 0, 0, &b, &corrupt);
            int ok = rc == CLDB_OK && b != (DB *)0 && corrupt >= 1 &&
                     st_get_equals(b, "good1", 5, 0, "value1", 6) &&
                     st_get_equals(b, "good2", 5, 0, "value2", 6);
            if (b) b->close_db(1);
            st_check(ok, "corrupt WAL tail is detected, truncated, prior records kept");
        }
    }
    /* ---- test 8: corrupt SST block is detected, not silently misread ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t8", root);
        Options op = Options();
        DB *a = (DB *)0;
        if (db_open(dir, &op, 1, 0, &a, &dummy_corrupt) == CLDB_OK && a) {
            for (int i = 0; i < 50; i++) {
                char kb[24];
                snprintf(kb, sizeof(kb), "c%03d", i);
                a->put(kb, (int)strlen(kb), "payload-payload", 15, 0);
            }
            a->close_db(1);
            DB *b = (DB *)0;
            int rc2 = db_open(dir, &op, 0, 0, &b, &dummy_corrupt);
            if (rc2 == CLDB_OK && b) {
                uint64_t fnum = b->ver->levels[0][0].number;
                char fname[64];
                char fpath[1024];
                cldb_num_name(fname, sizeof(fname), fnum, "sst");
                cldb_file_path(fpath, sizeof(fpath), b->dir, fname);
                b->close_db(1);
                int fd = open(fpath, O_RDWR);
                if (fd >= 0) {
                    unsigned char bv = 0;
                    if (pread(fd, &bv, 1, 8) == 1) {
                        bv = (unsigned char)(bv ^ 0xFF);
                        ssize_t wr = pwrite(fd, &bv, 1, 8);
                        (void)wr;
                    }
                    close(fd);
                }
                DB *c = (DB *)0;
                uint64_t corrupt = 0;
                int rc3 = db_open(dir, &op, 0, 0, &c, &corrupt);
                int saw_corrupt = 0;
                if (rc3 == CLDB_OK && c) {
                    for (int i = 0; i < 50 && !saw_corrupt; i++) {
                        char kb[24];
                        snprintf(kb, sizeof(kb), "c%03d", i);
                        CPLUS_NULLABLE char *val = NULL;
                        int vlen = 0;
                        int grc = c->get(kb, (int)strlen(kb), 0, &val, &vlen);
                        if (grc == CLDB_CORRUPT) saw_corrupt = 1;
                        if (grc == CLDB_OK) free(val);
                    }
                    c->close_db(1);
                } else if (rc3 == CLDB_CORRUPT) {
                    saw_corrupt = 1;
                }
                st_check(saw_corrupt, "flipped SST block byte is reported as corruption");
            } else {
                st_check(0, "reopen for corruption test");
            }
        }
    }
    /* ---- test 9: bloom filter avoids reads for absent keys ---- */
    {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/t9", root);
        Options op = Options();
        DB *a = (DB *)0;
        if (db_open(dir, &op, 1, 0, &a, &dummy_corrupt) == CLDB_OK && a) {
            for (int i = 0; i < 200; i++) {
                char kb[24];
                snprintf(kb, sizeof(kb), "bloom%04d", i);
                a->put(kb, (int)strlen(kb), "yes", 3, 0);
            }
            a->close_db(1);
            DB *b = (DB *)0;
            db_open(dir, &op, 0, 0, &b, &dummy_corrupt);
            if (b) {
                int absent_false_hits = 0;
                int present_missing = 0;
                for (int i = 0; i < 200; i++) {
                    char kb[24];
                    snprintf(kb, sizeof(kb), "bloom%04d", i);
                    if (!st_get_equals(b, kb, (int)strlen(kb), 0, "yes", 3)) present_missing++;
                }
                for (int i = 0; i < 199; i++) {
                    char kb[24];
                    snprintf(kb, sizeof(kb), "bloom%04dz", i);
                    CPLUS_NULLABLE char *val = NULL;
                    int vlen = 0;
                    int grc = b->get(kb, (int)strlen(kb), 0, &val, &vlen);
                    if (grc == CLDB_OK) {
                        absent_false_hits++;
                        free(val);
                    }
                }
                st_check(present_missing == 0, "bloom filter never has false negatives");
                st_check(b->m.bloom_misses > 150,
                         "bloom filter rejects most absent keys before reading blocks");
                (void)absent_false_hits;
                b->close_db(1);
            }
        }
    }
    printf("selftest: %d/%d checks passed\n", st_checks - st_failures, st_checks);
    /* cleanup */
    DIR *d = opendir(root);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            char sub[640];
            snprintf(sub, sizeof(sub), "%s/%s", root, de->d_name);
            DIR *sd = opendir(sub);
            if (sd) {
                struct dirent *sde;
                while ((sde = readdir(sd)) != NULL) {
                    if (strcmp(sde->d_name, ".") == 0 || strcmp(sde->d_name, "..") == 0) continue;
                    char f[1200];
                    snprintf(f, sizeof(f), "%s/%s", sub, sde->d_name);
                    unlink(f);
                }
                closedir(sd);
                rmdir(sub);
            } else {
                unlink(sub);
            }
        }
        closedir(d);
    }
    rmdir(root);
    return st_failures == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* help                                                                */
/* ------------------------------------------------------------------ */

static void print_help(void) {
    printf(
        "cleveldb %s - embedded ordered key-value database (LSM-tree) written in C+\n"
        "\n"
        "usage:\n"
        "  cleveldb <command> [arguments] [options]\n"
        "  cleveldb --help | --version | --selftest\n"
        "\n"
        "commands:\n"
        "  init <db>                       create a new database directory\n"
        "  put <db> <key> <value>          insert or overwrite a key\n"
        "  get <db> <key>                  print the value (exit 3 when missing)\n"
        "  del <db> <key>                  delete a key (alias: delete)\n"
        "  batch <db> <file|->             apply put/del lines as one atomic batch\n"
        "  import <db> <file|->            load put/del lines in chunked batches\n"
        "  export <db>                     print live entries as put lines\n"
        "  scan <db>                       iterate live entries in key order\n"
        "  flush <db>                      write the memtable to a new L0 SSTable\n"
        "  compact <db>                    merge all SSTables into fresh L1 files\n"
        "  stats <db>                      print layout, persisted and runtime metrics\n"
        "  verify <db>                     check CRCs, ordering, bloom filters and the WAL\n"
        "  dump <db>                       print raw internal entries (all versions)\n"
        "  session <db>                    command session on stdin (snapshots, scans)\n"
        "  bench <new-dir>                 run an in-process benchmark\n"
        "  destroy <db> --yes              delete a database directory\n"
        "\n"
        "engine options:\n"
        "  --write-buffer SIZE             memtable flush threshold (default 1M)\n"
        "  --block-size N                  SSTable data block target (default 4096)\n"
        "  --target-file SIZE              compaction output file size (default 2M)\n"
        "  --base-level SIZE               L1 size target, x10 per deeper level (default 2M)\n"
        "  --bloom-bits N                  Bloom filter bits per key (default 10, 0 = off)\n"
        "  --no-bloom                      disable Bloom filters\n"
        "  --max-l0 N                      L0 file count that triggers compaction (default 4)\n"
        "  --sync / --no-sync              fsync the WAL on every write (default sync)\n"
        "  --no-flush                      do not flush the memtable on clean exit\n"
        "  --snapshot N                    read at sequence number N\n"
        "\n"
        "scan options: --from K  --to K (exclusive)  --limit N  --reverse  --keys-only  --json\n"
        "get options:  --raw (no trailing newline)\n"
        "other:        --json (stats/verify/bench)  --yes (destroy)  --keep (bench)\n"
        "              --entries N  --value-size N  --gets N  --chunk N  --verbose\n"
        "\n"
        "batch / export line format:\n"
        "  put <key> <value>    (bytes escaped: \\n \\r \\t \\\\ \\xHH; spaces are \\x20)\n"
        "  del <key>\n"
        "  lines starting with # are comments\n"
        "\n"
        "session commands: put del get scan snapshot release flush compact stats quit\n"
        "exit codes: 0 ok, 1 error, 2 usage, 3 key not found, 4 corruption\n",
        CLDB_VERSION);
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    char *args[64];
    int nargs = argc;
    if (nargs > 64) nargs = 64;
    if (nargs > 0) memcpy(args, argv, sizeof(char *) * (size_t)nargs);
    if (argc < 2) {
        print_help();
        return CLDB_EXIT_USAGE;
    }
    const char *cmd = arg_at(args, 1);
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        print_help();
        return CLDB_EXIT_OK;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "version") == 0) {
        printf("cleveldb %s\n", CLDB_VERSION);
        return CLDB_EXIT_OK;
    }
    if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0) {
        return selftest_run();
    }
    /* reject unknown commands before parsing options */
    static const char *known[] = {"init", "put",  "set",    "get",    "del",    "delete",
                                  "batch", "import", "export", "scan", "flush",  "compact",
                                  "stats", "verify", "dump",   "session", "bench", "destroy",
                                  (const char *)0};
    int is_known = 0;
    for (int i = 0; known[i] != (const char *)0; i++) {
        if (strcmp(cmd, known[i]) == 0) {
            is_known = 1;
            break;
        }
    }
    if (!is_known) {
        fprintf(stderr, "cleveldb: unknown command '%s' (see --help)\n", cmd);
        return CLDB_EXIT_USAGE;
    }
    CliOpts o = CliOpts();
    ;
    char *pos[8];
    int npos = 0;
    if (o.parse(nargs, args, 2, pos, 8, &npos) != 0) return CLDB_EXIT_USAGE;
    if (strcmp(cmd, "init") == 0) return cmd_init(pos, npos, &o);
    if (strcmp(cmd, "put") == 0 || strcmp(cmd, "set") == 0) return cmd_put(pos, npos, &o);
    if (strcmp(cmd, "get") == 0) return cmd_get(pos, npos, &o);
    if (strcmp(cmd, "del") == 0 || strcmp(cmd, "delete") == 0) return cmd_del(pos, npos, &o);
    if (strcmp(cmd, "batch") == 0) return cmd_batch(pos, npos, &o);
    if (strcmp(cmd, "import") == 0) return cmd_import(pos, npos, &o);
    if (strcmp(cmd, "export") == 0) return cmd_export(pos, npos, &o);
    if (strcmp(cmd, "scan") == 0) {
        if (npos != 1) {
            fprintf(stderr,
                    "usage: cleveldb scan <db> [--from K] [--to K] [--limit N] [--reverse] "
                    "[--snapshot N] [--keys-only] [--json]\n");
            return CLDB_EXIT_USAGE;
        }
        int exit_code = CLDB_EXIT_OK;
        DB *db = open_db(arg_at(pos, 0), &o, 0, 1, &exit_code);
        if (!db) return exit_code;
        int rc = scan_and_print(db, &o);
        db->close_db(0);
        return rc;
    }
    if (strcmp(cmd, "flush") == 0) return cmd_flush(pos, npos, &o);
    if (strcmp(cmd, "compact") == 0) return cmd_compact(pos, npos, &o);
    if (strcmp(cmd, "stats") == 0) return cmd_stats(pos, npos, &o);
    if (strcmp(cmd, "verify") == 0) return cmd_verify(pos, npos, &o);
    if (strcmp(cmd, "dump") == 0) return cmd_dump(pos, npos, &o);
    if (strcmp(cmd, "session") == 0) return cmd_session(pos, npos, &o);
    if (strcmp(cmd, "bench") == 0) return cmd_bench(pos, npos, &o);
    if (strcmp(cmd, "destroy") == 0) return cmd_destroy(pos, npos, &o);
    return CLDB_EXIT_USAGE;
}
