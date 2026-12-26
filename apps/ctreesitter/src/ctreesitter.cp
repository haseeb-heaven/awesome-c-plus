/* ctreesitter: incremental syntax parsing framework in Modern C+.
 *
 * A grammar spec is compiled to a parser; parses produce a concrete syntax
 * tree with byte ranges; edits reparse only the smallest affected subtree and
 * reuse the rest; queries match tree-sitter-style S-expression patterns for
 * highlights, symbols and custom captures.
 *
 * See README.md for the CLI, grammar format and query language. */
#include "cplus/cplus.h"
#include "ct_regex.hp"
#include "ct_grammar.hp"
#include "ct_tree.hp"
#include "ct_parse.hp"
#include "ct_query.hp"
#include "ct_highlight.hp"
#include "ct_embedded.hp"

#include <errno.h>
#include <stdarg.h>
#include <time.h>
#include <sys/stat.h>

#define CT_VERSION "ctreesitter 1.0.0"

static const char *CT_HELP =
"ctreesitter - incremental syntax parsing framework\n"
"\n"
"Usage: ctreesitter <command> [options]\n"
"\n"
"Commands:\n"
"  parse <file> [-g GRAMMAR] [--sexp|--json] [--check] [--quiet]\n"
"      Parse a file and print its concrete syntax tree. --check exits 1 when\n"
"      the tree contains ERROR or MISSING nodes.\n"
"  query <file> -g GRAMMAR (-q QUERY | -Q FILE) [--json]\n"
"      Run a tree-sitter-style S-expression query and print captures.\n"
"  highlight <file> [-g GRAMMAR] [--query FILE] [--json] [--no-color]\n"
"      Syntax-highlight a file using the grammar's highlights query (or an\n"
"      explicit --query file). --json prints capture spans instead of ANSI.\n"
"  symbols <file> [-g GRAMMAR] [--query FILE] [--json]\n"
"      List definitions using the grammar's symbols query.\n"
"  reparse <file> [-g GRAMMAR] --edit START:END:TEXT [--edit ...] [--verify]\n"
"      Apply byte edits incrementally. --verify compares every incremental\n"
"      tree against a fresh parse; --stats prints reuse counters to stderr.\n"
"  check-grammar <file.grammar> [--dump]\n"
"      Validate a grammar spec and print its symbols and rules.\n"
"  grammars [--json]\n"
"      List the built-in grammars.\n"
"  bench <file> [-g GRAMMAR] [-n ITER] [--incremental K]\n"
"      Measure parse throughput and incremental edit latency.\n"
"  selftest\n"
"      Run the built-in unit and incremental-correctness checks.\n"
"  --help, --version\n"
"\n"
"GRANMAR: a built-in name (json, c) or a path to a .grammar file. When -g is\n"
"omitted, .json/.jsonc mean json and .c/.h mean c.\n"
"\n"
"Edits use byte offsets into the current text; TEXT understands \\n \\t \\r \\\\\n"
"and \\xHH escapes. Example: --edit 12:12:{ --edit 40:45:null\n";

/* ---------- small utilities ---------- */

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static int read_all(const char *path, char **out, size_t *out_len) {
    int is_stdin = strcmp(path, "-") == 0;
    FILE *fp = is_stdin ? stdin : fopen(path, "rb");
    if (fp == (FILE *)0) {
        fprintf(stderr, "ctreesitter: cannot open '%s': %s\n", path, strerror(errno));
        return 0;
    }
    size_t cap = 8192;
    size_t len = 0;
    char *buf = (char *)malloc(cap + 1);
    if (buf == (char *)0) {
        fprintf(stderr, "ctreesitter: out of memory\n");
        exit(70);
    }
    for (;;) {
        if (len + 4096 > cap) {
            cap *= 2;
            char *grown_buf = (char *)realloc(buf, cap + 1);
            if (grown_buf == NULL) {
                fprintf(stderr, "ctreesitter: out of memory\n");
                exit(70);
            }
            buf = grown_buf;
        }
        size_t n = fread(buf + len, 1, cap - len, fp);
        len += n;
        if (n == 0)
            break;
    }
    buf[len] = 0;
    if (!is_stdin)
        fclose(fp);
    *out = buf;
    *out_len = len;
    return 1;
}

static const CtBuiltin *builtin_named(const char *name) {
    int i;
    for (i = 0; CT_BUILTINS[i].name != (const char *)0; i++) {
        if (strcmp(CT_BUILTINS[i].name, name) == 0)
            return &CT_BUILTINS[i];
    }
    return (const CtBuiltin *)0;
}

static int file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static CPLUS_NULLABLE const char *grammar_from_ext(const char *path) {
    size_t n = strlen(path);
    if (n >= 5 && strcmp(path + n - 5, ".json") == 0)
        return "json";
    if (n >= 6 && strcmp(path + n - 6, ".jsonc") == 0)
        return "json";
    if (n >= 2 && strcmp(path + n - 2, ".c") == 0)
        return "c";
    if (n >= 2 && strcmp(path + n - 2, ".h") == 0)
        return "c";
    return (const char *)0;
}

typedef struct LoadedGrammar {
    CtGrammar g;
    const char *highlights;
    const char *symbols;
    char err[256];
} LoadedGrammar;

static int load_grammar(const char *spec, LoadedGrammar *lg) {
    memset(lg, 0, sizeof(*lg));
    ct_grammar_init(&lg->g);
    const CtBuiltin *bi = builtin_named(spec);
    if (bi != (const CtBuiltin *)0) {
        if (!ct_grammar_compile(&lg->g, bi->grammar, strlen(bi->grammar), lg->err, sizeof(lg->err))) {
            fprintf(stderr, "ctreesitter: built-in grammar '%s' failed: %s\n", spec, lg->err);
            return 0;
        }
        lg->highlights = bi->highlights;
        lg->symbols = bi->symbols;
        return 1;
    }
    if (!file_exists(spec)) {
        fprintf(stderr, "ctreesitter: unknown grammar '%s' (built-ins: json, c; or a .grammar path)\n", spec);
        return 0;
    }
    CPLUS_NULLABLE char *src = (char *)0;
    size_t len = 0;
    if (!read_all(spec, &src, &len))
        return 0;
    int ok = ct_grammar_compile(&lg->g, src, len, lg->err, sizeof(lg->err));
    free(src);
    if (!ok) {
        fprintf(stderr, "ctreesitter: grammar '%s': %s\n", spec, lg->err);
        return 0;
    }
    return 1;
}

static void report_tree_errors(CtTree *t, const char *path) {
    int shown = 0;
    uint32_t i;
    for (i = 0; i < t->n && shown < 12; i++) {
        CtNode *nd = &t->nodes[i];
        if (!(nd->flags & (CT_F_ERROR | CT_F_MISSING)))
            continue;
        int line = 0, col = 0;
        ct_tree_line_col(t, nd->start, &line, &col);
        if (nd->flags & CT_F_MISSING) {
            fprintf(stderr, "%s:%d:%d: error: missing %s\n", path, line, col, ct_sym_name(t->g, (int)nd->kind));
        } else {
            int el = 0, ec = 0;
            ct_tree_line_col(t, nd->end, &el, &ec);
            fprintf(stderr, "%s:%d:%d: error: unexpected input (%.20s)\n", path, line, col,
                    nd->start < t->src_len ? t->src + nd->start : "");
        }
        shown++;
    }
    if ((int)t->error_count > shown)
        fprintf(stderr, "%s: %u errors total\n", path, t->error_count);
}

static void tree_equal_summary(CtTree *a, CtTree *b, CtBuf *why) {
    if (a->n != b->n) {
        ct_buf_printf(why, "node count %u vs %u", a->n, b->n);
        return;
    }
    uint32_t i;
    for (i = 0; i < a->n; i++) {
        CtNode *x = &a->nodes[i];
        CtNode *y = &b->nodes[i];
        if (x->kind != y->kind || x->start != y->start || x->end != y->end || x->field != y->field ||
            x->flags != y->flags || x->child_count != y->child_count || x->first_child != y->first_child) {
            ct_buf_printf(why, "node %u differs (kind %s/%s range %u-%u/%u-%u field %u/%u flags %u/%u children %u/%u size %u/%u)", i,
                          ct_sym_name(a->g, (int)x->kind), ct_sym_name(b->g, (int)y->kind), x->start, x->end, y->start,
                          y->end, x->field, y->field, x->flags, y->flags, x->child_count, y->child_count, x->subtree_size,
                          y->subtree_size);
            return;
        }
    }
    ct_buf_puts(why, "identical");
}

static int trees_equal(CtTree *a, CtTree *b) {
    if (a->n != b->n)
        return 0;
    uint32_t i;
    for (i = 0; i < a->n; i++) {
        CtNode *x = &a->nodes[i];
        CtNode *y = &b->nodes[i];
        if (x->kind != y->kind || x->start != y->start || x->end != y->end || x->field != y->field ||
            x->flags != y->flags || x->child_count != y->child_count || x->first_child != y->first_child)
            return 0;
    }
    return 1;
}

static CPLUS_NULLABLE const char *next_arg(int argc, char **argv, int *i, const char *flag) {
    if (*i + 1 >= argc) {
        fprintf(stderr, "ctreesitter: option %s needs a value\n", flag);
        return (const char *)0;
    }
    *i += 1;
    return argv[*i];
}

/* ---------- parse ---------- */

static int cmd_parse(int argc, char **argv) {
    CPLUS_NULLABLE const char *file = (const char *)0;
    CPLUS_NULLABLE const char *gspec = (const char *)0;
    int json = 0;
    int check = 0;
    int quiet = 0;
    int i;
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-g") == 0 || strcmp(a, "--grammar") == 0) {
            gspec = next_arg(argc, argv, &i, a);
            if (gspec == (const char *)0)
                return 2;
        } else if (strcmp(a, "--json") == 0) {
            json = 1;
        } else if (strcmp(a, "--sexp") == 0) {
            json = 0;
        } else if (strcmp(a, "--check") == 0) {
            check = 1;
        } else if (strcmp(a, "--quiet") == 0) {
            quiet = 1;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "ctreesitter: unknown parse option '%s'\n", a);
            return 2;
        } else if (file == (const char *)0) {
            file = a;
        } else {
            fprintf(stderr, "ctreesitter: parse takes one file\n");
            return 2;
        }
    }
    if (file == (const char *)0) {
        fprintf(stderr, "usage: ctreesitter parse <file> [-g GRAMMAR] [--sexp|--json] [--check]\n");
        return 2;
    }
    if (gspec == (const char *)0)
        gspec = grammar_from_ext(file);
    if (gspec == (const char *)0) {
        fprintf(stderr, "ctreesitter: cannot infer grammar for '%s'; pass -g json|c|<file.grammar>\n", file);
        return 2;
    }
    LoadedGrammar lg;
    if (!load_grammar(gspec, &lg))
        return 2;
    CPLUS_NULLABLE char *src = (char *)0;
    size_t len = 0;
    if (!read_all(file, &src, &len)) {
        ct_grammar_free(&lg.g);
        return 1;
    }
    CtTree t;
    ct_tree_init(&t, &lg.g);
    ct_parse_full(&lg.g, src, len, &t);
    if (!quiet) {
        CtBuf out;
        ct_buf_init(&out);
        if (json)
            ct_tree_write_json(&t, &out);
        else
            ct_tree_write_sexp(&t, &out);
        if (out.data != (char *)0)
            fwrite(out.data, 1, out.len, stdout);
        fputc('\n', stdout);
        ct_buf_free(&out);
    }
    report_tree_errors(&t, file);
    int rc = (check && t.has_error) ? 1 : 0;
    ct_tree_free(&t);
    free(src);
    ct_grammar_free(&lg.g);
    return rc;
}

/* ---------- query ---------- */

static void capture_to_json(CtTree *t, const char *capname, uint32_t ni, CtBuf *b) {
    CtNode *nd = &t->nodes[ni];
    int sl = 0, sc = 0, el = 0, ec = 0;
    ct_tree_line_col(t, nd->start, &sl, &sc);
    ct_tree_line_col(t, nd->end, &el, &ec);
    ct_buf_puts(b, "{\"capture\":");
    ct_json_escape(b, capname, strlen(capname));
    ct_buf_puts(b, ",\"kind\":");
    ct_json_escape(b, ct_sym_name(t->g, (int)nd->kind), strlen(ct_sym_name(t->g, (int)nd->kind)));
    ct_buf_printf(b, ",\"start_byte\":%u,\"end_byte\":%u,\"start_line\":%d,\"start_col\":%d,\"end_line\":%d,\"end_col\":%d,\"text\":",
                  nd->start, nd->end, sl, sc, el, ec);
    ct_json_escape(b, t->src + nd->start, (size_t)(nd->end - nd->start));
    ct_buf_putc(b, '}');
}

static int cmd_query(int argc, char **argv) {
    CPLUS_NULLABLE const char *file = (const char *)0;
    CPLUS_NULLABLE const char *gspec = (const char *)0;
    CPLUS_NULLABLE const char *inline_q = (const char *)0;
    CPLUS_NULLABLE const char *qfile = (const char *)0;
    int json = 0;
    int i;
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-g") == 0 || strcmp(a, "--grammar") == 0) {
            gspec = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "-q") == 0 || strcmp(a, "--query") == 0) {
            inline_q = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "-Q") == 0 || strcmp(a, "--query-file") == 0) {
            qfile = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "--json") == 0) {
            json = 1;
        } else if (strcmp(a, "--sexp") == 0) {
            json = 0;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "ctreesitter: unknown query option '%s'\n", a);
            return 2;
        } else if (file == (const char *)0) {
            file = a;
        } else {
            fprintf(stderr, "ctreesitter: query takes one file\n");
            return 2;
        }
    }
    if (file == (const char *)0 || (inline_q == (const char *)0 && qfile == (const char *)0)) {
        fprintf(stderr, "usage: ctreesitter query <file> -g GRAMMAR (-q QUERY | -Q FILE) [--json]\n");
        return 2;
    }
    if (gspec == (const char *)0)
        gspec = grammar_from_ext(file);
    if (gspec == (const char *)0) {
        fprintf(stderr, "ctreesitter: cannot infer grammar; pass -g\n");
        return 2;
    }
    CPLUS_NULLABLE char *qtext = (char *)0;
    size_t qlen = 0;
    if (qfile != (const char *)0) {
        if (!read_all(qfile, &qtext, &qlen))
            return 1;
    } else {
        qtext = strdup(qfile == (const char *)0 ? inline_q : inline_q);
        qlen = strlen(qtext);
    }
    LoadedGrammar lg;
    if (!load_grammar(gspec, &lg)) {
        free(qtext);
        return 2;
    }
    CPLUS_NULLABLE char *src = (char *)0;
    size_t len = 0;
    if (!read_all(file, &src, &len)) {
        free(qtext);
        ct_grammar_free(&lg.g);
        return 1;
    }
    CtTree t;
    ct_tree_init(&t, &lg.g);
    ct_parse_full(&lg.g, src, len, &t);
    CtQuery q;
    if (!ct_query_compile(&q, &lg.g, qtext)) {
        fprintf(stderr, "ctreesitter: query error: %s\n", q.err);
        ct_query_free(&q);
        ct_tree_free(&t);
        free(src);
        free(qtext);
        ct_grammar_free(&lg.g);
        return 2;
    }
    QResults res;
    q_results_init(&res);
    ct_query_exec(&q, &t, &res);
    CtBuf out;
    ct_buf_init(&out);
    int ri, ci;
    if (json) {
        ct_buf_puts(&out, "{\"captures\":[");
        int first = 1;
        for (ri = 0; ri < res.n; ri++) {
            for (ci = 0; ci < res.v[ri].ncaps; ci++) {
                if (!first)
                    ct_buf_putc(&out, ',');
                first = 0;
                capture_to_json(&t, res.v[ri].caps[ci].name, res.v[ri].caps[ci].node, &out);
            }
        }
        ct_buf_puts(&out, "]}\n");
    } else {
        for (ri = 0; ri < res.n; ri++) {
            for (ci = 0; ci < res.v[ri].ncaps; ci++) {
                CtNode *nd = &t.nodes[res.v[ri].caps[ci].node];
                int sl = 0, sc = 0;
                ct_tree_line_col(&t, nd->start, &sl, &sc);
                ct_buf_printf(&out, "%s\t%s\t%d:%d\t%.*s\n", res.v[ri].caps[ci].name, ct_sym_name(&lg.g, (int)nd->kind),
                              sl, sc, (int)(nd->end - nd->start), t.src + nd->start);
            }
        }
    }
    if (out.data != (char *)0)
        fwrite(out.data, 1, out.len, stdout);
    ct_buf_free(&out);
    q_results_free(&res);
    ct_query_free(&q);
    ct_tree_free(&t);
    free(src);
    free(qtext);
    ct_grammar_free(&lg.g);
    return 0;
}

/* ---------- highlight ---------- */

static int cmd_highlight(int argc, char **argv) {
    CPLUS_NULLABLE const char *file = (const char *)0;
    CPLUS_NULLABLE const char *gspec = (const char *)0;
    CPLUS_NULLABLE const char *qfile = (const char *)0;
    int json = 0;
    int nocolor = 0;
    int i;
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-g") == 0 || strcmp(a, "--grammar") == 0) {
            gspec = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "--query") == 0 || strcmp(a, "-Q") == 0) {
            qfile = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "--json") == 0) {
            json = 1;
        } else if (strcmp(a, "--no-color") == 0) {
            nocolor = 1;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "ctreesitter: unknown highlight option '%s'\n", a);
            return 2;
        } else if (file == (const char *)0) {
            file = a;
        } else {
            fprintf(stderr, "ctreesitter: highlight takes one file\n");
            return 2;
        }
    }
    if (file == (const char *)0) {
        fprintf(stderr, "usage: ctreesitter highlight <file> [-g GRAMMAR] [--query FILE] [--json]\n");
        return 2;
    }
    if (gspec == (const char *)0)
        gspec = grammar_from_ext(file);
    if (gspec == (const char *)0) {
        fprintf(stderr, "ctreesitter: cannot infer grammar; pass -g\n");
        return 2;
    }
    LoadedGrammar lg;
    if (!load_grammar(gspec, &lg))
        return 2;
    CPLUS_NULLABLE char *qtext = (char *)0;
    size_t qlen = 0;
    if (qfile != (const char *)0) {
        if (!read_all(qfile, &qtext, &qlen)) {
            ct_grammar_free(&lg.g);
            return 1;
        }
    } else if (lg.highlights != (const char *)0) {
        qtext = strdup(lg.highlights);
    } else {
        fprintf(stderr, "ctreesitter: grammar '%s' has no built-in highlights query; pass --query FILE\n", gspec);
        ct_grammar_free(&lg.g);
        return 2;
    }
    CPLUS_NULLABLE char *src = (char *)0;
    size_t len = 0;
    if (!read_all(file, &src, &len)) {
        free(qtext);
        ct_grammar_free(&lg.g);
        return 1;
    }
    CtTree t;
    ct_tree_init(&t, &lg.g);
    ct_parse_full(&lg.g, src, len, &t);
    CtQuery q;
    if (!ct_query_compile(&q, &lg.g, qtext)) {
        fprintf(stderr, "ctreesitter: highlight query error: %s\n", q.err);
        ct_query_free(&q);
        ct_tree_free(&t);
        free(src);
        free(qtext);
        ct_grammar_free(&lg.g);
        return 2;
    }
    QResults res;
    q_results_init(&res);
    ct_query_exec(&q, &t, &res);
    CtSpans spans;
    memset(&spans, 0, sizeof(spans));
    ct_collect_spans(&t, &res, &spans);
    CtBuf out;
    ct_buf_init(&out);
    if (json) {
        ct_spans_write_json(&t, &spans, &out);
        ct_buf_putc(&out, '\n');
    } else {
        int tty = !nocolor;
        ct_highlight_paint(&t, &spans, tty, &out);
        if (out.len > 0 && out.data[out.len - 1] != '\n')
            ct_buf_putc(&out, '\n');
    }
    if (out.data != (char *)0)
        fwrite(out.data, 1, out.len, stdout);
    ct_buf_free(&out);
    free(spans.v);
    q_results_free(&res);
    ct_query_free(&q);
    ct_tree_free(&t);
    free(src);
    free(qtext);
    ct_grammar_free(&lg.g);
    return 0;
}

/* ---------- symbols ---------- */

static int cmd_symbols(int argc, char **argv) {
    CPLUS_NULLABLE const char *file = (const char *)0;
    CPLUS_NULLABLE const char *gspec = (const char *)0;
    CPLUS_NULLABLE const char *qfile = (const char *)0;
    int json = 0;
    int i;
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-g") == 0 || strcmp(a, "--grammar") == 0) {
            gspec = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "--query") == 0 || strcmp(a, "-Q") == 0) {
            qfile = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "--json") == 0) {
            json = 1;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "ctreesitter: unknown symbols option '%s'\n", a);
            return 2;
        } else if (file == (const char *)0) {
            file = a;
        } else {
            fprintf(stderr, "ctreesitter: symbols takes one file\n");
            return 2;
        }
    }
    if (file == (const char *)0) {
        fprintf(stderr, "usage: ctreesitter symbols <file> [-g GRAMMAR] [--query FILE] [--json]\n");
        return 2;
    }
    if (gspec == (const char *)0)
        gspec = grammar_from_ext(file);
    if (gspec == (const char *)0) {
        fprintf(stderr, "ctreesitter: cannot infer grammar; pass -g\n");
        return 2;
    }
    LoadedGrammar lg;
    if (!load_grammar(gspec, &lg))
        return 2;
    CPLUS_NULLABLE char *qtext = (char *)0;
    size_t qlen = 0;
    if (qfile != (const char *)0) {
        if (!read_all(qfile, &qtext, &qlen)) {
            ct_grammar_free(&lg.g);
            return 1;
        }
    } else if (lg.symbols != (const char *)0) {
        qtext = strdup(lg.symbols);
    } else {
        fprintf(stderr, "ctreesitter: grammar '%s' has no built-in symbols query; pass --query FILE\n", gspec);
        ct_grammar_free(&lg.g);
        return 2;
    }
    CPLUS_NULLABLE char *src = (char *)0;
    size_t len = 0;
    if (!read_all(file, &src, &len)) {
        free(qtext);
        ct_grammar_free(&lg.g);
        return 1;
    }
    CtTree t;
    ct_tree_init(&t, &lg.g);
    ct_parse_full(&lg.g, src, len, &t);
    CtQuery q;
    if (!ct_query_compile(&q, &lg.g, qtext)) {
        fprintf(stderr, "ctreesitter: symbols query error: %s\n", q.err);
        ct_query_free(&q);
        ct_tree_free(&t);
        free(src);
        free(qtext);
        ct_grammar_free(&lg.g);
        return 2;
    }
    QResults res;
    q_results_init(&res);
    ct_query_exec(&q, &t, &res);
    CtBuf out;
    ct_buf_init(&out);
    int ri, ci;
    if (json) {
        ct_buf_puts(&out, "{\"symbols\":[");
        int first = 1;
        for (ri = 0; ri < res.n; ri++) {
            for (ci = 0; ci < res.v[ri].ncaps; ci++) {
                CtNode *nd = &t.nodes[res.v[ri].caps[ci].node];
                int sl = 0, sc = 0;
                ct_tree_line_col(&t, nd->start, &sl, &sc);
                if (!first)
                    ct_buf_putc(&out, ',');
                first = 0;
                ct_buf_puts(&out, "{\"kind\":");
                ct_json_escape(&out, res.v[ri].caps[ci].name, strlen(res.v[ri].caps[ci].name));
                ct_buf_printf(&out, ",\"name\":");
                ct_json_escape(&out, t.src + nd->start, (size_t)(nd->end - nd->start));
                ct_buf_printf(&out, ",\"line\":%d,\"col\":%d,\"start_byte\":%u,\"end_byte\":%u}", sl, sc, nd->start, nd->end);
            }
        }
        ct_buf_puts(&out, "]}\n");
    } else {
        for (ri = 0; ri < res.n; ri++) {
            for (ci = 0; ci < res.v[ri].ncaps; ci++) {
                CtNode *nd = &t.nodes[res.v[ri].caps[ci].node];
                int sl = 0, sc = 0;
                ct_tree_line_col(&t, nd->start, &sl, &sc);
                ct_buf_printf(&out, "%s\t%.*s\t%d:%d\n", res.v[ri].caps[ci].name, (int)(nd->end - nd->start),
                              t.src + nd->start, sl, sc);
            }
        }
    }
    if (out.data != (char *)0)
        fwrite(out.data, 1, out.len, stdout);
    ct_buf_free(&out);
    q_results_free(&res);
    ct_query_free(&q);
    ct_tree_free(&t);
    free(src);
    free(qtext);
    ct_grammar_free(&lg.g);
    return 0;
}

/* ---------- reparse ---------- */

static int parse_edit_spec(const char *spec, size_t *start, size_t *end, char **text, size_t *tlen) {
    const char *c1 = strchr(spec, ':');
    if (c1 == (const char *)0)
        return 0;
    const char *c2 = strchr(c1 + 1, ':');
    if (c2 == (const char *)0)
        return 0;
    CPLUS_NULLABLE char *endp = (char *)0;
    long s = strtol(spec, &endp, 10);
    long e = strtol(c1 + 1, &endp, 10);
    if (s < 0 || e < s)
        return 0;
    *start = (size_t)s;
    *end = (size_t)e;
    const char *raw = c2 + 1;
    size_t rawlen = strlen(raw);
    char *out = (char *)malloc(rawlen + 1);
    if (out == (char *)0)
        return 0;
    size_t n = 0;
    size_t i;
    for (i = 0; i < rawlen; i++) {
        char ch = raw[i];
        if (ch == '\\' && i + 1 < rawlen) {
            i++;
            char e2 = raw[i];
            if (e2 == 'n')
                out[n++] = '\n';
            else if (e2 == 't')
                out[n++] = '\t';
            else if (e2 == 'r')
                out[n++] = '\r';
            else if (e2 == '\\')
                out[n++] = '\\';
            else if (e2 == 'x' && i + 2 < rawlen) {
                char hex[3];
                hex[0] = raw[i + 1];
                hex[1] = raw[i + 2];
                hex[2] = 0;
                out[n++] = (char)strtol(hex, (char **)0, 16);
                i += 2;
            } else
                out[n++] = e2;
        } else {
            out[n++] = ch;
        }
    }
    out[n] = 0;
    *text = out;
    *tlen = n;
    return 1;
}

static int cmd_reparse(int argc, char **argv) {
    CPLUS_NULLABLE const char *file = (const char *)0;
    CPLUS_NULLABLE const char *gspec = (const char *)0;
    const char *edits[64];
    int nedits = 0;
    int verify = 0;
    int stats = 0;
    int json = 0;
    int quiet = 0;
    int i;
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-g") == 0 || strcmp(a, "--grammar") == 0) {
            gspec = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "--edit") == 0) {
            const char *e = next_arg(argc, argv, &i, a);
            if (e == (const char *)0 || nedits >= 64) {
                fprintf(stderr, "ctreesitter: too many --edit options\n");
                return 2;
            }
            edits[nedits++] = e;
        } else if (strcmp(a, "--verify") == 0) {
            verify = 1;
        } else if (strcmp(a, "--stats") == 0) {
            stats = 1;
        } else if (strcmp(a, "--json") == 0) {
            json = 1;
        } else if (strcmp(a, "--sexp") == 0) {
            json = 0;
        } else if (strcmp(a, "--quiet") == 0) {
            quiet = 1;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "ctreesitter: unknown reparse option '%s'\n", a);
            return 2;
        } else if (file == (const char *)0) {
            file = a;
        } else {
            fprintf(stderr, "ctreesitter: reparse takes one file\n");
            return 2;
        }
    }
    if (file == (const char *)0 || nedits == 0) {
        fprintf(stderr, "usage: ctreesitter reparse <file> [-g GRAMMAR] --edit START:END:TEXT [--verify] [--stats]\n");
        return 2;
    }
    if (gspec == (const char *)0)
        gspec = grammar_from_ext(file);
    if (gspec == (const char *)0) {
        fprintf(stderr, "ctreesitter: cannot infer grammar; pass -g\n");
        return 2;
    }
    LoadedGrammar lg;
    if (!load_grammar(gspec, &lg))
        return 2;
    CPLUS_NULLABLE char *src = (char *)0;
    size_t len = 0;
    if (!read_all(file, &src, &len)) {
        ct_grammar_free(&lg.g);
        return 1;
    }
    CtTree t;
    ct_tree_init(&t, &lg.g);
    ct_parse_full(&lg.g, src, len, &t);
    free(src);
    int rc = 0;
    uint32_t reused_total = 0;
    int full_count = 0;
    for (i = 0; i < nedits; i++) {
        size_t start = 0, end = 0, tlen = 0;
        CPLUS_NULLABLE char *text = (char *)0;
        if (!parse_edit_spec(edits[i], &start, &end, &text, &tlen)) {
            fprintf(stderr, "ctreesitter: bad edit spec '%s' (expected START:END:TEXT)\n", edits[i]);
            rc = 2;
            break;
        }
        CtEditStats st;
        ct_tree_edit(&t, start, end, text, tlen, &st);
        free(text);
        reused_total += st.reused_nodes;
        if (st.was_full)
            full_count++;
        if (verify) {
            CtTree fresh;
            ct_tree_init(&fresh, &lg.g);
            ct_parse_full(&lg.g, t.src, t.src_len, &fresh);
            if (!trees_equal(&t, &fresh)) {
                CtBuf why;
                ct_buf_init(&why);
                tree_equal_summary(&t, &fresh, &why);
                fprintf(stderr, "verify: MISMATCH after edit %d: %s\n", i + 1, why.data != (char *)0 ? why.data : "?");
                ct_buf_free(&why);
                rc = 1;
                ct_tree_free(&fresh);
                break;
            }
            ct_tree_free(&fresh);
        }
        if (stats) {
            fprintf(stderr,
                    "edit %d: reused=%u reparsed=%u bytes=%u levels=%d full=%s delta=%ld len=%zu\n", i + 1,
                    st.reused_nodes, st.reparsed_nodes, st.reparsed_bytes, st.levels, st.was_full ? "yes" : "no",
                    (long)tlen - (long)(end - start), t.src_len);
        }
    }
    if (rc == 0 && verify)
        fprintf(stderr, "verify: ok (%d edits, %u nodes reused, %d full reparses)\n", nedits, reused_total, full_count);
    if (rc == 0 && !quiet) {
        CtBuf out;
        ct_buf_init(&out);
        if (json)
            ct_tree_write_json(&t, &out);
        else
            ct_tree_write_sexp(&t, &out);
        if (out.data != (char *)0)
            fwrite(out.data, 1, out.len, stdout);
        fputc('\n', stdout);
        ct_buf_free(&out);
    }
    ct_tree_free(&t);
    ct_grammar_free(&lg.g);
    return rc;
}

/* ---------- check-grammar / grammars ---------- */

static int cmd_check_grammar(int argc, char **argv) {
    CPLUS_NULLABLE const char *file = (const char *)0;
    int dump = 0;
    int i;
    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--dump") == 0)
            dump = 1;
        else if (argv[i][0] == '-' && argv[i][1] != 0) {
            fprintf(stderr, "ctreesitter: unknown check-grammar option '%s'\n", argv[i]);
            return 2;
        } else if (file == (const char *)0)
            file = argv[i];
    }
    if (file == (const char *)0) {
        fprintf(stderr, "usage: ctreesitter check-grammar <file.grammar> [--dump]\n");
        return 2;
    }
    CPLUS_NULLABLE char *src = (char *)0;
    size_t len = 0;
    if (!read_all(file, &src, &len))
        return 1;
    CtGrammar g;
    ct_grammar_init(&g);
    char err[256];
    if (!ct_grammar_compile(&g, src, len, err, sizeof(err))) {
        fprintf(stderr, "ctreesitter: %s: invalid grammar: %s\n", file, err);
        ct_grammar_free(&g);
        free(src);
        return 1;
    }
    free(src);
    int nrules = 0, ntokens = 0, nlits = 0, i2;
    for (i2 = 0; i2 < g.nsyms; i2++) {
        if (g.syms[i2].kind == CT_KIND_RULE)
            nrules++;
        else if (g.syms[i2].kind == CT_KIND_TOKEN)
            ntokens++;
        else if (g.syms[i2].kind == CT_KIND_LITERAL)
            nlits++;
    }
    printf("grammar %s\n", g.name != (char *)0 ? g.name : "(unnamed)");
    printf("start: %s\n", ct_sym_name(&g, g.root_rule));
    printf("symbols: %d (%d rules, %d tokens, %d literals)\n", g.nsyms, nrules, ntokens, nlits);
    printf("fields: %d\n", g.nfields);
    printf("extras:");
    int e;
    for (e = 0; e < g.nextras; e++)
        printf(" %s", ct_sym_name(&g, g.extras[e]));
    printf("\n");
    if (dump) {
        printf("rules:\n");
        for (i2 = 0; i2 < g.nrules; i2++) {
            CtRule *r = &g.rules[i2];
            printf("  %s (%d alternatives, %d sequences)\n", ct_sym_name(&g, r->sym), r->body.n, r->body.n);
        }
        printf("symbols:\n");
        for (i2 = CT_SYM_FIRST_USER; i2 < g.nsyms; i2++) {
            const char *k = g.syms[i2].kind == CT_KIND_RULE ? "rule" : (g.syms[i2].kind == CT_KIND_TOKEN ? "token" : "literal");
            printf("  %d %s %s%s\n", i2, k, g.syms[i2].name, g.syms[i2].named ? "" : " (hidden)");
        }
    }
    ct_grammar_free(&g);
    return 0;
}

static int cmd_grammars(int argc, char **argv) {
    int json = 0;
    int i;
    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0)
            json = 1;
    }
    if (json) {
        printf("{\"grammars\":[");
        int first = 1;
        const CtBuiltin *bi;
        for (bi = CT_BUILTINS; bi->name != (const char *)0; bi++) {
            CtGrammar g;
            ct_grammar_init(&g);
            char err[256];
            ct_grammar_compile(&g, bi->grammar, strlen(bi->grammar), err, sizeof(err));
            if (!first)
                printf(",");
            first = 0;
            int nrules = 0, ntokens = 0, nlits = 0, k;
            for (k = 0; k < g.nsyms; k++) {
                if (g.syms[k].kind == CT_KIND_RULE)
                    nrules++;
                else if (g.syms[k].kind == CT_KIND_TOKEN)
                    ntokens++;
                else if (g.syms[k].kind == CT_KIND_LITERAL)
                    nlits++;
            }
            printf("{\"name\":\"%s\",\"rules\":%d,\"tokens\":%d,\"literals\":%d,\"fields\":%d,\"highlights\":%s,\"symbols\":%s}",
                   bi->name, nrules, ntokens, nlits, g.nfields, bi->highlights ? "true" : "false",
                   bi->symbols ? "true" : "false");
            ct_grammar_free(&g);
        }
        printf("]}\n");
    } else {
        const CtBuiltin *bi;
        for (bi = CT_BUILTINS; bi->name != (const char *)0; bi++) {
            printf("%s\n", bi->name);
        }
    }
    return 0;
}

/* ---------- bench ---------- */

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static int cmd_bench(int argc, char **argv) {
    CPLUS_NULLABLE const char *file = (const char *)0;
    CPLUS_NULLABLE const char *gspec = (const char *)0;
    int iters = 20;
    int incremental = 0;
    int json = 0;
    int verify = 1;
    int i;
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-g") == 0 || strcmp(a, "--grammar") == 0) {
            gspec = next_arg(argc, argv, &i, a);
        } else if (strcmp(a, "-n") == 0) {
            const char *v = next_arg(argc, argv, &i, a);
            if (v != (const char *)0)
                iters = atoi(v);
        } else if (strcmp(a, "--incremental") == 0) {
            const char *v = next_arg(argc, argv, &i, a);
            if (v != (const char *)0)
                incremental = atoi(v);
        } else if (strcmp(a, "--json") == 0) {
            json = 1;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "ctreesitter: unknown bench option '%s'\n", a);
            return 2;
        } else if (file == (const char *)0) {
            file = a;
        }
    }
    if (file == (const char *)0 || iters < 1) {
        fprintf(stderr, "usage: ctreesitter bench <file> [-g GRAMMAR] [-n ITER] [--incremental K]\n");
        return 2;
    }
    if (gspec == (const char *)0)
        gspec = grammar_from_ext(file);
    if (gspec == (const char *)0) {
        fprintf(stderr, "ctreesitter: cannot infer grammar; pass -g\n");
        return 2;
    }
    LoadedGrammar lg;
    if (!load_grammar(gspec, &lg))
        return 2;
    CPLUS_NULLABLE char *src = (char *)0;
    size_t len = 0;
    if (!read_all(file, &src, &len)) {
        ct_grammar_free(&lg.g);
        return 1;
    }
    CtTree t;
    ct_tree_init(&t, &lg.g);
    ct_parse_full(&lg.g, src, len, &t);
    double t0 = now_ms();
    int it;
    for (it = 0; it < iters; it++)
        ct_parse_full(&lg.g, src, len, &t);
    double full_total = now_ms() - t0;
    double full_ms = full_total / (double)iters;
    double mbps = len > 0 ? ((double)len / (1024.0 * 1024.0)) / (full_ms / 1000.0) : 0.0;
    printf("full parse: %d iterations, %.3f ms total, %.4f ms/parse, %.2f MB/s, %u nodes, %zu bytes\n",
           iters, full_total, full_ms, mbps, t.n, len);
    double inc_ms = 0.0;
    double reuse_pct = 0.0;
    int full_reparses = 0;
    int verified = 0;
    if (incremental > 0) {
        uint32_t seed = 0x1234567u;
        double reused_sum = 0.0;
        double total_sum = 0.0;
        int done = 0;
        double isum = 0.0;
        int tries = 0;
        while (done < incremental && tries < incremental * 20) {
            tries++;
            int cands = 0;
            uint32_t ci;
            for (ci = 0; ci < t.n; ci++) {
                CtNode *nd = &t.nodes[ci];
                if ((nd->flags & CT_F_TOKEN) && !(nd->flags & CT_F_EXTRA) && nd->end > nd->start && nd->kind < (uint32_t)lg.g.nsyms && lg.g.syms[nd->kind].kind == CT_KIND_TOKEN)
                    cands++;
            }
            if (cands == 0)
                break;
            int pick = (int)(xorshift32(&seed) % (uint32_t)cands);
            uint32_t chosen = 0;
            for (ci = 0; ci < t.n; ci++) {
                CtNode *nd = &t.nodes[ci];
                if ((nd->flags & CT_F_TOKEN) && !(nd->flags & CT_F_EXTRA) && nd->end > nd->start && nd->kind < (uint32_t)lg.g.nsyms && lg.g.syms[nd->kind].kind == CT_KIND_TOKEN) {
                    if (pick == 0) {
                        chosen = ci;
                        break;
                    }
                    pick--;
                }
            }
            CtNode nd = t.nodes[chosen];
            char ch = t.src[nd.start];
            char repl;
            if (ch >= '0' && ch <= '9')
                repl = (ch == '7') ? '8' : '7';
            else if ((ch >= 'a' && ch <= 'w') || (ch >= 'A' && ch <= 'W'))
                repl = (char)(ch + 1);
            else
                continue;
            size_t pos = nd.start + (size_t)(xorshift32(&seed) % (nd.end - nd.start));
            CtEditStats st;
            double e0 = now_ms();
            ct_tree_edit(&t, pos, pos + 1, &repl, 1, &st);
            double e1 = now_ms();
            isum += (e1 - e0);
            reused_sum += st.reused_nodes;
            total_sum += t.n;
            if (st.was_full)
                full_reparses++;
            done++;
            if (done % 25 == 0 && verify) {
                CtTree fresh;
                ct_tree_init(&fresh, &lg.g);
                ct_parse_full(&lg.g, t.src, t.src_len, &fresh);
                if (trees_equal(&t, &fresh))
                    verified++;
                ct_tree_free(&fresh);
            }
        }
        if (done > 0) {
            inc_ms = isum / (double)done;
            reuse_pct = total_sum > 0 ? 100.0 * reused_sum / total_sum : 0.0;
        }
        printf("incremental: %d edits, %.4f ms/edit, %.1f%% of full parse, %.1f%% nodes reused, %d full reparses, %d verified\n",
               done, inc_ms, full_ms > 0 ? 100.0 * inc_ms / full_ms : 0.0, reuse_pct, full_reparses, verified);
    }
    if (json) {
        printf("{\"bytes\":%zu,\"nodes\":%u,\"iters\":%d,\"full_total_ms\":%.3f,\"full_ms\":%.4f,\"mb_per_s\":%.2f,"
               "\"incremental_edits\":%d,\"incremental_ms\":%.5f,\"reuse_pct\":%.2f,\"full_reparses\":%d}\n",
               len, t.n, iters, full_total, full_ms, mbps, incremental, inc_ms, reuse_pct, full_reparses);
    }
    ct_tree_free(&t);
    free(src);
    ct_grammar_free(&lg.g);
    return 0;
}

/* ---------- selftest ---------- */

static int st_fail = 0;
static int st_pass = 0;

static void ct_check(int cond, const char *what) {
    if (cond) {
        st_pass++;
    } else {
        st_fail++;
        fprintf(stderr, "selftest FAIL: %s\n", what);
    }
}

static const char *ST_JSON_SAMPLE =
"{\n"
"  \"name\": \"ctreesitter\",\n"
"  \"version\": 1,\n"
"  \"tags\": [\"parser\", \"incremental\", true, null],\n"
"  \"nested\": {\"a\": [1, 2, 3], \"b\": {\"c\": -4.5e2}}\n"
"}\n";

static const char *ST_C_SAMPLE =
"#include <stdio.h>\n"
"struct point { int x; int y; };\n"
"int add(int a, int b) { return a + b; }\n"
"int main(void) {\n"
"  struct point p;\n"
"  int total = 0;\n"
"  for (int i = 0; i < 10; i++) {\n"
"    if (i % 2 == 0) total = total + i * 2; else total -= 1;\n"
"  }\n"
"  while (total > 100) { total = total / 2; }\n"
"  printf(\"%d\\n\", add(total, p.x));\n"
"  return 0;\n"
"}\n";

static int fuzz_edits(CtGrammar *g, const char *initial, size_t initial_len, int edits, uint32_t seed, int *full_count,
                      uint32_t *reused_total) {
    CtTree t;
    ct_tree_init(&t, g);
    ct_parse_full(g, initial, initial_len, &t);
    int i;
    for (i = 0; i < edits; i++) {
        uint32_t r = xorshift32(&seed);
        int op = (int)(r % 3);
        size_t len = t.src_len;
        size_t pos = len > 0 ? (size_t)(xorshift32(&seed) % (len + 1)) : 0;
        if (op == 0) {
            char buf[1];
            static const char pool[] = "{}[]\",:;()=+-*/<>!&|. \n1aZ_";
            buf[0] = pool[xorshift32(&seed) % (sizeof(pool) - 1)];
            CtEditStats st;
            ct_tree_edit(&t, pos, pos, buf, 1, &st);
            if (st.was_full)
                (*full_count)++;
            *reused_total += st.reused_nodes;
        } else if (op == 1 && len > 0) {
            if (pos >= len)
                pos = len - 1;
            size_t del = 1 + (size_t)(xorshift32(&seed) % 3);
            if (pos + del > len)
                del = len - pos;
            CtEditStats st;
            ct_tree_edit(&t, pos, pos + del, "", 0, &st);
            if (st.was_full)
                (*full_count)++;
            *reused_total += st.reused_nodes;
        } else {
            if (pos >= len)
                pos = len == 0 ? 0 : len - 1;
            char buf[1];
            static const char pool[] = "{}[]\",:;()=+-*/<>!&|. 1aZ_";
            buf[0] = pool[xorshift32(&seed) % (sizeof(pool) - 1)];
            CtEditStats st;
            ct_tree_edit(&t, pos, pos + 1, buf, 1, &st);
            if (st.was_full)
                (*full_count)++;
            *reused_total += st.reused_nodes;
        }
        CtTree fresh;
        ct_tree_init(&fresh, g);
        ct_parse_full(g, t.src, t.src_len, &fresh);
        int same = trees_equal(&t, &fresh);
        if (!same) {
            CtBuf why;
            ct_buf_init(&why);
            tree_equal_summary(&t, &fresh, &why);
            fprintf(stderr, "selftest: incremental mismatch at edit %d: %s\n", i, why.data != (char *)0 ? why.data : "?");
            fprintf(stderr, "selftest: source after edit:\n%.200s\n", t.src);
            ct_buf_free(&why);
        }
        ct_tree_free(&fresh);
        if (!same) {
            ct_tree_free(&t);
            return 0;
        }
    }
    ct_tree_free(&t);
    return 1;
}

static int cmd_selftest(int argc, char **argv) {
    (void)argc;
    (void)argv;
    st_fail = 0;
    st_pass = 0;
    /* 1. regex */
    {
        CtRegex rx;
        CtRxScratch sc;
        ct_rx_init(&rx);
        ct_rx_scratch_init(&sc);
        ct_check(ct_rx_compile(&rx, "ab+c", 4), "regex compile ab+c");
        const char *s = "xabbbcy";
        ct_check(ct_rx_match_at(&rx, &sc, s, strlen(s), 1) == 6, "regex longest match abbc");
        ct_check(ct_rx_match_at(&rx, &sc, s, strlen(s), 0) == -1, "regex no match at 0");
        ct_rx_free(&rx);
        ct_check(ct_rx_compile(&rx, "[a-zA-Z_][a-zA-Z0-9_]*", 22), "regex ident class");
        const char *id = "foo_12 +";
        ct_check(ct_rx_match_at(&rx, &sc, id, strlen(id), 0) == 6, "regex ident match length");
        ct_rx_free(&rx);
        ct_check(ct_rx_compile(&rx, "\"([^\"\\\\\\n]|\\\\.)*\"", strlen("\"([^\"\\\\\\n]|\\\\.)*\"")), "regex JSON string");
        const char *js = "\"a\\\"b\" tail";
        ct_check(ct_rx_match_at(&rx, &sc, js, strlen(js), 0) == 6, "regex JSON string escapes");
        ct_rx_free(&rx);
        ct_check(!ct_rx_compile(&rx, "(abc", 4), "regex rejects unbalanced group");
        ct_rx_free(&rx);
        ct_rx_scratch_free(&sc);
    }
    /* 2. grammars */
    CtGrammar gj;
    CtGrammar gc;
    ct_grammar_init(&gj);
    ct_grammar_init(&gc);
    char err[256];
    ct_check(ct_grammar_compile(&gj, ct_embed_grammar_json, strlen(ct_embed_grammar_json), err, sizeof(err)),
             "json grammar compiles");
    ct_check(ct_grammar_compile(&gc, ct_embed_grammar_c, strlen(ct_embed_grammar_c), err, sizeof(err)),
             "c grammar compiles");
    {
        CtGrammar bad;
        ct_grammar_init(&bad);
        ct_check(!ct_grammar_compile(&bad, "grammar x\nrule a = b\n", 20, err, sizeof(err)), "undefined symbol rejected");
        ct_grammar_free(&bad);
        ct_grammar_init(&bad);
        ct_check(!ct_grammar_compile(&bad, "grammar x\ntoken t = /[a/ \nrule a = t\n", 31, err, sizeof(err)),
                 "bad regex rejected");
        ct_grammar_free(&bad);
    }
    /* 3. JSON parse */
    {
        CtTree t;
        ct_tree_init(&t, &gj);
        ct_parse_full(&gj, ST_JSON_SAMPLE, strlen(ST_JSON_SAMPLE), &t);
        CtBuf b;
        ct_buf_init(&b);
        ct_tree_write_sexp(&t, &b);
        ct_check(!t.has_error, "json sample parses without errors");
        ct_check(strstr(b.data, "(document (value (object") != (char *)0, "json root is document/object");
        ct_check(strstr(b.data, "key: (STRING)") != (char *)0, "json pair key field");
        ct_check(strstr(b.data, "value: (value") != (char *)0, "json pair value field");
        /* every node range is within the source and children fit in parents */
        int ranges_ok = 1;
        uint32_t i;
        for (i = 0; i < t.n; i++) {
            CtNode *nd = &t.nodes[i];
            if (nd->start > nd->end || nd->end > t.src_len)
                ranges_ok = 0;
            uint32_t k;
            for (k = 0; k < nd->child_count; k++) {
                CtNode *ch = &t.nodes[ct_child_index(&t, i, k)];
                if (ch->start < nd->start || ch->end > nd->end)
                    ranges_ok = 0;
            }
        }
        ct_check(ranges_ok, "json node byte ranges nest correctly");
        ct_buf_free(&b);
        ct_tree_free(&t);
        /* malformed JSON: error recovery produces ERROR/MISSING and consumes all input */
        const char *bad_inputs[] = {"{\"a\": }", "{\"a\" 1}", "[1, 2,]", "{\"a\": [1, 2]", "tru", "{\"a\": 1} extra", "", "[[[[", "{\"a\": \"unterminated}"};
        int bi;
        for (bi = 0; bi < 9; bi++) {
            CtTree bt;
            ct_tree_init(&bt, &gj);
            size_t bl = strlen(bad_inputs[bi]);
            ct_parse_full(&gj, bad_inputs[bi], bl, &bt);
            char label[96];
            snprintf(label, sizeof(label), "json error recovery #%d has error nodes", bi);
            if (bl > 0)
                ct_check(bt.has_error, label);
            else
                ct_check(bt.has_error || bt.n > 0, "empty input yields a tree");
            CtBuf sb;
            ct_buf_init(&sb);
            ct_tree_write_sexp(&bt, &sb);
            ct_check(sb.data != (char *)0 && sb.len > 0, "malformed tree prints");
            ct_buf_free(&sb);
            ct_tree_free(&bt);
        }
    }
    /* 4. C parse */
    {
        CtTree t;
        ct_tree_init(&t, &gc);
        ct_parse_full(&gc, ST_C_SAMPLE, strlen(ST_C_SAMPLE), &t);
        CtBuf b;
        ct_buf_init(&b);
        ct_tree_write_sexp(&t, &b);
        ct_check(!t.has_error, "c sample parses without errors");
        ct_check(strstr(b.data, "(function_def") != (char *)0, "c function_def node");
        ct_check(strstr(b.data, "(for_stmt") != (char *)0, "c for_stmt node");
        ct_check(strstr(b.data, "(if_stmt") != (char *)0, "c if_stmt node");
        ct_check(strstr(b.data, "(struct_def") != (char *)0, "c struct_def node");
        ct_check(strstr(b.data, "name: (identifier)") != (char *)0, "c name field");
        ct_buf_free(&b);
        ct_tree_free(&t);
        const char *bad_c = "int main( { return 0; }";
        CtTree bt;
        ct_tree_init(&bt, &gc);
        ct_parse_full(&gc, bad_c, strlen(bad_c), &bt);
        ct_check(bt.has_error, "c malformed input has error nodes");
        ct_tree_free(&bt);
    }
    /* 5. queries */
    {
        CtTree t;
        ct_tree_init(&t, &gj);
        ct_parse_full(&gj, ST_JSON_SAMPLE, strlen(ST_JSON_SAMPLE), &t);
        CtQuery q;
        ct_check(ct_query_compile(&q, &gj, "(pair key: (STRING) @key value: (value (NUMBER)) @val)"), "query compiles");
        QResults res;
        q_results_init(&res);
        ct_query_exec(&q, &t, &res);
        int nkeys = 0, nvals = 0;
        int ri, ci;
        for (ri = 0; ri < res.n; ri++) {
            for (ci = 0; ci < res.v[ri].ncaps; ci++) {
                if (strcmp(res.v[ri].caps[ci].name, "key") == 0)
                    nkeys++;
                if (strcmp(res.v[ri].caps[ci].name, "val") == 0)
                    nvals++;
            }
        }
        ct_check(nkeys >= 2, "query matched pair keys");
        ct_check(nvals >= 2, "query matched numeric pair values");
        q_results_free(&res);
        ct_query_free(&q);
        ct_check(ct_query_compile(&q, &gj, "((STRING) @s (#eq? @s \"\\\"ctreesitter\\\"\"))"), "predicate query compiles");
        q_results_init(&res);
        ct_query_exec(&q, &t, &res);
        ct_check(res.n == 1, "predicate #eq? filters to one string");
        q_results_free(&res);
        ct_query_free(&q);
        ct_check(ct_query_compile(&q, &gj, "((STRING) @s (#match? @s \"^\\\"[a-z]+\\\"$\"))"), "match predicate compiles");
        q_results_init(&res);
        ct_query_exec(&q, &t, &res);
        ct_check(res.n >= 1, "predicate #match? finds lowercase string");
        q_results_free(&res);
        ct_query_free(&q);
        ct_check(ct_query_compile(&q, &gj, "[ (NUMBER) (STRING) ] @atom"), "alternation query compiles");
        q_results_init(&res);
        ct_query_exec(&q, &t, &res);
        ct_check(res.n > 0, "alternation matches nodes");
        q_results_free(&res);
        ct_query_free(&q);
        ct_check(!ct_query_compile(&q, &gj, "(nosuchnode)"), "unknown node type rejected");
        ct_query_free(&q);
        ct_check(!ct_query_compile(&q, &gj, "(pair"), "unterminated pattern rejected");
        ct_query_free(&q);
        ct_tree_free(&t);
    }
    /* 6. incremental correctness on both grammars */
    {
        int full_count = 0;
        uint32_t reused = 0;
        ct_check(fuzz_edits(&gj, ST_JSON_SAMPLE, strlen(ST_JSON_SAMPLE), 120, 0xC0FFEEu, &full_count, &reused),
                 "json incremental fuzz equals fresh parse (120 edits)");
        ct_check(reused > 0, "json incremental edits reuse nodes");
        int fc2 = 0;
        uint32_t reused2 = 0;
        ct_check(fuzz_edits(&gc, ST_C_SAMPLE, strlen(ST_C_SAMPLE), 120, 0xBEEF01u, &fc2, &reused2),
                 "c incremental fuzz equals fresh parse (120 edits)");
        ct_check(reused2 > 0, "c incremental edits reuse nodes");
    }
    /* 7. targeted incremental edit: change one number inside a big array */
    {
        CtBuf big;
        ct_buf_init(&big);
        ct_buf_puts(&big, "[");
        int k;
        for (k = 0; k < 200; k++) {
            if (k > 0)
                ct_buf_puts(&big, ",");
            ct_buf_printf(&big, "{\"id\":%d,\"name\":\"item%d\"}", k, k);
        }
        ct_buf_puts(&big, "]");
        CtTree t;
        ct_tree_init(&t, &gj);
        ct_parse_full(&gj, big.data, big.len, &t);
        uint32_t before = t.n;
        const char *needle = "\"id\":150";
        const char *at = strstr(t.src, needle);
        ct_check(at != (const char *)0, "needle exists in array");
        if (at != (const char *)0) {
            size_t pos = (size_t)(at - t.src) + 7;
            CtEditStats st;
            ct_tree_edit(&t, pos, pos + 1, "9", 1, &st);
            ct_check(!st.was_full, "localized number edit does not need a full reparse");
            ct_check(st.reused_nodes > before / 2, "localized edit reuses most nodes");
            CtTree fresh;
            ct_tree_init(&fresh, &gj);
            ct_parse_full(&gj, t.src, t.src_len, &fresh);
            ct_check(trees_equal(&t, &fresh), "targeted incremental parse equals fresh parse");
            ct_tree_free(&fresh);
        }
        ct_tree_free(&t);
        ct_buf_free(&big);
    }
    /* 8. C insertion edit: add a statement inside a function */
    {
        CtTree t;
        ct_tree_init(&t, &gc);
        ct_parse_full(&gc, ST_C_SAMPLE, strlen(ST_C_SAMPLE), &t);
        const char *at = strstr(t.src, "int total = 0;");
        if (at != (const char *)0) {
            size_t pos = (size_t)(at - t.src) + strlen("int total = 0;");
            CtEditStats st;
            const char *ins = "\n  total += 1;";
            ct_tree_edit(&t, pos, pos, ins, strlen(ins), &st);
            ct_check(!st.was_full, "statement insertion reparses locally");
            CtTree fresh;
            ct_tree_init(&fresh, &gc);
            ct_parse_full(&gc, t.src, t.src_len, &fresh);
            ct_check(trees_equal(&t, &fresh), "statement insertion equals fresh parse");
            ct_check(!t.has_error, "statement insertion stays error-free");
            ct_tree_free(&fresh);
        }
        ct_tree_free(&t);
    }
    printf("selftest: %d passed, %d failed\n", st_pass, st_fail);
    return st_fail == 0 ? 0 : 1;
}

/* ---------- main ---------- */

static int cmd_version(void) {
    printf("%s\n", CT_VERSION);
    printf("grammars: json, c\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs(CT_HELP, stdout);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        fputs(CT_HELP, stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0 || strcmp(cmd, "version") == 0)
        return cmd_version();
    if (strcmp(cmd, "parse") == 0)
        return cmd_parse(argc - 2, argv + 2);
    if (strcmp(cmd, "query") == 0)
        return cmd_query(argc - 2, argv + 2);
    if (strcmp(cmd, "highlight") == 0)
        return cmd_highlight(argc - 2, argv + 2);
    if (strcmp(cmd, "symbols") == 0)
        return cmd_symbols(argc - 2, argv + 2);
    if (strcmp(cmd, "reparse") == 0)
        return cmd_reparse(argc - 2, argv + 2);
    if (strcmp(cmd, "check-grammar") == 0)
        return cmd_check_grammar(argc - 2, argv + 2);
    if (strcmp(cmd, "grammars") == 0)
        return cmd_grammars(argc - 2, argv + 2);
    if (strcmp(cmd, "bench") == 0)
        return cmd_bench(argc - 2, argv + 2);
    if (strcmp(cmd, "selftest") == 0 || strcmp(cmd, "--selftest") == 0)
        return cmd_selftest(argc - 2, argv + 2);
    fprintf(stderr, "ctreesitter: unknown command '%s' (see --help)\n", cmd);
    return 2;
}
