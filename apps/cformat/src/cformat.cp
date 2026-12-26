/* cformat - a deterministic, layout-preserving source formatter for C+.
 *
 * Usage: cformat [options] [file ...]
 * See README.md for the formatting rules and the compatibility matrix. */
#include "cf_fmt.hp"
#include "cf_diff.hp"
#include "cf_selftest.hp"

#include <errno.h>

#define CFORMAT_VERSION "1.0.0"

static const char *CF_HELP =
"cformat " CFORMAT_VERSION " - a deterministic, layout-preserving source formatter for C+\n"
"\n"
"Usage:\n"
"  cformat [options] [file ...]        format files to stdout (or in place with -i)\n"
"\n"
"With no FILE, or when FILE is -, reads standard input and writes the\n"
"formatted source to standard output.\n"
"\n"
"Options:\n"
"  -i, --in-place             rewrite each file in place\n"
"      --check                check only: exit 1 when a file would change\n"
"      --diff                 print a unified diff instead of the formatted text\n"
"                             (exit 1 when a file would change)\n"
"      --style STYLE          brace style: knr (default) or allman\n"
"      --indent N             spaces per indent level (default 4, range 1..16)\n"
"      --width N              column limit for line wrapping (default 80, 20..500)\n"
"      --align MODE           align consecutive items: all (default), comments,\n"
"                             assignments, none\n"
"      --max-blank-lines N    maximum consecutive blank lines kept (default 1)\n"
"      --line-ending MODE     auto (default), lf, crlf\n"
"      --dump-tokens          print the token stream instead of formatting\n"
"  -q, --quiet                suppress per-file messages\n"
"  -h, --help                 show this help and exit\n"
"  -V, --version              show version information and exit\n"
"      --selftest             run the built-in formatter self-tests and exit\n"
"\n"
"Formatting rules:\n"
"  * indentation is normalised to --indent spaces per level\n"
"  * braces follow --style; single-statement bodies are indented on their own line\n"
"  * operators and punctuation get canonical spacing\n"
"  * lines longer than --width wrap at commas and operators\n"
"  * consecutive assignments and trailing // comments are aligned\n"
"  * runs of blank lines collapse to --max-blank-lines\n"
"  * text between \"// fmt off\" and \"// fmt on\" is copied verbatim\n"
"  * preprocessor lines and macro bodies are preserved verbatim\n"
"  * the formatter is idempotent: formatting formatted source changes nothing\n"
"\n"
"Exit status:\n"
"  0  success (or no changes under --check / --diff)\n"
"  1  changes needed under --check or --diff\n"
"  2  usage, I/O or lex error\n";

static void cf_print_version(void) {
    printf("cformat %s (C+ source formatter, built with C+ 0.3.3-alpha)\n",
           CFORMAT_VERSION);
}

typedef struct CfCli {
    CfOpts opts;
    int in_place;
    int check;
    int diff;
    int quiet;
    int dump_tokens;
    int line_ending; /* 0 auto, 1 lf, 2 crlf */
    const char **files;
    size_t nfiles;
    size_t fcap;
} CfCli;

static int cf_cli_add_file(CfCli *c, const char *path) {
    if (c->nfiles == c->fcap) {
        size_t ncap = c->fcap == 0u ? 8u : c->fcap * 2u;
        const char **next = (const char **)realloc(c->files, ncap * sizeof(char *));
        if (next == (const char **)0)
            return -1;
        c->files = next;
        c->fcap = ncap;
    }
    c->files[c->nfiles++] = path;
    return 0;
}

static int cf_parse_int(const char *s, int lo, int hi, int *out) {
    if (s == (const char *)0 || *s == 0)
        return -1;
    char * CPLUS_NULLABLE end = (char * CPLUS_NULLABLE)0;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != 0)
        return -1;
    if (v < lo || v > hi)
        return -1;
    *out = (int)v;
    return 0;
}

static const char *cf_kind_name(int kind) {
    switch (kind) {
    case CF_TOK_IDENT: return "IDENT";
    case CF_TOK_NUMBER: return "NUMBER";
    case CF_TOK_STRING: return "STRING";
    case CF_TOK_CHAR: return "CHAR";
    case CF_TOK_PUNCT: return "PUNCT";
    case CF_TOK_LINE_COMMENT: return "LINE_COMMENT";
    case CF_TOK_BLOCK_COMMENT: return "BLOCK_COMMENT";
    case CF_TOK_PP: return "PP";
    default: return "EOF";
    }
}

static void cf_print_escaped(const char *s, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\n')
            fputs("\\n", stdout);
        else if (c == '\t')
            fputs("\\t", stdout);
        else if (c == '\r')
            fputs("\\r", stdout);
        else
            putchar((unsigned char)c);
    }
}

static int cf_dump_tokens_buf(const char *src, size_t len, const char *label) {
    CfTokVec tv;
    CfLexError le;
    cf_tokvec_init(&tv);
    int rc = cf_lex(src, len, &tv, &le);
    if (rc < 0) {
        fprintf(stderr, "cformat: out of memory\n");
        cf_tokvec_free(&tv);
        return 2;
    }
    if (rc > 0) {
        fprintf(stderr, "cformat: %s:%d:%d: %s\n", label, le.line, le.col,
                le.msg);
        cf_tokvec_free(&tv);
        return 2;
    }
    size_t i;
    for (i = 0; i < tv.count; i++) {
        CfTok *t = &tv.items[i];
        if (t->kind == CF_TOK_EOF)
            break;
        printf("%d:%d %s ", t->line, t->col, cf_kind_name(t->kind));
        cf_print_escaped(src + t->off, t->len);
        putchar('\n');
    }
    cf_tokvec_free(&tv);
    return 0;
}

static int cf_usage_error(const char *msg) {
    fprintf(stderr, "cformat: %s\n", msg);
    fprintf(stderr, "Try 'cformat --help' for more information.\n");
    return 2;
}

int main(int argc, char **argv) {
    CfCli cli;
    memset(&cli, 0, sizeof(cli));
    cf_opts_default(&cli.opts);
    cli.line_ending = 0;

    if (argc <= 1) {
        /* no arguments: stdin -> stdout */
    }
    int i;
    int end_of_opts = 0;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (end_of_opts || a[0] != '-' || a[1] == 0) {
            cf_cli_add_file(&cli, a);
            continue;
        }
        if (strcmp(a, "--") == 0) {
            end_of_opts = 1;
            continue;
        }
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            fputs(CF_HELP, stdout);
            return 0;
        }
        if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            cf_print_version();
            return 0;
        }
        if (strcmp(a, "--selftest") == 0)
            return cf_selftest();
        if (strcmp(a, "-i") == 0 || strcmp(a, "--in-place") == 0) {
            cli.in_place = 1;
            continue;
        }
        if (strcmp(a, "--check") == 0) {
            cli.check = 1;
            continue;
        }
        if (strcmp(a, "--diff") == 0) {
            cli.diff = 1;
            continue;
        }
        if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) {
            cli.quiet = 1;
            continue;
        }
        if (strcmp(a, "--dump-tokens") == 0) {
            cli.dump_tokens = 1;
            continue;
        }
        if (strcmp(a, "--style") == 0) {
            if (i + 1 >= argc)
                return cf_usage_error("--style needs an argument (knr or allman)");
            const char *v = argv[++i];
            if (strcmp(v, "knr") == 0)
                cli.opts.style = CF_STYLE_KNR;
            else if (strcmp(v, "allman") == 0)
                cli.opts.style = CF_STYLE_ALLMAN;
            else
                return cf_usage_error("unknown --style value (use knr or allman)");
            continue;
        }
        if (strcmp(a, "--indent") == 0) {
            if (i + 1 >= argc)
                return cf_usage_error("--indent needs a number between 1 and 16");
            if (cf_parse_int(argv[++i], 1, 16, &cli.opts.indent) != 0)
                return cf_usage_error("--indent must be between 1 and 16");
            continue;
        }
        if (strcmp(a, "--width") == 0) {
            if (i + 1 >= argc)
                return cf_usage_error("--width needs a number between 20 and 500");
            if (cf_parse_int(argv[++i], 20, 500, &cli.opts.width) != 0)
                return cf_usage_error("--width must be between 20 and 500");
            continue;
        }
        if (strcmp(a, "--align") == 0) {
            if (i + 1 >= argc)
                return cf_usage_error("--align needs an argument (all, comments, assignments, none)");
            const char *v = argv[++i];
            if (strcmp(v, "all") == 0)
                cli.opts.align = CF_ALIGN_ALL;
            else if (strcmp(v, "comments") == 0)
                cli.opts.align = CF_ALIGN_COMMENTS;
            else if (strcmp(v, "assignments") == 0)
                cli.opts.align = CF_ALIGN_ASSIGNMENTS;
            else if (strcmp(v, "none") == 0)
                cli.opts.align = CF_ALIGN_NONE;
            else
                return cf_usage_error("unknown --align value (use all, comments, assignments or none)");
            continue;
        }
        if (strcmp(a, "--max-blank-lines") == 0) {
            if (i + 1 >= argc)
                return cf_usage_error("--max-blank-lines needs a number between 0 and 10");
            if (cf_parse_int(argv[++i], 0, 10, &cli.opts.max_blank) != 0)
                return cf_usage_error("--max-blank-lines must be between 0 and 10");
            continue;
        }
        if (strcmp(a, "--line-ending") == 0) {
            if (i + 1 >= argc)
                return cf_usage_error("--line-ending needs an argument (auto, lf, crlf)");
            const char *v = argv[++i];
            if (strcmp(v, "auto") == 0)
                cli.line_ending = 0;
            else if (strcmp(v, "lf") == 0)
                cli.line_ending = 1;
            else if (strcmp(v, "crlf") == 0)
                cli.line_ending = 2;
            else
                return cf_usage_error("unknown --line-ending value (use auto, lf or crlf)");
            continue;
        }
        if (a[0] == '-' && a[1] == '-') {
            char msg[160];
            snprintf(msg, sizeof(msg), "unknown option '%s'", a);
            return cf_usage_error(msg);
        }
        {
            char msg[160];
            snprintf(msg, sizeof(msg), "unknown option '%s'", a);
            return cf_usage_error(msg);
        }
    }

    if (cli.in_place && (cli.check || cli.diff))
        return cf_usage_error("--in-place cannot be combined with --check or --diff");
    if (cli.check && cli.diff)
        return cf_usage_error("--check and --diff cannot be combined");
    if (cli.in_place && cli.nfiles == 0)
        return cf_usage_error("--in-place needs at least one file");

    int has_stdin = 0;
    size_t fi;
    if (cli.nfiles == 0) {
        has_stdin = 1;
    } else {
        for (fi = 0; fi < cli.nfiles; fi++) {
            if (strcmp(cli.files[fi], "-") == 0)
                has_stdin = 1;
        }
    }
    if (cli.in_place && has_stdin)
        return cf_usage_error("--in-place cannot be used with standard input");

    /* --dump-tokens mode */
    if (cli.dump_tokens) {
        if (cli.nfiles == 0) {
            char * CPLUS_NULLABLE src = (char * CPLUS_NULLABLE)0;
            size_t len = 0;
            if (cf_read_stream(stdin, &src, &len) != 0) {
                fprintf(stderr, "cformat: cannot read stdin\n");
                return 2;
            }
            int rc = cf_dump_tokens_buf(src, len, "<stdin>");
            free(src);
            return rc;
        }
        int rc_all = 0;
        for (fi = 0; fi < cli.nfiles; fi++) {
            const char *path = cli.files[fi];
            char * CPLUS_NULLABLE src = (char * CPLUS_NULLABLE)0;
            size_t len = 0;
            char err[256];
            err[0] = 0;
            if (strcmp(path, "-") == 0) {
                if (cf_read_stream(stdin, &src, &len) != 0) {
                    fprintf(stderr, "cformat: cannot read stdin\n");
                    rc_all = 2;
                    continue;
                }
                path = "<stdin>";
            } else if (cf_read_path(path, &src, &len, err, sizeof(err)) != 0) {
                fprintf(stderr, "cformat: %s\n", err);
                rc_all = 2;
                continue;
            }
            int rc = cf_dump_tokens_buf(src, len, path);
            free(src);
            if (rc != 0)
                rc_all = 2;
        }
        return rc_all;
    }

    int any_changed = 0;
    int any_error = 0;
    size_t ninputs = cli.nfiles == 0 ? 1u : cli.nfiles;
    for (fi = 0; fi < ninputs; fi++) {
        const char *path = cli.nfiles == 0 ? "-" : cli.files[fi];
        const char *label = strcmp(path, "-") == 0 ? "<stdin>" : path;
        char * CPLUS_NULLABLE src = (char * CPLUS_NULLABLE)0;
        size_t len = 0;
        char err[256];
        err[0] = 0;
        if (strcmp(path, "-") == 0) {
            if (cf_read_stream(stdin, &src, &len) != 0) {
                fprintf(stderr, "cformat: cannot read stdin\n");
                any_error = 1;
                continue;
            }
        } else if (cf_read_path(path, &src, &len, err, sizeof(err)) != 0) {
            fprintf(stderr, "cformat: %s\n", err);
            any_error = 1;
            continue;
        }
        if (src == (char *)0) {
            fprintf(stderr, "cformat: %s: out of memory\n", label);
            any_error = 1;
            continue;
        }
        int crlf;
        if (cli.line_ending == 2)
            crlf = 1;
        else if (cli.line_ending == 1)
            crlf = 0;
        else
            crlf = cf_detect_crlf(src, len);
        char * CPLUS_NULLABLE out = (char * CPLUS_NULLABLE)0;
        size_t out_len = 0;
        int el = 0, ec = 0;
        int rc = cf_format_text(src, len, &cli.opts, label, crlf, &out,
                                &out_len, err, sizeof(err), &el, &ec);
        if (rc == 1) {
            fprintf(stderr, "cformat: %s:%d:%d: %s\n", label, el, ec, err);
            any_error = 1;
            free(src);
            continue;
        }
        if (rc != 0) {
            fprintf(stderr, "cformat: %s: out of memory\n", label);
            any_error = 1;
            free(src);
            continue;
        }
        if (out == (char *)0) {
            fprintf(stderr, "cformat: %s: out of memory\n", label);
            any_error = 1;
            free(src);
            continue;
        }
        int changed = !cf_bytes_equal(out, out_len, src, len);
        if (changed)
            any_changed = 1;
        if (cli.check) {
            if (changed && !cli.quiet)
                fprintf(stderr, "cformat: would reformat %s\n", label);
        } else if (cli.diff) {
            if (changed) {
                CfBuf oldlabel, newlabel;
                cf_buf_init(&oldlabel);
                cf_buf_init(&newlabel);
                cf_buf_puts(&oldlabel, "a/");
                cf_buf_puts(&oldlabel, label);
                cf_buf_puts(&newlabel, "b/");
                cf_buf_puts(&newlabel, label);
                CfBuf d;
                cf_buf_init(&d);
                cf_unified_diff(src, len, out, out_len, oldlabel.data,
                                newlabel.data, &d);
                if (d.len > 0u)
                    fwrite(d.data, 1u, d.len, stdout);
                cf_buf_free(&d);
                cf_buf_free(&oldlabel);
                cf_buf_free(&newlabel);
            }
        } else if (cli.in_place) {
            if (changed) {
                if (cf_write_path_atomic(path, out, out_len, err,
                                         sizeof(err)) != 0) {
                    fprintf(stderr, "cformat: %s\n", err);
                    any_error = 1;
                } else if (!cli.quiet) {
                    fprintf(stderr, "cformat: formatted %s\n", label);
                }
            }
        } else {
            if (out_len > 0u)
                fwrite(out, 1u, out_len, stdout);
        }
        free(out);
        free(src);
    }

    if (any_error)
        return 2;
    if ((cli.check || cli.diff) && any_changed)
        return 1;
    return 0;
}
