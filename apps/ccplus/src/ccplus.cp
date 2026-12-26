/* ccplus — a C11/C17 compiler frontend written in Modern C+.
 *
 * Pipeline: preprocess -> lex -> parse -> semantic analysis / type check ->
 * diagnostics and structured output (AST dump, typed JSON, normalized C,
 * typed IR, symbol table, statistics).
 */
#include "cc_emit.hp"
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Options                                                             */
/* ------------------------------------------------------------------ */

typedef struct Options {
    int opt_preprocess;
    int opt_tokens;
    int opt_dump_ast;
    int opt_json;
    int opt_ir;
    int opt_c;
    int opt_symbols;
    int opt_stats;
    int opt_verbose;
    int opt_diag_jsonl;
    int color; /* 0 auto, 1 always, 2 never */
    const char *out_path;
    int n_files;
    char **files;
    int n_macro_ops;
    const char *macro_ops[256];
} Options;

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static void print_version(FILE *out) {
    fprintf(out, "ccplus %s\n", CC_VERSION);
    fprintf(out, "C11/C17 compiler frontend written in Modern C+ (C+ %s build)\n", "0.3.3-alpha");
    fprintf(out, "features: preprocessor, lexer, parser, type checker, diagnostics, JSON/IR/C emitters\n");
}

static void print_help(FILE *out) {
    fputs("ccplus " CC_VERSION " — C11/C17 compiler frontend in C+\n"
          "\n"
          "Usage: ccplus [OPTIONS] FILE...\n"
          "\n"
          "Input:\n"
          "  FILE                  C source file to check ('-' reads standard input)\n"
          "  -I DIR                add a directory to the #include search path\n"
          "  -D NAME[=VALUE]       define a preprocessor macro\n"
          "  -U NAME               undefine a preprocessor macro\n"
          "\n"
          "Analysis:\n"
          "  (default)             preprocess, parse and type-check; report diagnostics\n"
          "  -E, --preprocess      print the preprocessed translation unit and stop\n"
          "  --tokens              dump the preprocessed token stream and stop\n"
          "  --dump-ast            print the type-annotated AST as an indented tree\n"
          "  --emit-json           print the typed AST as JSON\n"
          "  --emit-ir             print a typed S-expression IR\n"
          "  --emit-c              regenerate normalized C from the AST\n"
          "  --symbols             print the symbol table\n"
          "  --stats               print source, token, AST and timing statistics\n"
          "  -o FILE               write the primary output to FILE instead of stdout\n"
          "\n"
          "Diagnostics:\n"
          "  -Werror, --werror     treat warnings as errors\n"
          "  -w, --no-warnings     suppress warnings\n"
          "  --max-errors=N        report at most N errors (default 20)\n"
          "  --diagnostics-json    print diagnostics as JSON lines\n"
          "  --color=WHEN          colorize output: auto, always, never\n"
          "  --verbose             print a summary line per file even when clean\n"
          "\n"
          "Headers:\n"
          "  --no-builtin-headers  do not use the built-in libc declaration headers\n"
          "\n"
          "Other:\n"
          "  --version             print version information\n"
          "  --help                print this help\n"
          "  --selftest            run the built-in self tests\n"
          "\n"
          "Exit status: 0 clean, 1 diagnostics reported errors, 2 usage or I/O error.\n",
          out);
}

/* ------------------------------------------------------------------ */
/* State reset (used between self-test cases)                          */
/* ------------------------------------------------------------------ */

static void reset_analysis_state(void) {
    g_diag_count = 0;
    g_error_count = 0;
    g_warn_count = 0;
    g_suppressed = 0;
    g_node_count = 0;
    g_record_count = 0;
    g_type_count = 17;
    g_macro_count = 0;
    g_hset_count = 0;
    g_include_count = 0;
    g_macro_expansions = 0;
    g_pp_depth = 0;
    g_once_count = 0;
    g_source_count = 0;
    g_sym_count = 0;
    g_scope_depth = 0;
    g_sym_log_count = 0;
    g_label_count = 0;
    g_var_count = 0;
    g_func_count = 0;
    g_typedef_count = 0;
    g_claimed_count = 0;
    g_ck.cur_ret = TY_VOID;
    g_ck.loop_depth = 0;
    g_ck.switch_depth = 0;
}

/* ------------------------------------------------------------------ */
/* Output capture via a temporary stream                               */
/* ------------------------------------------------------------------ */

typedef struct Capture {
    FILE *fp;
} Capture;

static FILE *capture_begin(void) {
    return tmpfile();
}

static char *capture_end(FILE *fp) {
    long size;
    char *buf;
    size_t got;
    fflush(fp);
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return cc_strdup("");
    }
    size = ftell(fp);
    if (size < 0)
        size = 0;
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return cc_strdup("");
    }
    buf = (char *)cc_alloc((size_t)size + 1);
    got = fread(buf, 1, (size_t)size, fp);
    buf[got] = '\0';
    fclose(fp);
    return buf;
}

/* ------------------------------------------------------------------ */
/* Self tests                                                          */
/* ------------------------------------------------------------------ */

typedef struct SelfCase {
    const char *name;
    const char *src;
    int want_errors;
    const char *want_err;
    const char *want_pp;
    const char *want_ast;
} SelfCase;

static const SelfCase g_self_cases[] = {
    {"arithmetic_precedence", "int main(void) { return 2 + 3 * 4 - (1 << 2); }\n", 0, (const char *)0,
     (const char *)0, "binary -"},
    {"macro_function", "#define SQ(x) ((x) * (x))\nint f(int y) { return SQ(y + 1); }\n", 0, (const char *)0,
     "((y+1)*(y+1))", "function f"},
    {"macro_stringize_paste",
     "#define S(x) #x\n#define CAT(a, b) a ## b\nint CAT(foo, bar) = 1;\nconst char *n = S(hello);\n", 0,
     (const char *)0, "foobar", "variable foobar"},
    {"conditional_if", "#if 2 > 3\n#error wrong branch\n#elif 1 + 1 == 2\nint ok;\n#else\nint bad;\n#endif\n", 0,
     (const char *)0, "int ok", (const char *)0},
    {"undeclared_identifier", "int main(void) { return missing_var; }\n", 1, "undeclared identifier",
     (const char *)0, (const char *)0},
    {"assignment_type_mismatch", "int main(void) { char *p = 0; int x = p; return x; }\n", 1, "incompatible",
     (const char *)0, (const char *)0},
    {"call_too_few_arguments", "int g(int a, int b);\nint main(void) { return g(1); }\n", 1, "too few arguments",
     (const char *)0, (const char *)0},
    {"break_outside_loop", "int main(void) { break; return 0; }\n", 1, "not in loop", (const char *)0,
     (const char *)0},
    {"duplicate_case_value",
     "int f(int x) { switch (x) { case 1: return 1; case 1: return 2; } return 0; }\n", 1, "duplicate case value",
     (const char *)0, (const char *)0},
    {"assign_to_const", "int main(void) { const int x = 1; x = 2; return x; }\n", 1, "const", (const char *)0,
     (const char *)0},
    {"unknown_struct_member", "struct Pt { int x; };\nint f(struct Pt p) { return p.y; }\n", 1, "no member named",
     (const char *)0, (const char *)0},
    {"struct_and_pointer_members",
     "struct Node { int value; struct Node *next; };\nint f(struct Node *n) { return n->next->value; }\n", 0,
     (const char *)0, (const char *)0, "member ->next"},
    {"sizeof_array_element", "int a[4];\nint main(void) { return (int)(sizeof(a) / sizeof(a[0])); }\n", 0,
     (const char *)0, (const char *)0, "sizeof_expr"},
    {"typedef_function_pointer",
     "typedef int (*Cmp)(const void *, const void *);\nint cmp(const void *a, const void *b) { return 0; }\n"
     "int f(void) { Cmp c = cmp; return c(0, 0); }\n",
     0, (const char *)0, (const char *)0, "typedef Cmp"},
    {"enum_constants", "enum Color { RED, GREEN = 5, BLUE };\nint main(void) { return BLUE; }\n", 0,
     (const char *)0, (const char *)0, (const char *)0},
    {"static_assert_failure", "_Static_assert(1 + 1 == 3, \"math is broken\");\nint x;\n", 1,
     "static assertion failed", (const char *)0, (const char *)0},
    {"unterminated_string", "const char *s = \"abc;\n", 2, "unterminated string literal", (const char *)0,
     (const char *)0},
    {"missing_include", "#include \"no_such_header_xyz.h\"\nint x;\n", 1, "cannot open include file",
     (const char *)0, (const char *)0},
    {"macro_wrong_arity", "#define ADD(a, b) ((a) + (b))\nint x = ADD(1, 2, 3);\n", 1, "requires 2 argument",
     (const char *)0, (const char *)0},
    {"goto_undefined_label", "int main(void) { goto nowhere; return 0; }\n", 1, "undeclared label",
     (const char *)0, (const char *)0},
    {"variadic_macro", "#define LOG(fmt, ...) log(fmt, __VA_ARGS__)\nvoid log(const char *f, ...);\n"
                       "int main(void) { LOG(\"%d\", 3); return 0; }\n",
     0, (const char *)0, "log(\"%d\",3)", (const char *)0},
};

static int self_case_run(SelfCase *c, int index) {
    char vpath[128];
    TokVec toks;
    int unit;
    int fails = 0;
    StrBuf why;
    int i;
    double t0;
    double t1;

    reset_analysis_state();
    snprintf(vpath, sizeof(vpath), "<selftest>/%s.c", c->name);
    tokvec_init(&toks);
    t0 = now_ms();
    pp_preprocess_file(vpath, c->src, (int)strlen(c->src), &toks);
    unit = parse_tokens(&toks);
    ck_unit(unit);
    t1 = now_ms();
    why.init();

    if (g_error_count != c->want_errors) {
        why.append(cc_fmt("errors=%d (want %d) ", g_error_count, c->want_errors));
        fails++;
    }
    if (c->want_err != (const char *)0) {
        int found = 0;
        for (i = 0; i < g_diag_count; i++) {
            if (strstr(g_diags[i].msg, c->want_err) != (char *)0)
                found = 1;
        }
        if (!found) {
            why.append(cc_fmt("missing diagnostic '%s' ", c->want_err));
            fails++;
        }
    }
    if (c->want_pp != (const char *)0) {
        StrBuf sb;
        sb.init();
        pp_emit_text(&toks, &sb);
        if (strstr(sb.cstr(), c->want_pp) == (char *)0) {
            why.append(cc_fmt("preprocessed text lacks '%s' ", c->want_pp));
            fails++;
        }
        sb.free_all();
    }
    if (c->want_ast != (const char *)0) {
        FILE *fp = capture_begin();
        char *txt;
        dump_node(fp, unit, 0);
        txt = capture_end(fp);
        if (strstr(txt, c->want_ast) == (char *)0) {
            why.append(cc_fmt("ast lacks '%s' ", c->want_ast));
            fails++;
        }
    }
    if (c->want_errors == 0 && g_warn_count > 0 && fails == 0) {
        why.append(cc_fmt("unexpected warnings=%d ", g_warn_count));
        fails++;
    }
    printf("%s %-30s (%5.2f ms)%s%s\n", fails == 0 ? "PASS" : "FAIL", c->name, t1 - t0,
           fails == 0 ? "" : " — ", fails == 0 ? "" : why.cstr());
    why.free_all();
    (void)index;
    return fails;
}

static int run_selftest(void) {
    int n = (int)(sizeof(g_self_cases) / sizeof(g_self_cases[0]));
    int passed = 0;
    int failed = 0;
    int i;
    printf("ccplus %s selftest (%d cases)\n", CC_VERSION, n);
    for (i = 0; i < n; i++) {
        int f = self_case_run((SelfCase *)&g_self_cases[i], i);
        if (f == 0)
            passed++;
        else
            failed++;
    }
    printf("%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* Per-file pipeline                                                   */
/* ------------------------------------------------------------------ */

typedef struct FileStats {
    int lines;
    int tokens;
    int nodes;
    int types;
    int records;
    double ms;
} FileStats;

static void print_tokens(FILE *out, TokVec *toks) {
    int i;
    const char *kinds[] = {"eof", "ident", "number", "string", "char", "punct", "newline", "other"};
    for (i = 0; i < toks->n; i++) {
        CcTok *t = &toks->items[i];
        if (t->kind == TK_EOF || t->kind == TK_NEWLINE)
            continue;
        fprintf(out, "%4d:%-3d %-6s %s\n", t->line, t->col, kinds[t->kind], t->text);
    }
}

static void print_stats(FILE *out, const char *path, FileStats *st, TokVec *toks) {
    double ms = st->ms < 0.001 ? 0.001 : st->ms;
    fprintf(out, "ccplus statistics\n");
    fprintf(out, "  input               %s\n", path);
    fprintf(out, "  source lines        %d\n", st->lines);
    fprintf(out, "  preprocessed tokens %d\n", st->tokens);
    fprintf(out, "  macro expansions    %lld\n", g_macro_expansions);
    fprintf(out, "  include files       %lld\n", g_include_count);
    fprintf(out, "  ast nodes           %d\n", g_node_count);
    fprintf(out, "  types created       %d\n", g_type_count);
    fprintf(out, "  records             %d\n", g_record_count);
    fprintf(out, "  functions           %d\n", g_func_count);
    fprintf(out, "  variables           %d\n", g_var_count);
    fprintf(out, "  typedefs            %d\n", g_typedef_count);
    fprintf(out, "  diagnostics         %d (%d errors, %d warnings)\n", g_diag_count + g_suppressed, g_error_count,
            g_warn_count);
    fprintf(out, "  elapsed             %.3f ms\n", st->ms);
    fprintf(out, "  throughput          %.0f lines/s, %.0f tokens/s\n", (double)st->lines * 1000.0 / ms,
            (double)st->tokens * 1000.0 / ms);
    (void)toks;
}

static int color_enabled(Options *o) {
    if (o->color == 1)
        return 1;
    if (o->color == 2)
        return 0;
    return isatty(fileno(stderr)) ? 1 : 0;
}

static int process_file(const char *path, Options *o) {
    char *src;
    int len = 0;
    int status = 0;
    TokVec toks;
    int unit = -1;
    FILE *out = stdout;
    FileStats st;
    double t0, t1;
    int i;

    diag_reset();
    g_include_count = 0;
    g_macro_expansions = 0;
    g_pp_depth = 0;

    for (i = 0; i < o->n_macro_ops; i++) {
        const char *op = o->macro_ops[i];
        if (op[0] == 'U') {
            macro_undef(op + 2);
        } else {
            char *eq;
            char *name = cc_strdup(op + 2);
            eq = strchr(name, '=');
            if (eq != (char *)0) {
                *eq = '\0';
                macro_define_simple(name, eq + 1, "<command line>");
            } else {
                macro_define_simple(name, "1", "<command line>");
            }
        }
    }

    if (strcmp(path, "-") == 0) {
        StrBuf sb;
        char buf[4096];
        size_t got;
        sb.init();
        while ((got = fread(buf, 1, sizeof(buf), stdin)) > 0)
            sb.append_n(buf, (int)got);
        src = cc_strdup(sb.cstr());
        len = sb.size();
        path = "<stdin>";
        sb.free_all();
    } else {
        src = pp_read_file(path, &len);
    }
    if (src == (char *)0) {
        fprintf(stderr, "ccplus: error: cannot open '%s'\n", path);
        return 2;
    }
    source_register(path, src, len);

    if (o->out_path != (const char *)0) {
        out = fopen(o->out_path, "wb");
        if (out == (FILE *)0) {
            fprintf(stderr, "ccplus: error: cannot write '%s'\n", o->out_path);
            return 2;
        }
    }

    t0 = now_ms();
    tokvec_init(&toks);
    pp_preprocess_file(path, src, len, &toks);

    st.lines = 1;
    for (i = 0; i < len; i++) {
        if (src[i] == '\n')
            st.lines++;
    }

    if (o->opt_preprocess) {
        StrBuf sb;
        sb.init();
        pp_emit_text(&toks, &sb);
        fputs(sb.cstr(), out);
        sb.free_all();
        t1 = now_ms();
    } else if (o->opt_tokens) {
        print_tokens(out, &toks);
        t1 = now_ms();
    } else {
        unit = parse_tokens(&toks);
        if (!diag_limit_hit())
            ck_unit(unit);
        t1 = now_ms();
        if (o->opt_dump_ast)
            dump_node(out, unit, 0);
        if (o->opt_json)
            emit_json(out, path, unit);
        if (o->opt_ir)
            emit_ir(out, path, unit);
        if (o->opt_c)
            emit_c(out, unit);
        if (o->opt_symbols)
            emit_symbols(out);
    }

    st.tokens = toks.n;
    st.nodes = g_node_count;
    st.types = g_type_count;
    st.records = g_record_count;
    st.ms = t1 - t0;

    if (o->opt_stats && !o->opt_json)
        print_stats(out, path, &st, &toks);

    if (o->opt_diag_jsonl) {
        diag_print_jsonl(stdout);
    } else if (o->opt_json) {
        /* diagnostics are embedded in the JSON document */
    } else {
        diag_print_all(stderr, color_enabled(o));
        if (o->opt_verbose || g_error_count > 0) {
            if (g_error_count > 0)
                diag_summary(stderr);
        }
        if (o->opt_verbose && g_error_count == 0)
            fprintf(stdout, "ccplus: %s: %d functions, %d variables, %d typedefs, 0 errors, %d warnings\n", path,
                    g_func_count, g_var_count, g_typedef_count, g_warn_count);
    }

    status = g_error_count > 0 ? 1 : 0;
    if (out != stdout)
        fclose(out);
    return status;
}

/* ------------------------------------------------------------------ */
/* Argument parsing                                                    */
/* ------------------------------------------------------------------ */

static int parse_args(int argc, char **argv, Options *o) {
    int i;
    int show_help = 0;
    int show_version = 0;
    int show_selftest = 0;
    o->opt_preprocess = 0;
    o->opt_tokens = 0;
    o->opt_dump_ast = 0;
    o->opt_json = 0;
    o->opt_ir = 0;
    o->opt_c = 0;
    o->opt_symbols = 0;
    o->opt_stats = 0;
    o->opt_verbose = 0;
    o->opt_diag_jsonl = 0;
    o->color = 0;
    o->out_path = (const char *)0;
    o->n_files = 0;
    o->n_macro_ops = 0;
    o->files = (char **)cc_alloc((size_t)(argc + 1) * sizeof(char *));

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (cc_streq(a, "--help") || cc_streq(a, "-h")) {
            show_help = 1;
        } else if (cc_streq(a, "--version") || cc_streq(a, "-V")) {
            show_version = 1;
        } else if (cc_streq(a, "--selftest")) {
            show_selftest = 1;
        } else if (cc_streq(a, "-E") || cc_streq(a, "--preprocess")) {
            o->opt_preprocess = 1;
        } else if (cc_streq(a, "--tokens")) {
            o->opt_tokens = 1;
        } else if (cc_streq(a, "--dump-ast")) {
            o->opt_dump_ast = 1;
        } else if (cc_streq(a, "--emit-json") || cc_streq(a, "--ast-json")) {
            o->opt_json = 1;
        } else if (cc_streq(a, "--emit-ir")) {
            o->opt_ir = 1;
        } else if (cc_streq(a, "--emit-c")) {
            o->opt_c = 1;
        } else if (cc_streq(a, "--symbols")) {
            o->opt_symbols = 1;
        } else if (cc_streq(a, "--stats")) {
            o->opt_stats = 1;
        } else if (cc_streq(a, "--verbose") || cc_streq(a, "-v")) {
            o->opt_verbose = 1;
        } else if (cc_streq(a, "--diagnostics-json")) {
            o->opt_diag_jsonl = 1;
        } else if (cc_streq(a, "-Werror") || cc_streq(a, "--werror")) {
            g_werror = 1;
        } else if (cc_streq(a, "-w") || cc_streq(a, "--no-warnings")) {
            g_warnings_on = 0;
        } else if (cc_streq(a, "-Wall")) {
            g_warnings_on = 1;
        } else if (cc_streq(a, "--no-builtin-headers") || cc_streq(a, "-nostdinc")) {
            g_use_builtin_headers = 0;
        } else if (strncmp(a, "--max-errors=", 13) == 0) {
            g_max_errors = atoi(a + 13);
            if (g_max_errors <= 0)
                g_max_errors = 1;
        } else if (strncmp(a, "--color=", 8) == 0) {
            if (cc_streq(a + 8, "always"))
                o->color = 1;
            else if (cc_streq(a + 8, "never"))
                o->color = 2;
            else
                o->color = 0;
        } else if (cc_streq(a, "-o")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ccplus: error: option '-o' requires an argument\n");
                return 2;
            }
            o->out_path = argv[++i];
        } else if (strncmp(a, "-o", 2) == 0 && a[2] != '\0') {
            o->out_path = a + 2;
        } else if (cc_streq(a, "-I")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ccplus: error: option '-I' requires an argument\n");
                return 2;
            }
            pp_add_include_dir(argv[++i]);
        } else if (strncmp(a, "-I", 2) == 0 && a[2] != '\0') {
            pp_add_include_dir(a + 2);
        } else if (cc_streq(a, "-D")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ccplus: error: option '-D' requires an argument\n");
                return 2;
            }
            if (o->n_macro_ops < 256)
                o->macro_ops[o->n_macro_ops++] = cc_fmt("D %s", argv[++i]);
        } else if (strncmp(a, "-D", 2) == 0 && a[2] != '\0') {
            if (o->n_macro_ops < 256)
                o->macro_ops[o->n_macro_ops++] = cc_fmt("D %s", a + 2);
        } else if (cc_streq(a, "-U")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ccplus: error: option '-U' requires an argument\n");
                return 2;
            }
            if (o->n_macro_ops < 256)
                o->macro_ops[o->n_macro_ops++] = cc_fmt("U %s", argv[++i]);
        } else if (strncmp(a, "-U", 2) == 0 && a[2] != '\0') {
            if (o->n_macro_ops < 256)
                o->macro_ops[o->n_macro_ops++] = cc_fmt("U %s", a + 2);
        } else if (cc_streq(a, "--")) {
            i++;
            for (; i < argc; i++)
                o->files[o->n_files++] = argv[i];
            break;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "ccplus: error: unknown option '%s' (try --help)\n", a);
            return 2;
        } else {
            o->files[o->n_files++] = argv[i];
        }
    }

    if (show_help) {
        print_help(stdout);
        return 3;
    }
    if (show_version) {
        print_version(stdout);
        return 3;
    }
    if (show_selftest) {
        return 3 + run_selftest(); /* 3 = handled */
    }
    return 0;
}

static void builtin_macros_init(void) {
    macro_define_simple("__CCPLUS__", "1", "<builtin>");
    macro_define_simple("__STDC__", "1", "<builtin>");
    macro_define_simple("__STDC_VERSION__", "201710L", "<builtin>");
    macro_define_simple("__STDC_HOSTED__", "1", "<builtin>");
    macro_define_simple("__x86_64__", "1", "<builtin>");
    macro_define_simple("__LP64__", "1", "<builtin>");
    macro_define_simple("__unix__", "1", "<builtin>");
}

int main(int argc, char **argv) {
    Options o;
    int rc;
    int i;
    int status = 0;

    ty_init();
    builtin_macros_init();
    rc = parse_args(argc, argv, &o);
    if (rc == 3)
        return 0;
    if (rc >= 4)
        return rc - 3;
    if (rc != 0)
        return rc;
    if (o.n_files == 0) {
        fprintf(stderr, "ccplus: error: no input files (try --help)\n");
        return 2;
    }
    for (i = 0; i < o.n_files; i++) {
        int r = process_file(o.files[i], &o);
        if (r == 2)
            return 2;
        if (r != 0)
            status = 1;
    }
    return status;
}
