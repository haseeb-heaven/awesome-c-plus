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

    int read_stream(FILE *fp) {
        struct stat st;
        if (this->len == 0u && fstat(fileno(fp), &st) == 0 &&
            S_ISREG(st.st_mode) && st.st_size > 0) {
            size_t want = (size_t)st.st_size;
            this->reserve_total(want);
            while (this->len < want) {
                size_t got = fread(this->data + this->len, 1u,
                                   want - this->len, fp);
                if (got == 0u)
                    break;
                this->len += got;
            }
            this->data[this->len] = 0;
            if (!feof(fp)) {
                char *chunk = (char *)malloc(262144u);
                size_t got;
                if (chunk == (char *)0)
                    return -1;
                while ((got = fread(chunk, 1u, 262144u, fp)) > 0u)
                    this->append(chunk, got);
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
                this->append(chunk, got);
            free(chunk);
        }
        return ferror(fp) != 0 ? -1 : 0;
    }

    int read_path(const char *path, char *err, size_t errcap) {
        this->reset();
        FILE *fp = strcmp(path, "-") == 0 ? stdin : fopen(path, "r");
        if (fp == (FILE *)0) {
            snprintf(err, errcap, "Could not open file %s: %s", path,
                     strerror(errno));
            return -1;
        }
        int rc = this->read_stream(fp);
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
};

class BjNext {
    struct BjValue *value;
    int status;
    size_t next_pos;
    const char *err;
    size_t err_pos;

    BjNext() {
        this->value = nullptr;
        this->status = 0;
        this->next_pos = 0;
        this->err = nullptr;
        this->err_pos = 0;
    }

    void scan(struct BjArena *arena, const char *src, size_t len, size_t pos) {
        while (pos < len) {
            char c = src[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
                pos++;
            else
                break;
        }
        this->value = nullptr;
        this->status = 0;
        this->next_pos = pos;
        this->err = nullptr;
        this->err_pos = 0;
        if (pos >= len)
            return;
        size_t consumed = 0;
        size_t rel_err = 0;
        const char *e = nullptr;
        struct BjValue *v = arena->parse_next(src + pos, len - pos,
                                              &consumed, &e, &rel_err);
        if (v == nullptr) {
            this->status = -1;
            this->err = e;
            this->err_pos = pos + rel_err;
            this->next_pos = pos;
            return;
        }
        this->value = v;
        this->status = 1;
        this->next_pos = pos + consumed;
    }
};

int main(int argc, char **argv) {
    static char stdout_buf[1048576];
    setvbuf(stdout, stdout_buf, _IOFBF, sizeof(stdout_buf));
    BjArena arena = BjArena();
    BjVars vars = BjVars();
    BjBuf filter_buf = BjBuf();
    BjBuf input_buf = BjBuf();
    vector<const char *, arena> files;
    vector<const char *, arena> pos_args;
    struct BjValue *args_named = arena.new_value(BJ_OBJ);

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
                struct BjValue *bound = nullptr;
                if (strcmp(arg, "--arg") == 0) {
                    char *copy = (char *)arena.copy(val, strlen(val));
                    bound = arena.make_str(copy, strlen(val));
                } else if (strcmp(arg, "--argjson") == 0) {
                    const char *jerr = nullptr;
                    size_t jpos = 0;
                    bound = arena.parse_json(val, strlen(val), &jerr, &jpos);
                    if (bound == nullptr) {
                        fprintf(stderr,
                                "jq: invalid JSON text passed to --argjson\n");
                        option_error = 1;
                        break;
                    }
                } else if (strcmp(arg, "--rawfile") == 0) {
                    char rerr[256];
                    if (input_buf.read_path(val, rerr, sizeof(rerr)) != 0) {
                        fprintf(stderr, "jq: error: %s\n", rerr);
                        option_error = 1;
                        break;
                    }
                    char *copy = (char *)arena.copy(input_buf.data,
                                                    input_buf.len);
                    bound = arena.make_str(copy, input_buf.len);
                } else {
                    char rerr[256];
                    if (input_buf.read_path(val, rerr, sizeof(rerr)) != 0) {
                        fprintf(stderr, "jq: error: %s\n", rerr);
                        option_error = 1;
                        break;
                    }
                    char *copy = (char *)arena.copy(input_buf.data,
                                                    input_buf.len);
                    struct BjValue *arr = arena.make_arr();
                    size_t pos = 0;
                    for (;;) {
                        BjNext nx = BjNext();
                        nx.scan(&arena, copy, input_buf.len, pos);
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
                        arr->push_item(nx.value);
                    }
                    if (option_error)
                        break;
                    bound = arr;
                }
                vars.set(&arena, name, nlen, bound);
                args_named->add_member(name, nlen, bound);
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

    struct BjValue *pos_arr = arena.make_arr();
    if (!option_error && args_mode != 0) {
        for (i = 0; i < (int)pos_args.length(); i++) {
            if (args_mode == 1) {
                const char *a = pos_args.at((size_t)i);
                char *copy = (char *)arena.copy(a, strlen(a));
                pos_arr->push_item(arena.make_str(copy, strlen(a)));
            } else {
                const char *jerr = nullptr;
                size_t jpos = 0;
                const char *argj = pos_args.at((size_t)i);
                struct BjValue *jv = arena.parse_json(argj, strlen(argj),
                                                      &jerr, &jpos);
                if (jv == nullptr) {
                    fprintf(stderr, "jq: invalid JSON text passed to --jsonargs\n");
                    option_error = 1;
                    break;
                }
                pos_arr->push_item(jv);
            }
        }
    }
    struct BjValue *args_obj = arena.new_value(BJ_OBJ);
    args_obj->add_member("positional", 10u, pos_arr);
    args_obj->add_member("named", 5u, args_named);
    vars.set(&arena, "ARGS", 4u, args_obj);

    const char *ftext = filter_text;
    size_t ftext_len = strlen(filter_text);
    if (!option_error && !show_help && !show_version &&
        filter_file != nullptr) {
        char ferr[256];
        if (filter_buf.read_path(filter_file, ferr, sizeof(ferr)) != 0) {
            fprintf(stderr, "jq: error: %s\n", ferr);
            option_error = 1;
        } else {
            ftext = (const char *)arena.copy(filter_buf.data, filter_buf.len);
            ftext_len = filter_buf.len;
        }
    }

    struct BjQuery *query = nullptr;
    if (!option_error && !show_help && !show_version) {
        const char *qerr = nullptr;
        size_t qerr_pos = 0;
        BjQParser qp = BjQParser();
        query = qp.parse_document(&arena, ftext, ftext_len, &qerr, &qerr_pos);
        if (query == nullptr) {
            fprintf(stderr, "jq: error: %s (at offset %zu) in filter\n",
                    qerr, qerr_pos);
            option_error = 2;
        }
    }

    struct BjQuery *stream_rest = nullptr;
    if (!option_error && !show_help && !show_version && !raw_input && !slurp &&
        query != nullptr)
        stream_rest = query->stream_rest(&arena);

    BjWriter writer = BjWriter();
    writer.init(stdout, &arena, compact, sort_keys, use_tab, indent);

    BjRun rt = BjRun();
    rt.arena = &arena;
    rt.lit_arena = &arena;
    rt.vars = &vars;
    BjFastFilter ff = BjFastFilter();
    if (stream_rest != nullptr)
        ff.prepare(&rt, stream_rest);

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
        if (rt.apply(&writer, query, arena.make_null(), raw_strings,
                     raw0, join, unbuffered, &last_truthy, &had_output,
                     "<stdin>") != 0)
            rc = 5;
    } else {
        size_t nsrc = files.length() == 0u ? 1u : files.length();
        if (slurp && !raw_input) {
            struct BjValue *arr = arena.make_arr();
            int input_error = 0;
            for (size_t si = 0; si < nsrc && !input_error; si++) {
                const char *path = files.length() == 0u ? "-" : files.at(si);
                char rerr[256];
                if (input_buf.read_path(path, rerr, sizeof(rerr)) != 0) {
                    fprintf(stderr, "jq: error: %s\n", rerr);
                    rc = 2;
                    input_error = 1;
                    break;
                }
                const char *src = input_buf.data;
                size_t pos = 0;
                for (;;) {
                    BjNext nx = BjNext();
                    nx.scan(&arena, src, input_buf.len, pos);
                    if (nx.status == 0)
                        break;
                    if (nx.status < 0) {
                        bj_report_parse_error(path, src, nx.err_pos, nx.err);
                        rc = 5;
                        input_error = 1;
                        break;
                    }
                    pos = nx.next_pos;
                    arr->push_item(nx.value);
                }
            }
            if (!input_error) {
                if (rt.apply(&writer, query, arr, raw_strings, raw0,
                             join, unbuffered, &last_truthy, &had_output,
                             "<stdin>") != 0)
                    rc = 5;
            }
        } else if (raw_input && slurp) {
            string all = string("");
            for (size_t si = 0; si < nsrc; si++) {
                const char *path = files.length() == 0u ? "-" : files.at(si);
                char rerr[256];
                if (input_buf.read_path(path, rerr, sizeof(rerr)) != 0) {
                    fprintf(stderr, "jq: error: %s\n", rerr);
                    rc = 2;
                    break;
                }
                for (size_t k = 0; k < input_buf.len; k++)
                    all.push_back(input_buf.data[k]);
            }
            if (rc == 0) {
                const char *dup = (const char *)arena.copy(all.c_str(), all.len());
                struct BjValue *sv = arena.make_str(dup, all.len());
                if (rt.apply(&writer, query, sv, raw_strings, raw0, join,
                             unbuffered, &last_truthy, &had_output,
                             "<stdin>") != 0)
                    rc = 5;
            }
        } else {
            int stop = 0;
            for (size_t si = 0; si < nsrc && !stop; si++) {
                const char *path = files.length() == 0u ? "-" : files.at(si);
                char rerr[256];
                if (input_buf.read_path(path, rerr, sizeof(rerr)) != 0) {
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
                        struct BjValue *sv = arena.make_str(src + start,
                                                            end - start);
                        if (rt.apply(&writer, query, sv, raw_strings,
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
                            int src_rc = ff.stream_array(
                                &rt, &writer, stream_rest, &elem_arena,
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
                        BjNext nx = BjNext();
                        nx.scan(&arena, src, input_buf.len, pos);
                        if (nx.status == 0)
                            break;
                        if (nx.status < 0) {
                            bj_report_parse_error(path, src, nx.err_pos, nx.err);
                            rc = 5;
                            stop = 1;
                            break;
                        }
                        pos = nx.next_pos;
                        if (rt.apply(&writer, query, nx.value, raw_strings,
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
    writer.flush();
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
