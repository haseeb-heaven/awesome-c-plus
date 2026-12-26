/* cbison — yacc/bison-compatible LALR(1) parser generator for Modern C+.
 *
 * Reads a yacc-style grammar, builds the LALR(1) automaton (LR(0) states with
 * propagated lookaheads), resolves conflicts with precedence and associativity,
 * reports the rest, and emits a C+ parser plus an optional header.
 *
 * Usage: cbison [options] grammar.y   (see --help) */
#include "cbison_gen.hp"

#define CB_VERSION "1.0.0"

static char *cb_read_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (fp == nullptr)
        return nullptr;
    size_t cap = 8192u;
    size_t len = 0u;
    char *buf = (char *)cb_xmalloc(cap);
    for (;;) {
        if (len + 1u >= cap) {
            cap *= 2u;
            char *nb = (char *)cb_xrealloc(buf, cap);
            buf = nb;
        }
        size_t got = fread(buf + len, 1u, cap - len - 1u, fp);
        len += got;
        if (got == 0u)
            break;
    }
    buf[len] = '\0';
    fclose(fp);
    if (out_len != nullptr)
        *out_len = len;
    return buf;
}

static int cb_write_file(const char *path, const char *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    if (fp == nullptr)
        return -1;
    size_t wrote = fwrite(data, 1u, len, fp);
    int bad = ferror(fp) || wrote != len;
    fclose(fp);
    return bad ? -1 : 0;
}

static void cb_make_default_out(const char *spec, CbBuf *out) {
    const char *base = spec;
    for (const char *p = spec; *p != '\0'; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    const char *dot = strrchr(base, '.');
    size_t n = dot != nullptr && dot != base ? (size_t)(dot - base) : strlen(base);
    out->addn(base, n);
    out->add(".cp");
}

static void cb_print_usage(FILE *fp) {
    fprintf(fp,
            "usage: cbison [options] <grammar.y>\n"
            "\n"
            "cbison %s — yacc/bison-style LALR(1) parser generator for Modern C+.\n"
            "Reads a grammar with %%token / %%left / %%right / %%nonassoc / %%prec and\n"
            "semantic actions ($$, $n), builds the LALR(1) tables, reports conflicts\n"
            "and emits a C+ parser with a classic yylex/yyparse interface.\n"
            "\n"
            "options:\n"
            "  -o, --output FILE     write the generated C+ parser (default: <grammar>.cp)\n"
            "      --header FILE     also write a C+ header with token codes and the API\n"
            "      --dump-states     print the LALR(1) states with lookaheads\n"
            "      --dump-tables     print the parse tables as C arrays\n"
            "      --report FILE     write a human-readable grammar report\n"
            "      --stats           print grammar statistics\n"
            "      --check           validate the grammar only; write no files\n"
            "      --quiet           suppress the progress line\n"
            "      --selftest        run the built-in self tests\n"
            "  -h, --help            show this help\n"
            "  -V, --version         show the version\n",
            CB_VERSION);
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

typedef struct CbSelfCtx {
    int passed;
    int failed;
} CbSelfCtx;

static void cb_self_check(CbSelfCtx *ctx, int cond, const char *what) {
    if (cond) {
        ctx->passed++;
    } else {
        ctx->failed++;
        printf("FAIL %s\n", what);
    }
}

static void cb_self_eq(CbSelfCtx *ctx, int actual, int expected, const char *what) {
    if (actual == expected) {
        ctx->passed++;
    } else {
        ctx->failed++;
        printf("FAIL %s (got %d, want %d)\n", what, actual, expected);
    }
}

/* Parses + builds tables for a grammar literal. Returns 0 on success. */
static int cb_self_build(const char *text, CbGrammar *g, CbTables *t) {
    cb_grammar_init(g, "selftest.y");
    int rc = cb_parse_grammar(g, text, "selftest.y");
    if (rc < 0)
        return rc;
    memset(t, 0, sizeof(CbTables));
    t->g = g;
    cb_build_tables(t);
    return 0;
}

static void cb_selftest(CbSelfCtx *ctx) {
    CbGrammar g;
    CbTables t;
    const char *amb =
        "%token NUM\n"
        "%%\n"
        "expr: expr '+' expr | expr '*' expr | NUM ;\n";
    if (cb_self_build(amb, &g, &t) == 0) {
        cb_self_eq(ctx, t.unresolved_sr, 4, "ambiguous expr grammar has 4 shift/reduce conflicts");
        cb_self_eq(ctx, t.resolved_sr, 0, "ambiguous expr grammar resolves none");
        cb_self_eq(ctx, t.nstates, 7, "ambiguous expr grammar has 7 states");
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "ambiguous expr grammar parses");
    }
    cb_grammar_free(&g);

    const char *prec =
        "%token NUM\n"
        "%left '+'\n"
        "%left '*'\n"
        "%%\n"
        "expr: expr '+' expr | expr '*' expr | NUM ;\n";
    if (cb_self_build(prec, &g, &t) == 0) {
        cb_self_eq(ctx, t.unresolved_sr, 0, "%left/+ and %left/* resolve every conflict");
        cb_self_eq(ctx, t.resolved_sr, 4, "four shift/reduce conflicts resolved by precedence");
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "precedence grammar parses");
    }
    cb_grammar_free(&g);

    const char *nonassoc =
        "%token NUM\n"
        "%nonassoc '<'\n"
        "%%\n"
        "e: e '<' e | NUM ;\n";
    if (cb_self_build(nonassoc, &g, &t) == 0) {
        cb_self_eq(ctx, t.unresolved_sr, 0, "%nonassoc resolves the conflict");
        cb_self_eq(ctx, t.resolved_sr, 1, "one conflict resolved by %nonassoc");
        cb_self_check(ctx, t.nconf == 1 && t.conflicts[0].resolution == 3,
                      "%nonassoc resolves to an error action");
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "nonassoc grammar parses");
    }
    cb_grammar_free(&g);

    const char *dangling =
        "%token IF THEN ELSE X\n"
        "%%\n"
        "stmt: IF stmt | IF stmt ELSE stmt | X ;\n";
    if (cb_self_build(dangling, &g, &t) == 0) {
        cb_self_eq(ctx, t.unresolved_sr, 1, "dangling else has 1 shift/reduce conflict");
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "dangling else grammar parses");
    }
    cb_grammar_free(&g);

    const char *rr =
        "%%\n"
        "a: x | y ;\n"
        "x: 'a' ;\n"
        "y: 'a' ;\n";
    if (cb_self_build(rr, &g, &t) == 0) {
        cb_self_eq(ctx, t.unresolved_rr, 1, "duplicate rules give 1 reduce/reduce conflict");
        cb_self_eq(ctx, t.unresolved_sr, 0, "reduce/reduce grammar has no shift/reduce conflicts");
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "reduce/reduce grammar parses");
    }
    cb_grammar_free(&g);

    const char *lr1 =
        "%token ID\n"
        "%%\n"
        "s: l '=' r | r ;\n"
        "l: '*' r | ID ;\n"
        "r: l ;\n";
    if (cb_self_build(lr1, &g, &t) == 0) {
        cb_self_eq(ctx, t.unresolved_sr, 0, "LALR(1) grammar that is not SLR(1) has no conflicts");
        cb_self_eq(ctx, t.unresolved_rr, 0, "LALR(1) grammar that is not SLR(1) has no reduce/reduce conflicts");
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "LR(1)-not-SLR grammar parses");
    }
    cb_grammar_free(&g);

    const char *chain =
        "%%\n"
        "s: 'a' 'b' ;\n";
    if (cb_self_build(chain, &g, &t) == 0) {
        cb_self_eq(ctx, t.nstates, 4, "two-symbol chain grammar has 4 states");
        cb_self_eq(ctx, t.unresolved_sr + t.unresolved_rr, 0, "two-symbol chain grammar is conflict free");
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "chain grammar parses");
    }
    cb_grammar_free(&g);

    const char *mid =
        "%%\n"
        "s: 'a' { $$ = 7; } 'b' { $$ = $2 + $3; } ;\n";
    if (cb_self_build(mid, &g, &t) == 0) {
        cb_self_eq(ctx, g.nrules, 3, "mid-rule action adds one synthetic rule");
        cb_self_eq(ctx, g.rules[1].rlen, 3, "mid-rule symbol is inserted into the outer rhs");
        cb_self_eq(ctx, g.rules[2].mid_offset, 1, "mid-rule rule remembers its outer offset");
        cb_self_eq(ctx, t.unresolved_sr + t.unresolved_rr, 0, "mid-rule grammar is conflict free");
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "mid-rule grammar parses");
    }
    cb_grammar_free(&g);

    /* error cases */
    const char *bad[8];
    const char *badname[8];
    bad[0] = "s: 'a' ;\n";
    badname[0] = "missing %% separator is rejected";
    bad[1] = "%%\ns: missing ;\n";
    badname[1] = "undefined symbol is rejected";
    bad[2] = "%token A\n%token A\n%%\ns: A ;\n";
    badname[2] = "duplicate %token is rejected";
    bad[3] = "%%\ns: 'a' %prec NOPE ;\n";
    badname[3] = "unknown %prec token is rejected";
    bad[4] = "%%\ns: 'a' { $$ = $2; } ;\n";
    badname[4] = "out-of-range $n is rejected";
    bad[5] = "%%\ns: 'a' { $$ = 1;\n";
    badname[5] = "unterminated action is rejected";
    bad[6] = "%%\ns: 'a' | \n";
    badname[6] = "unexpected end of file inside a rule is rejected";
    bad[7] = "%%\ns: 'a' { x = @1; } ;\n";
    badname[7] = "location references are rejected";
    for (int i = 0; i < 8; i++) {
        CbGrammar bg;
        cb_grammar_init(&bg, "bad.y");
        int rc = cb_parse_grammar(&bg, bad[i], "bad.y");
        cb_self_check(ctx, rc < 0, badname[i]);
        cb_grammar_free(&bg);
    }

    /* emitter sanity */
    const char *emit_src = "%token NUM\n%%\nexpr: NUM { $$ = $1; } ;\n";
    if (cb_self_build(emit_src, &g, &t) == 0) {
        CbBuf src = CbBuf();
        cb_emit_parser(&src, &g, &t, "selftest.y", CB_VERSION, nullptr);
        const char *s = src.str();
        cb_self_check(ctx, strstr(s, "int yyparse(void)") != nullptr, "emitted parser defines yyparse");
        cb_self_check(ctx, strstr(s, "static const int cfp_action[") != nullptr, "emitted parser carries the action table");
        cb_self_check(ctx, strstr(s, "cfp_vals[cfp_base + 0]") != nullptr, "$1 is rewritten to the stack slot");
        cb_self_check(ctx, strstr(s, "#define NUM 258") != nullptr, "token codes start at 258");
        src.drop();
        cb_tables_free(&t);
    } else {
        cb_self_check(ctx, 0, "emitter grammar parses");
    }
    cb_grammar_free(&g);
}

static int cb_selftest_all(void) {
    CbSelfCtx ctx;
    ctx.passed = 0;
    ctx.failed = 0;
    cb_selftest(&ctx);
    printf("cbison selftest: %d passed, %d failed\n", ctx.passed, ctx.failed);
    return ctx.failed == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* reporting                                                           */
/* ------------------------------------------------------------------ */

static void cb_print_stats(const CbGrammar *g, const CbTables *t) {
    printf("cbison %s\n", CB_VERSION);
    printf("grammar: %s\n", g->fname);
    printf("rules: %d\n", g->nrules - 1);
    printf("terminals: %d\n", g->nterms - 1);
    printf("nonterminals: %d\n", g->nnts - 1);
    printf("states: %d\n", t->nstates);
    printf("action entries: %d\n", t->nstates * g->nterms);
    printf("goto entries: %d\n", t->nstates * g->nnts);
    printf("shift/reduce resolved: %d\n", t->resolved_sr);
    printf("shift/reduce unresolved: %d\n", t->unresolved_sr);
    printf("reduce/reduce unresolved: %d\n", t->unresolved_rr);
    printf("expect: %d\n", g->expect);
    printf("warnings: %d\n", g->nwarnings);
}

int main(int argc, char **argv) {
    const char *spec_path = nullptr;
    const char *out_path = nullptr;
    const char *header_path = nullptr;
    const char *report_path = nullptr;
    int want_stats = 0;
    int want_report = 0;
    int want_dump_states = 0;
    int want_dump_tables = 0;
    int do_check = 0;
    int do_selftest = 0;
    int quiet = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            cb_print_usage(stdout);
            return 0;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("cbison %s\n", CB_VERSION);
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            do_selftest = 1;
        } else if (strcmp(a, "--check") == 0) {
            do_check = 1;
        } else if (strcmp(a, "--stats") == 0) {
            want_stats = 1;
        } else if (strcmp(a, "--dump-states") == 0) {
            want_dump_states = 1;
        } else if (strcmp(a, "--dump-tables") == 0) {
            want_dump_tables = 1;
        } else if (strcmp(a, "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(a, "-o") == 0 || strcmp(a, "--output") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cbison: %s needs a file argument\n", a);
                return 1;
            }
            out_path = argv[++i];
        } else if (strncmp(a, "--output=", 9) == 0) {
            out_path = a + 9;
        } else if (strcmp(a, "--header") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cbison: --header needs a file argument\n");
                return 1;
            }
            header_path = argv[++i];
        } else if (strncmp(a, "--header=", 9) == 0) {
            header_path = a + 9;
        } else if (strcmp(a, "--report") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cbison: --report needs a file argument\n");
                return 1;
            }
            report_path = argv[++i];
            want_report = 1;
        } else if (strncmp(a, "--report=", 9) == 0) {
            report_path = a + 9;
            want_report = 1;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "cbison: unknown option '%s' (try --help)\n", a);
            return 1;
        } else {
            if (spec_path != nullptr) {
                fprintf(stderr, "cbison: more than one grammar file given ('%s' and '%s')\n",
                        spec_path, a);
                return 1;
            }
            spec_path = a;
        }
    }

    if (do_selftest)
        return cb_selftest_all() == 0 ? 0 : 3;
    if (spec_path == nullptr) {
        fprintf(stderr, "cbison: no grammar file given (try --help)\n");
        return 1;
    }

    size_t text_len = 0u;
    char *text = cb_read_file(spec_path, &text_len);
    if (text == nullptr) {
        fprintf(stderr, "cbison: cannot read grammar file '%s'\n", spec_path);
        return 1;
    }

    CbGrammar g;
    cb_grammar_init(&g, spec_path);
    int rc = cb_parse_grammar(&g, text, spec_path);
    free(text);
    if (rc < 0) {
        fprintf(stderr, "cbison: %s:%d: error: %s\n", spec_path, g.err_line, g.err);
        cb_grammar_free(&g);
        return 2;
    }
    if (g.nwarnings > 0)
        fputs(cb_buf_cstr(&g.warnings), stderr);

    CbTables t;
    memset(&t, 0, sizeof(CbTables));
    t.g = &g;
    cb_build_tables(&t);

    if (g.expect >= 0 && t.unresolved_sr != g.expect) {
        fprintf(stderr, "cbison: %s: error: %%expect %d but the grammar has %d shift/reduce conflicts\n",
                spec_path, g.expect, t.unresolved_sr);
        cb_tables_free(&t);
        cb_grammar_free(&g);
        return 2;
    }
    if (g.expect_rr >= 0 && t.unresolved_rr != g.expect_rr) {
        fprintf(stderr, "cbison: %s: error: %%expect-rr %d but the grammar has %d reduce/reduce conflicts\n",
                spec_path, g.expect_rr, t.unresolved_rr);
        cb_tables_free(&t);
        cb_grammar_free(&g);
        return 2;
    }
    if (!quiet && (t.unresolved_sr + t.unresolved_rr) > 0) {
        fprintf(stderr, "cbison: %s: %d shift/reduce conflict%s, %d reduce/reduce conflict%s\n",
                spec_path, t.unresolved_sr, t.unresolved_sr == 1 ? "" : "s",
                t.unresolved_rr, t.unresolved_rr == 1 ? "" : "s");
    }

    if (want_stats)
        cb_print_stats(&g, &t);
    if (want_dump_states) {
        CbBuf out = CbBuf();
        cb_dump_states(&out, &t);
        fputs(out.str(), stdout);
        out.drop();
    }
    if (want_dump_tables) {
        CbBuf out = CbBuf();
        cb_dump_tables(&out, &t);
        fputs(out.str(), stdout);
        out.drop();
    }
    if (want_report) {
        CbBuf out = CbBuf();
        cb_report_text(&out, &g, &t);
        if (cb_write_file(report_path, out.str(), out.size()) != 0) {
            fprintf(stderr, "cbison: cannot write report '%s'\n", report_path);
            out.drop();
            cb_tables_free(&t);
            cb_grammar_free(&g);
            return 3;
        }
        out.drop();
    }

    int noisy = want_stats || want_dump_states || want_dump_tables || want_report;
    FILE *msg = noisy ? stderr : stdout;

    if (do_check) {
        if (!quiet)
            fprintf(msg, "cbison: %s: grammar OK (%d rules, %d states)\n", spec_path,
                    g.nrules - 1, t.nstates);
    } else {
        int failed = 0;
        if (header_path != nullptr && strcmp(header_path, "-") != 0) {
            CbBuf hb = CbBuf();
            cb_emit_header(&hb, &g, &t, spec_path, CB_VERSION, header_path);
            if (cb_write_file(header_path, hb.str(), hb.size()) != 0) {
                fprintf(stderr, "cbison: cannot write header '%s'\n", header_path);
                failed = 1;
            }
            hb.drop();
        }
        if (!failed) {
            CbBuf pb = CbBuf();
            cb_emit_parser(&pb, &g, &t, spec_path, CB_VERSION, header_path);
            if (out_path != nullptr && strcmp(out_path, "-") == 0) {
                size_t wrote = fwrite(pb.str(), 1u, pb.size(), stdout);
                if (wrote != pb.size())
                    failed = 1;
                msg = stderr;
            } else {
                CbBuf defout = CbBuf();
                const char *target = out_path;
                if (target == nullptr) {
                    cb_make_default_out(spec_path, &defout);
                    target = defout.str();
                }
                if (cb_write_file(target, pb.str(), pb.size()) != 0) {
                    fprintf(stderr, "cbison: cannot write '%s'\n", target);
                    failed = 1;
                } else if (!quiet) {
                    fprintf(msg, "cbison: generated %s (%d rules, %d states, %d conflicts)\n",
                            target, g.nrules - 1, t.nstates, t.unresolved_sr + t.unresolved_rr);
                }
                defout.drop();
            }
            pb.drop();
        }
        if (failed) {
            cb_tables_free(&t);
            cb_grammar_free(&g);
            return 3;
        }
    }

    cb_tables_free(&t);
    cb_grammar_free(&g);
    return 0;
}
