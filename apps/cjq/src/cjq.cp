/* bjq: streaming JSON query tool in C+.
 * See cjq/README.md for the query subset, options and C+ features. */
#include "cjq_run.hp"

#include <errno.h>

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

    void append(const char *p, size_t n) {
        if (this->len + n + 1u > this->cap) {
            size_t ncap = this->cap == 0u ? 8192u : this->cap * 2u;
            while (ncap < this->len + n + 1u)
                ncap *= 2u;
            char *next = (char *)realloc(this->data, ncap);
            if (next == (char *)0) abort();
            this->data = next;
            this->cap = ncap;
        }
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
    char *chunk = (char *)malloc(262144u);
    size_t got;
    if (chunk == (char *)0)
        return -1;
    while ((got = fread(chunk, 1u, 262144u, fp)) > 0u)
        buf->append(chunk, got);
    free(chunk);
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
            fputc(0, w->fp);
        else if (!join)
            fputc('\n', w->fp);
        if (unbuffered)
            fflush(w->fp);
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
    rt.vars = &vars;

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
                    for (;;) {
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
