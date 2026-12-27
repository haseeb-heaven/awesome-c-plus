/* bjq: streaming JSON query tool in C+.
 * See cjq/README.md for the query subset, options and C+ features. */
#include "cjq_run.hp"

#include <errno.h>
#include <sys/stat.h>

static const char *BJQ_HELP =
"bjq - a streaming JSON query tool\n\nUsage: bjq [options] [--] FILTER [FILE...]\n\nOptions:\n  -c, --compact-output  one line per value\n  -r, --raw-output      write strings without their quotes\n      --raw-output0     write strings without quotes, NUL after each value\n  -j, --join-output     raw strings, no newline after each value\n  -S, --sort-keys       write objects' keys in sorted order\n  -s, --slurp           read the whole input as one array\n  -R, --raw-input       read each line of input as a string\n  -n, --null-input      run the filter once with null as its input\n  -e, --exit-status     the exit code says whether the last value was truthy\n  -M, --monochrome-output  never colorize output (bjq never does)\n      --unbuffered      flush after every value\n      --tab             indent with one tab per level\n      --indent N        indent with N spaces per level (0..7, default 2)\n  -f, --from-file F     read the filter from a file\n      --arg N V         bind the string VALUE to NAME\n      --argjson N V     bind the JSON value VALUE to NAME\n      --slurpfile N F   bind the JSON values of file F as an array to NAME\n      --rawfile N F     bind the whole text of file F to NAME\n      --args            read the remaining arguments as strings (ARGS.positional)\n      --jsonargs        read the remaining arguments as JSON texts (ARGS.positional)\n  -h, --help            this text\n  -V, --version         the version\n\nWith no FILE, or when FILE is -, read standard input (use -- - for a literal -).\n";

static const char *BJQ_VERSION = "bjq 0.1.2\n";

class BjBuf {
    char *data;
    size_t len;
    size_t cap;

    BjBuf() {
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void drop(void) {
        free(this->data);
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void reset(void) {
        this->len = 0;
    }

    void reserve_total(size_t need) {
        if (need + 1u > this->cap) {
            size_t ncap = this->cap == 0u ? 8192u : this->cap * 2u;
            while (ncap < need + 1u)
                ncap *= 2u;
            char *next = (char *)realloc(this->data, ncap);
            if (next == (char *)0) abort();
            this->data = next;
            this->cap = ncap;
        }
    }

    void append(const char *p, size_t n) {
        this->reserve_total(this->len + n);
        if (n > 0u)
            memcpy(this->data + this->len, p, n);
        this->len += n;
        this->data[this->len] = 0;
    }
};

class BjStrVec {
    const char **items;
    size_t count;
    size_t cap;

    BjStrVec() {
        this->items = (const char **)0;
        this->count = 0;
        this->cap = 0;
    }

    void drop(void) {
        free(this->items);
        this->items = (const char **)0;
        this->count = 0;
        this->cap = 0;
    }

    void push(const char *s) {
        if (this->count == this->cap) {
            size_t ncap = this->cap == 0u ? 8u : this->cap * 2u;
            const char **next = (const char **)realloc(this->items,
                                                       ncap * sizeof(const char *));
            if (next == (const char **)0) abort();
            this->items = next;
            this->cap = ncap;
        }
        this->items[this->count++] = s;
    }
};

static int bj_read_stream(BjBuf *buf, FILE *fp) {
    struct stat st;
    if (buf->len == 0u && fstat(fileno(fp), &st) == 0 &&
        S_ISREG(st.st_mode) && st.st_size > 0) {
        size_t want = (size_t)st.st_size;
        buf->reserve_total(want);
        while (buf->len < want) {
            size_t got = fread(buf->data + buf->len, 1u, want - buf->len, fp);
            if (got == 0u)
                break;
            buf->len += got;
        }
        buf->data[buf->len] = 0;
        if (!feof(fp)) {
            char *chunk = (char *)malloc(262144u);
            size_t got;
            if (chunk == (char *)0)
                return -1;
            while ((got = fread(chunk, 1u, 262144u, fp)) > 0u)
                buf->append(chunk, got);
            free(chunk);
        }
        return ferror(fp) != 0 ? -1 : 0;
    }
    {
        char *chunk = (char *)malloc(262144u);
        size_t got;
        if (chunk == (char *)0)
            return -1;
        while ((got = fread(chunk, 1u, 262144u, fp)) > 0u)
            buf->append(chunk, got);
        free(chunk);
    }
    return ferror(fp) != 0 ? -1 : 0;
}

static int bj_read_path(BjBuf *buf, const char *path, char *err,
                        size_t errcap) {
    buf->reset();
    FILE *fp = strcmp(path, "-") == 0 ? stdin : fopen(path, "r");
    if (fp == (FILE *)0) {
        snprintf(err, errcap, "Could not open file %s: %s", path,
                 strerror(errno));
        return -1;
    }
    int rc = bj_read_stream(buf, fp);
    int read_err = errno;
    if (fp != stdin)
        fclose(fp);
    if (rc != 0) {
        snprintf(err, errcap, "Could not open file %s: %s", path,
                 strerror(read_err != 0 ? read_err : EIO));
        return -1;
    }
    return 0;
}

static void bj_report_parse_error(const char *label, const char *src,
                                  size_t pos, const char *err) {
    size_t line = 1;
    size_t col = 1;
    size_t i;
    for (i = 0; i < pos; i++) {
        if (src[i] == '\n') {
            line++;
            col = 1;
        } else {
            col++;
        }
    }
    fprintf(stderr, "jq: parse error: %s at %s:%zu:%zu\n", err, label, line,
            col);
}

static int bj_apply(BjRun *rt, BjWriter *w, BjQuery *query, BjValue *input,
                    int raw_strings, int raw0, int join, int unbuffered,
                    int *last_truthy, int *had_output, const char *label) {
    rt->err = nullptr;
    BjList results;
    bj_list_init(&results);
    bj_eval(rt, query, input, &results);
    if (rt->err != nullptr) {
        fprintf(stderr, "jq: error (at %s:1): %s\n", label, rt->err);
        return 1;
    }
    size_t i;
    for (i = 0; i < results.count; i++) {
        if (raw0 && results.items[i]->type == BJ_STR &&
            memchr(results.items[i]->str, 0, results.items[i]->len) !=
                (void *)0) {
            fprintf(stderr,
                    "jq: error (at %s:0): Cannot dump a string containing NUL with --raw-output0 option\n",
                    label);
            return 1;
        }
        bj_emit_value(rt, w, results.items[i], raw_strings, last_truthy,
                      had_output);
        if (raw0)
            bj_w_putc(w, 0);
        else if (!join)
            bj_w_putc(w, '\n');
        if (unbuffered) {
            bj_w_flush(w);
            fflush(w->fp);
        }
    }
    return 0;
}

typedef struct {
    BjValue *value;
    int status;
    size_t next_pos;
    const char *err;
    size_t err_pos;
} BjNext;

static void bj_next_value(BjArena *arena, const char *src, size_t len,
                          size_t pos, BjNext *out) {
    while (pos < len) {
        char c = src[pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            pos++;
        else
            break;
    }
    out->value = nullptr;
    out->status = 0;
    out->next_pos = pos;
    out->err = nullptr;
    out->err_pos = 0;
    if (pos >= len)
        return;
    size_t consumed = 0;
    size_t rel_err = 0;
    const char *e = nullptr;
    BjValue *v = bj_parse_next(arena, src + pos, len - pos, &consumed, &e,
                               &rel_err);
    if (v == nullptr) {
        out->status = -1;
        out->err = e;
        out->err_pos = pos + rel_err;
        out->next_pos = pos;
        return;
    }
    out->value = v;
    out->status = 1;
    out->next_pos = pos + consumed;
}

typedef struct {
    int ok;
    const char *cond_key;
    size_t cond_len;
    int cmp;
    BjValue *lit;
    BjValue *null_v;
    size_t npairs;
    const char *keys[16];
    size_t key_lens[16];
    const char *fields[16];
    size_t field_lens[16];
    size_t nneed;
    const char *need_keys[17];
    size_t need_lens[17];
    size_t cond_need;
    size_t field_need[16];
} BjFastFilter;

static int bj_fast_add_need(BjFastFilter *ff, const char *key, size_t klen) {
    size_t i;
    for (i = 0; i < ff->nneed; i++) {
        if (bj_jp_key_eq(ff->need_keys[i], ff->need_lens[i], key, klen))
            return (int)i;
    }
    if (ff->nneed >= 17u)
        return -1;
    ff->need_keys[ff->nneed] = key;
    ff->need_lens[ff->nneed] = klen;
    ff->nneed++;
    return (int)(ff->nneed - 1u);
}

static int bj_fast_filter_prepare(BjRun *rt, BjQuery *rest,
                                  BjFastFilter *ff) {
    BjQuery *pair;
    size_t np = 0u;
    size_t i;
    memset(ff, 0, sizeof(BjFastFilter));
    if (rest == (BjQuery *)0)
        return 0;
    if (rest->kind != BQ_PIPE)
        return 0;
    {
        BjQuery *sel = rest->a;
        BjQuery *obj = rest->b;
        BjQuery *cmp;
        BjQuery *l;
        BjQuery *r;
        if (sel == (BjQuery *)0 || sel->kind != BQ_SELECT)
            return 0;
        if (obj == (BjQuery *)0 || obj->kind != BQ_OBJECT)
            return 0;
        cmp = sel->a;
        if (cmp == (BjQuery *)0 || cmp->kind != BQ_CMP)
            return 0;
        l = cmp->a;
        r = cmp->b;
        if (l == (BjQuery *)0 || l->kind != BQ_FIELD ||
            l->a == (BjQuery *)0 || l->a->kind != BQ_IDENTITY)
            return 0;
        if (r == (BjQuery *)0 || r->kind != BQ_LITERAL)
            return 0;
        ff->cond_key = l->name;
        ff->cond_len = l->name_len;
        ff->cmp = cmp->cmp;
        ff->lit = bj_lit_value(rt, r);
        if (ff->lit == (BjValue *)0)
            return 0;
        ff->null_v = bj_make_null(rt->lit_arena != (BjArena *)0
                                      ? rt->lit_arena
                                      : rt->arena);
        pair = obj->a;
    }
    while (pair != (BjQuery *)0) {
        BjQuery *fld;
        if (np >= 16u)
            return 0;
        if (pair->kind != BQ_PAIR)
            return 0;
        fld = pair->a;
        if (fld == (BjQuery *)0 || fld->kind != BQ_FIELD ||
            fld->a == (BjQuery *)0 || fld->a->kind != BQ_IDENTITY)
            return 0;
        for (i = 0; i < np; i++) {
            if (ff->key_lens[i] == pair->name_len &&
                memcmp(ff->keys[i], pair->name, pair->name_len) == 0)
                return 0;
        }
        ff->keys[np] = pair->name;
        ff->key_lens[np] = pair->name_len;
        ff->fields[np] = fld->name;
        ff->field_lens[np] = fld->name_len;
        np++;
        pair = pair->next;
    }
    if (np == 0u)
        return 0;
    ff->npairs = np;
    {
        int ci = bj_fast_add_need(ff, ff->cond_key, ff->cond_len);
        if (ci < 0)
            return 0;
        ff->cond_need = (size_t)ci;
        for (i = 0; i < np; i++) {
            int ni = bj_fast_add_need(ff, ff->fields[i], ff->field_lens[i]);
            if (ni < 0)
                return 0;
            ff->field_need[i] = (size_t)ni;
        }
    }
    ff->ok = 1;
    return 1;
}

static int bj_fast_key_less(BjFastFilter *ff, size_t a, size_t b) {
    size_t la = ff->key_lens[a];
    size_t lb = ff->key_lens[b];
    size_t n = la < lb ? la : lb;
    int cmp = memcmp(ff->keys[a], ff->keys[b], n);
    if (cmp != 0)
        return cmp < 0;
    return la < lb;
}

static int bj_key_match(const char *k, size_t klen, const char *want,
                        size_t wlen) {
    size_t i;
    if (klen != wlen)
        return 0;
    if (klen == 0u)
        return 1;
    if (k[0] != want[0])
        return 0;
    for (i = 1; i < klen; i++) {
        if (k[i] != want[i])
            return 0;
    }
    return 1;
}

static int bj_fast_elem(BjRun *rt, BjWriter *w, BjFastFilter *ff,
                        BjArena *elem_arena, const char *src, size_t len,
                        size_t pos, size_t *next_pos, int raw0, int join,
                        int unbuffered, int *last_truthy, int *had_output) {
    BjJsonParser p;
    BjValue *outv[17];
    BjValue *vals[16];
    BjValue *cond = (BjValue *)0;
    size_t order[16];
    size_t i;
    int passed = 0;
    p.src = src;
    p.len = len;
    p.pos = pos;
    p.arena = elem_arena;
    p.err = (const char *)0;
    p.err_pos = 0;
    p.depth = 0;
    for (i = 0; i < ff->nneed; i++)
        outv[i] = (BjValue *)0;
    if (!bj_jp_filter_object(&p, ff->need_keys, ff->need_lens, ff->nneed,
                             outv))
        return 0;
    cond = outv[ff->cond_need];
    for (i = 0; i < ff->npairs; i++)
        vals[i] = outv[ff->field_need[i]];
    {
        BjValue *cv = cond == (BjValue *)0 ? ff->null_v : cond;
        int c = bj_compare_values(cv, ff->lit);
        if (ff->cmp == BQ_CMP_EQ) passed = c == 0;
        else if (ff->cmp == BQ_CMP_NE) passed = c != 0;
        else if (ff->cmp == BQ_CMP_LT) passed = c < 0;
        else if (ff->cmp == BQ_CMP_LE) passed = c <= 0;
        else if (ff->cmp == BQ_CMP_GT) passed = c > 0;
        else passed = c >= 0;
    }
    *next_pos = p.pos;
    if (!passed)
        return 1;
    for (i = 0; i < ff->npairs; i++)
        order[i] = i;
    if (w->sort_keys) {
        size_t a;
        for (a = 1; a < ff->npairs; a++) {
            size_t cur = order[a];
            size_t j = a;
            while (j > 0u && bj_fast_key_less(ff, cur, order[j - 1u])) {
                order[j] = order[j - 1u];
                j--;
            }
            order[j] = cur;
        }
    }
    bj_w_putc(w, '{');
    for (i = 0; i < ff->npairs; i++) {
        size_t k = order[i];
        if (i > 0u)
            bj_w_putc(w, ',');
        if (!w->compact) {
            bj_w_putc(w, '\n');
            bj_indent(w, 1);
        }
        bj_write_json_str(w, ff->keys[k], ff->key_lens[k]);
        bj_w_putc(w, ':');
        if (!w->compact)
            bj_w_putc(w, ' ');
        if (vals[k] != (BjValue *)0)
            bj_write_value(w, vals[k], 1);
        else
            bj_w_cstr(w, "null");
    }
    if (!w->compact) {
        bj_w_putc(w, '\n');
        bj_indent(w, 0);
    }
    bj_w_putc(w, '}');
    if (raw0)
        bj_w_putc(w, 0);
    else if (!join)
        bj_w_putc(w, '\n');
    if (unbuffered) {
        bj_w_flush(w);
        fflush(w->fp);
    }
    *last_truthy = 1;
    *had_output = 1;
    return 1;
}

static int bj_stream_array(BjRun *rt, BjWriter *w, BjQuery *rest,
                           BjFastFilter *ff, BjArena *elem_arena,
                           const char *src, size_t len, size_t *pos_io,
                           const char *label, int raw_strings, int raw0,
                           int join, int unbuffered, int *last_truthy,
                           int *had_output, int *stop_out) {
    BjArena *saved = rt->arena;
    size_t pos = *pos_io + 1u;
    rt->arena = elem_arena;
    while (pos < len && (src[pos] == ' ' || src[pos] == '\t' ||
                         src[pos] == '\n' || src[pos] == '\r'))
        pos++;
    if (pos < len && src[pos] == ']') {
        pos++;
        rt->arena = saved;
        *pos_io = pos;
        return 0;
    }
    for (;;) {
        size_t next_pos = 0u;
        int handled = 0;
        if (pos >= len) {
            bj_report_parse_error(label, src, pos, "unexpected end of input");
            rt->arena = saved;
            *stop_out = 1;
            return 5;
        }
        elem_arena->reset();
        if (ff != (BjFastFilter *)0 && ff->ok) {
            if (bj_fast_elem(rt, w, ff, elem_arena, src, len, pos,
                             &next_pos, raw0, join, unbuffered, last_truthy,
                             had_output) == 1)
                handled = 1;
        }
        if (!handled) {
            size_t rel_err = 0u;
            const char *e = nullptr;
            BjValue *elem;
            elem_arena->reset();
            elem = bj_parse_next_at(elem_arena, src, len, pos, &next_pos,
                                    &e, &rel_err);
            if (elem == nullptr) {
                bj_report_parse_error(label, src, rel_err, e);
                rt->arena = saved;
                *stop_out = 1;
                return 5;
            }
            {
                int done_one = 0;
                if (bj_query_single(rest)) {
                    BjValue *val = nullptr;
                    int one_rc;
                    rt->err = nullptr;
                    one_rc = bj_eval_one(rt, rest, elem, &val);
                    if (rt->err != nullptr) {
                        fprintf(stderr, "jq: error (at %s:1): %s\n", label,
                                rt->err);
                        rt->arena = saved;
                        *stop_out = 1;
                        return 5;
                    }
                    if (one_rc == 2)
                        done_one = 1;
                    else if (one_rc == 1) {
                        if (raw0 && val->type == BJ_STR &&
                            memchr(val->str, 0, val->len) != (void *)0) {
                            fprintf(stderr,
                                    "jq: error (at %s:0): Cannot dump a string containing NUL with --raw-output0 option\n",
                                    label);
                            rt->arena = saved;
                            *stop_out = 1;
                            return 5;
                        }
                        bj_emit_value(rt, w, val, raw_strings, last_truthy,
                                      had_output);
                        if (raw0)
                            bj_w_putc(w, 0);
                        else if (!join)
                            bj_w_putc(w, '\n');
                        if (unbuffered) {
                            bj_w_flush(w);
                            fflush(w->fp);
                        }
                        done_one = 1;
                    }
                }
                if (!done_one) {
                    if (bj_apply(rt, w, rest, elem, raw_strings, raw0, join,
                                 unbuffered, last_truthy, had_output,
                                 label) != 0) {
                        rt->arena = saved;
                        *stop_out = 1;
                        return 5;
                    }
                }
            }
        }
        pos = next_pos;
        if (pos >= len) {
            bj_report_parse_error(label, src, len, "unterminated array");
            rt->arena = saved;
            *stop_out = 1;
            return 5;
        }
        if (src[pos] == ',') {
            pos++;
            continue;
        }
        if (src[pos] == ']') {
            pos++;
            break;
        }
        bj_report_parse_error(label, src, pos, "expected ',' or ']' in array");
        rt->arena = saved;
        *stop_out = 1;
        return 5;
    }
    rt->arena = saved;
    *pos_io = pos;
    return 0;
}

int main(int argc, char **argv) {
    static char stdout_buf[1048576];
    setvbuf(stdout, stdout_buf, _IOFBF, sizeof(stdout_buf));
    BjArena arena = BjArena();
    BjVars vars = BjVars();
    BjBuf filter_buf = BjBuf();
    BjBuf input_buf = BjBuf();
    BjStrVec files = BjStrVec();
    BjStrVec pos_args = BjStrVec();
    BjValue *args_named = bj_new(&arena, BJ_OBJ);

    int compact = 0;
    int raw_output = 0;
    int raw0 = 0;
    int join = 0;
    int sort_keys = 0;
    int slurp = 0;
    int raw_input = 0;
    int null_input = 0;
    int exit_status = 0;
    int unbuffered = 0;
    int args_mode = 0;
    int show_help = 0;
    int show_version = 0;
    int option_error = 0;
    int indent = 2;
    int use_tab = 0;
    const char *filter_text = ".";
    const char *filter_file = nullptr;
    int filter_set = 0;
    int end_opts = 0;
    int i;

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = 1;
            continue;
        }
        if (!end_opts && arg[0] == '-' && arg[1] != 0) {
            if (arg[1] != '-' && arg[2] != 0) {
                int ci;
                int ok = 1;
                for (ci = 1; arg[ci] != 0; ci++) {
                    char cc = arg[ci];
                    if (cc == 'c') compact = 1;
                    else if (cc == 'r') raw_output = 1;
                    else if (cc == 'j') join = 1;
                    else if (cc == 'S') sort_keys = 1;
                    else if (cc == 's') slurp = 1;
                    else if (cc == 'R') raw_input = 1;
                    else if (cc == 'n') null_input = 1;
                    else if (cc == 'e') exit_status = 1;
                    else if (cc == 'M') continue;
                    else {
                        ok = 0;
                        break;
                    }
                }
                if (ok)
                    continue;
                fprintf(stderr,
                        "%s: unknown flag '%s'\nUse %s --help for help with command-line options,\n",
                        argv[0], arg, argv[0]);
                option_error = 1;
                break;
            }
            if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
                show_help = 1;
            } else if (strcmp(arg, "-V") == 0 ||
                       strcmp(arg, "--version") == 0) {
                show_version = 1;
            } else if (strcmp(arg, "-c") == 0 ||
                       strcmp(arg, "--compact-output") == 0) {
                compact = 1;
            } else if (strcmp(arg, "-r") == 0 ||
                       strcmp(arg, "--raw-output") == 0) {
                raw_output = 1;
            } else if (strcmp(arg, "--raw-output0") == 0) {
                raw0 = 1;
            } else if (strcmp(arg, "-j") == 0 ||
                       strcmp(arg, "--join-output") == 0) {
                join = 1;
            } else if (strcmp(arg, "-S") == 0 ||
                       strcmp(arg, "--sort-keys") == 0) {
                sort_keys = 1;
            } else if (strcmp(arg, "-s") == 0 ||
                       strcmp(arg, "--slurp") == 0) {
                slurp = 1;
            } else if (strcmp(arg, "-R") == 0 ||
                       strcmp(arg, "--raw-input") == 0) {
                raw_input = 1;
            } else if (strcmp(arg, "-n") == 0 ||
                       strcmp(arg, "--null-input") == 0) {
                null_input = 1;
            } else if (strcmp(arg, "-e") == 0 ||
                       strcmp(arg, "--exit-status") == 0) {
                exit_status = 1;
            } else if (strcmp(arg, "-M") == 0 ||
                       strcmp(arg, "--monochrome-output") == 0) {
                continue;
            } else if (strcmp(arg, "--unbuffered") == 0) {
                unbuffered = 1;
            } else if (strcmp(arg, "--tab") == 0) {
                use_tab = 1;
            } else if (strcmp(arg, "--indent") == 0 ||
                       strncmp(arg, "--indent=", 9) == 0) {
                const char *num = strcmp(arg, "--indent") == 0
                                      ? (i + 1 < argc ? argv[++i] : nullptr)
                                      : arg + 9;
                if (num == nullptr || strlen(num) != 1 ||
                    num[0] < '0' || num[0] > '7') {
                    fprintf(stderr, "bjq: --indent must be between 0 and 7\n");
                    option_error = 1;
                    break;
                }
                indent = num[0] - '0';
                use_tab = 0;
            } else if (strcmp(arg, "-f") == 0 ||
                       strcmp(arg, "--from-file") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "bjq: -f requires a filename\n");
                    option_error = 1;
                    break;
                }
                filter_file = argv[++i];
            } else if (strcmp(arg, "--arg") == 0 ||
                       strcmp(arg, "--argjson") == 0 ||
                       strcmp(arg, "--slurpfile") == 0 ||
                       strcmp(arg, "--rawfile") == 0) {
                if (i + 2 >= argc) {
                    fprintf(stderr, "bjq: %s requires two arguments\n", arg);
                    option_error = 1;
                    break;
                }
                const char *name = argv[++i];
                const char *val = argv[++i];
                size_t nlen = strlen(name);
                BjValue *bound = nullptr;
                if (strcmp(arg, "--arg") == 0) {
                    char *copy = (char *)arena.copy(val, strlen(val));
                    bound = bj_make_str(&arena, copy, strlen(val));
                } else if (strcmp(arg, "--argjson") == 0) {
                    const char *jerr = nullptr;
                    size_t jpos = 0;
                    bound = bj_parse_json(&arena, val, strlen(val), &jerr,
                                          &jpos);
                    if (bound == nullptr) {
                        fprintf(stderr,
                                "jq: invalid JSON text passed to --argjson\n");
                        option_error = 1;
                        break;
                    }
                } else if (strcmp(arg, "--rawfile") == 0) {
                    char rerr[256];
                    if (bj_read_path(&input_buf, val, rerr,
                                     sizeof(rerr)) != 0) {
                        fprintf(stderr, "jq: error: %s\n", rerr);
                        option_error = 1;
                        break;
                    }
                    char *copy = (char *)arena.copy(input_buf.data,
                                                    input_buf.len);
                    bound = bj_make_str(&arena, copy, input_buf.len);
                } else {
                    char rerr[256];
                    if (bj_read_path(&input_buf, val, rerr,
                                     sizeof(rerr)) != 0) {
                        fprintf(stderr, "jq: error: %s\n", rerr);
                        option_error = 1;
                        break;
                    }
                    char *copy = (char *)arena.copy(input_buf.data,
                                                    input_buf.len);
                    BjValue *arr = bj_make_arr(&arena);
                    size_t pos = 0;
                    for (;;) {
                        BjNext nx;
                        bj_next_value(&arena, copy, input_buf.len, pos, &nx);
                        if (nx.status == 0)
                            break;
                        if (nx.status < 0) {
                            fprintf(stderr,
                                    "jq: error: invalid JSON in --slurpfile %s\n",
                                    val);
                            option_error = 1;
                            break;
                        }
                        pos = nx.next_pos;
                        bj_arr_push(&arena, arr, nx.value);
                    }
                    if (option_error)
                        break;
                    bound = arr;
                }
                vars.set(&arena, name, nlen, bound);
                bj_obj_add(&arena, args_named, (char *)name, nlen, bound);
            } else if (strcmp(arg, "--args") == 0) {
                args_mode = 1;
            } else if (strcmp(arg, "--jsonargs") == 0) {
                args_mode = 2;
            } else {
                fprintf(stderr,
                        "%s: unknown flag '%s'\nUse %s --help for help with command-line options,\n",
                        argv[0], arg, argv[0]);
                option_error = 1;
                break;
            }
            continue;
        }
        if (!filter_set && filter_file == nullptr) {
            filter_text = arg;
            filter_set = 1;
        } else if (args_mode != 0) {
            pos_args.push(arg);
        } else {
            files.push(arg);
        }
    }

    BjValue *pos_arr = bj_make_arr(&arena);
    if (!option_error && args_mode != 0) {
        for (i = 0; i < (int)pos_args.count; i++) {
            if (args_mode == 1) {
                const char *a = pos_args.items[i];
                char *copy = (char *)arena.copy(a, strlen(a));
                bj_arr_push(&arena, pos_arr,
                            bj_make_str(&arena, copy, strlen(a)));
            } else {
                const char *jerr = nullptr;
                size_t jpos = 0;
                BjValue *jv = bj_parse_json(&arena, pos_args.items[i],
                                            strlen(pos_args.items[i]), &jerr,
                                            &jpos);
                if (jv == nullptr) {
                    fprintf(stderr, "jq: invalid JSON text passed to --jsonargs\n");
                    option_error = 1;
                    break;
                }
                bj_arr_push(&arena, pos_arr, jv);
            }
        }
    }
    BjValue *args_obj = bj_new(&arena, BJ_OBJ);
    bj_obj_add(&arena, args_obj, (char *)"positional", 10u, pos_arr);
    bj_obj_add(&arena, args_obj, (char *)"named", 5u, args_named);
    vars.set(&arena, "ARGS", 4u, args_obj);

    const char *ftext = filter_text;
    size_t ftext_len = strlen(filter_text);
    if (!option_error && !show_help && !show_version &&
        filter_file != nullptr) {
        char ferr[256];
        if (bj_read_path(&filter_buf, filter_file, ferr, sizeof(ferr)) != 0) {
            fprintf(stderr, "jq: error: %s\n", ferr);
            option_error = 1;
        } else {
            ftext = (const char *)arena.copy(filter_buf.data, filter_buf.len);
            ftext_len = filter_buf.len;
        }
    }

    BjQuery *query = nullptr;
    if (!option_error && !show_help && !show_version) {
        const char *qerr = nullptr;
        size_t qerr_pos = 0;
        query = bj_parse_query(&arena, ftext, ftext_len, &qerr, &qerr_pos);
        if (query == nullptr) {
            fprintf(stderr, "jq: error: %s (at offset %zu) in filter\n",
                    qerr, qerr_pos);
            option_error = 2;
        }
    }

    BjQuery *stream_rest = nullptr;
    if (!option_error && !show_help && !show_version && !raw_input && !slurp)
        stream_rest = bj_stream_rest(&arena, query);

    BjWriter writer;
    memset(&writer, 0, sizeof(writer));
    writer.fp = stdout;
    writer.arena = &arena;
    writer.compact = compact;
    writer.sort_keys = sort_keys;
    if (use_tab) {
        writer.unit[0] = '\t';
        writer.unit_len = 1u;
    } else {
        int k;
        for (k = 0; k < indent; k++)
            writer.unit[k] = ' ';
        writer.unit_len = (size_t)indent;
    }

    BjRun rt;
    memset(&rt, 0, sizeof(rt));
    rt.arena = &arena;
    rt.lit_arena = &arena;
    rt.vars = &vars;
    BjFastFilter ff;
    memset(&ff, 0, sizeof(ff));
    if (stream_rest != nullptr)
        bj_fast_filter_prepare(&rt, stream_rest, &ff);

    int last_truthy = 0;
    int had_output = 0;
    int rc = 0;
    int raw_strings = raw_output || raw0 || join;

    if (show_help) {
        fputs(BJQ_HELP, stdout);
    } else if (show_version) {
        fputs(BJQ_VERSION, stdout);
    } else if (option_error != 0) {
        rc = option_error == 1 ? 2 : 3;
    } else if (null_input) {
        if (bj_apply(&rt, &writer, query, bj_make_null(&arena), raw_strings,
                     raw0, join, unbuffered, &last_truthy, &had_output,
                     "<stdin>") != 0)
            rc = 5;
    } else {
        size_t nsrc = files.count == 0u ? 1u : files.count;
        if (slurp && !raw_input) {
            BjValue *arr = bj_make_arr(&arena);
            int input_error = 0;
            for (size_t si = 0; si < nsrc && !input_error; si++) {
                const char *path = files.count == 0u ? "-" : files.items[si];
                char rerr[256];
                if (bj_read_path(&input_buf, path, rerr, sizeof(rerr)) != 0) {
                    fprintf(stderr, "jq: error: %s\n", rerr);
                    rc = 2;
                    input_error = 1;
                    break;
                }
                const char *src = input_buf.data;
                size_t pos = 0;
                for (;;) {
                    BjNext nx;
                    bj_next_value(&arena, src, input_buf.len, pos, &nx);
                    if (nx.status == 0)
                        break;
                    if (nx.status < 0) {
                        bj_report_parse_error(path, src, nx.err_pos, nx.err);
                        rc = 5;
                        input_error = 1;
                        break;
                    }
                    pos = nx.next_pos;
                    bj_arr_push(&arena, arr, nx.value);
                }
            }
            if (!input_error) {
                if (bj_apply(&rt, &writer, query, arr, raw_strings, raw0,
                             join, unbuffered, &last_truthy, &had_output,
                             "<stdin>") != 0)
                    rc = 5;
            }
        } else if (raw_input && slurp) {
            string all = string("");
            for (size_t si = 0; si < nsrc; si++) {
                const char *path = files.count == 0u ? "-" : files.items[si];
                char rerr[256];
                if (bj_read_path(&input_buf, path, rerr, sizeof(rerr)) != 0) {
                    fprintf(stderr, "jq: error: %s\n", rerr);
                    rc = 2;
                    break;
                }
                for (size_t k = 0; k < input_buf.len; k++)
                    all.push_back(input_buf.data[k]);
            }
            if (rc == 0) {
                const char *dup = (const char *)arena.copy(all.c_str(), all.len());
                BjValue *sv = bj_make_str(&arena, dup, all.len());
                if (bj_apply(&rt, &writer, query, sv, raw_strings, raw0, join,
                             unbuffered, &last_truthy, &had_output,
                             "<stdin>") != 0)
                    rc = 5;
            }
        } else {
            int stop = 0;
            for (size_t si = 0; si < nsrc && !stop; si++) {
                const char *path = files.count == 0u ? "-" : files.items[si];
                char rerr[256];
                if (bj_read_path(&input_buf, path, rerr, sizeof(rerr)) != 0) {
                    fprintf(stderr, "jq: error: %s\n", rerr);
                    rc = 2;
                    break;
                }
                const char *src = input_buf.data;
                if (raw_input) {
                    size_t pos = 0;
                    while (pos < input_buf.len && !stop) {
                        size_t start = pos;
                        while (pos < input_buf.len && src[pos] != '\n')
                            pos++;
                        size_t end = pos;
                        if (pos < input_buf.len && src[pos] == '\n')
                            pos++;
                        BjValue *sv = bj_make_str(&arena, src + start,
                                                  end - start);
                        if (bj_apply(&rt, &writer, query, sv, raw_strings,
                                     raw0, join, unbuffered, &last_truthy,
                                     &had_output, path) != 0) {
                            rc = 5;
                            stop = 1;
                        }
                    }
                } else {
                    size_t pos = 0;
                    BjArena elem_arena = BjArena();
                    for (;;) {
                        while (pos < input_buf.len &&
                               (src[pos] == ' ' || src[pos] == '\t' ||
                                src[pos] == '\n' || src[pos] == '\r'))
                            pos++;
                        if (pos >= input_buf.len)
                            break;
                        if (stream_rest != nullptr && src[pos] == '[') {
                            int stop_inner = 0;
                            int src_rc = bj_stream_array(
                                &rt, &writer, stream_rest, &ff, &elem_arena,
                                src, input_buf.len, &pos, path, raw_strings,
                                raw0, join, unbuffered, &last_truthy,
                                &had_output, &stop_inner);
                            if (src_rc != 0) {
                                rc = src_rc;
                                stop = 1;
                            }
                            if (stop_inner || stop)
                                break;
                            continue;
                        }
                        BjNext nx;
                        bj_next_value(&arena, src, input_buf.len, pos, &nx);
                        if (nx.status == 0)
                            break;
                        if (nx.status < 0) {
                            bj_report_parse_error(path, src, nx.err_pos, nx.err);
                            rc = 5;
                            stop = 1;
                            break;
                        }
                        pos = nx.next_pos;
                        if (bj_apply(&rt, &writer, query, nx.value, raw_strings,
                                     raw0, join, unbuffered, &last_truthy,
                                     &had_output, path) != 0) {
                            rc = 5;
                            stop = 1;
                            break;
                        }
                    }
                }
            }
        }
    }

    if (rc == 0 && exit_status) {
        if (!had_output)
            rc = 4;
        else if (!last_truthy)
            rc = 1;
    }
    bj_w_flush(&writer);
    errno = 0;
    int flush_rc = fflush(stdout);
    int write_err = errno;
    if (flush_rc != 0 || ferror(stdout)) {
        fprintf(stderr, "jq: error: writing output failed: %s\n",
                strerror(write_err != 0 ? write_err : EIO));
        rc = 2;
    }
    return rc;
}
