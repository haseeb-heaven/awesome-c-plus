/*
 * cshell-parser — CLI driver and built-in self tests.
 *
 * The lexer, grammar, AST, JSON/S-expression/pretty emitters all live in the
 * headers next to this file (cshell.hp); this program is a thin front end that
 * reads a script, runs the library and prints the requested representation.
 */
#include "cshell.hp"

static const char *g_prog = "cshell-parser";
static const char *g_file = "<stdin>";

static char *read_all(ShellArena *mem, FILE *fp, int *out_len) {
    int cap = 65536;
    int n = 0;
    char *rdbuf = (char *)mem->alloc((size_t)cap);
    while (1) {
        if (n == cap) {
            int nc = cap * 2;
            char *rdnb = (char *)mem->alloc((size_t)nc);
            memcpy(rdnb, rdbuf, (size_t)n);
            rdbuf = rdnb;
            cap = nc;
        }
        size_t got = fread(rdbuf + n, 1, (size_t)(cap - n), fp);
        if (got == 0) break;
        n += (int)got;
    }
    *out_len = n;
    return rdbuf;
}

static void print_syntax_error(void) {
    fprintf(stderr, "%s:%d:%d: SyntaxError: %s\n", g_file, g_err.line, g_err.col, g_err.msg);
}

static void usage(FILE *out) {
    fprintf(out,
        "cshell-parser %s - POSIX shell lexer, parser, AST and pretty-printer (C+)\n"
        "\n"
        "usage: cshell-parser [options] [file.sh | -]\n"
        "  --json      emit the AST as JSON (default)\n"
        "  --sexp      emit the AST as an S-expression\n"
        "  --tokens    print the token stream (line:col KIND text)\n"
        "  --pretty    pretty-print the parsed script in canonical shell syntax\n"
        "  --stats     print token/node counts, tree depth and byte size\n"
        "  --check     parse only: quiet on success, diagnostic on failure\n"
        "  --bench N   parse the input N times in-process and print timings\n"
        "  --selftest  run the built-in self tests\n"
        "  -e CODE     parse CODE instead of a file\n"
        "  -h --help   show this help\n"
        "  --version   print the version\n"
        "\n"
        "With no file (or '-'), the script is read from stdin.\n"
        "Exit codes: 0 ok, 1 syntax error, 2 usage or I/O error.\n",
        CSHELL_VERSION);
}

static void dump_tokens(TokVec *tv) {
    for (int i = 0; i < tv->n; i++) {
        Token *t = &tv->v[i];
        const char *k = t->type == TK_WORD ? "WORD" : t->type == TK_OP ? "OP" :
                        t->type == TK_NEWLINE ? "NEWLINE" : t->type == TK_IONUM ? "IONUM" : "EOF";
        printf("%d:%d %s %.*s\n", t->line, t->col, k, t->raw.len, t->raw.p);
    }
}

/* ------------------------------------------------------------------ */
/* self tests                                                          */
/* ------------------------------------------------------------------ */

static int g_st_pass = 0;
static int g_st_fail = 0;

static void st_check(int ok, const char *name) {
    if (ok) g_st_pass++;
    else {
        g_st_fail++;
        fprintf(stderr, "selftest FAILED: %s\n", name);
    }
}

static int parse_ok(const char *src) {
    return cshell_try_parse(src, (int)strlen(src), 1, 1) != nullptr;
}

static int parse_fails(const char *src) {
    SNode *n = cshell_try_parse(src, (int)strlen(src), 1, 1);
    return n == nullptr && g_err.set == 1 && g_err.msg[0] != '\0';
}

static void pretty_of(const char *src, TextBuf *b) {
    b->init();
    g_err_jmp_armed = 1;
    if (setjmp(g_err_jmp) != 0) {
        g_err_jmp_armed = 0;
        b->puts("<error>");
        return;
    }
    TokVec tv;
    HereDoc *hd = nullptr;
    int nhd = 0;
    cshell_lex(src, (int)strlen(src), 1, 1, &tv, &hd, &nhd);
    SNode *script = parse_tokens(tv.v, tv.n, hd, nhd);
    emit_pretty(script, b);
    g_err_jmp_armed = 0;
}

static int pretty_is(const char *src, const char *want) {
    TextBuf b = TextBuf();
    pretty_of(src, &b);
    int n = b.n;
    if (n > 0 && b.p[n - 1] == '\n') n--;
    return n == (int)strlen(want) && memcmp(b.p, want, (size_t)n) == 0;
}

static int selftest(void) {
    g_st_pass = 0;
    g_st_fail = 0;

    /* lexer */
    {
        TokVec tv;
        HereDoc *hd = nullptr;
        int nhd = 0;
        { const char *t = "echo \"hi\" | wc -l\n"; cshell_lex(t, (int)strlen(t), 1, 1, &tv, &hd, &nhd); }
        st_check(tv.n == 7 && tv.v[1].type == TK_WORD && tv.v[2].type == TK_OP && tv.v[6].type == TK_EOF, "lexer token count");
        st_check(tv.v[1].raw.len == 4 && memcmp(tv.v[1].raw.p, "\"hi\"", 4) == 0, "lexer keeps raw word text");
    }
    {
        TokVec tv;
        HereDoc *hd = nullptr;
        int nhd = 0;
        { const char *t = "cat <<EOF\nx $y\nEOF\n"; cshell_lex(t, (int)strlen(t), 1, 1, &tv, &hd, &nhd); }
        st_check(nhd == 1 && hd[0].delim.len == 3 && memcmp(hd[0].delim.p, "EOF", 3) == 0, "heredoc delimiter");
        st_check(hd[0].body.len == 5 && memcmp(hd[0].body.p, "x $y\n", 5) == 0, "heredoc body");
    }
    {
        TokVec tv;
        HereDoc *hd = nullptr;
        int nhd = 0;
        { const char *t = "cat <<'EOF'\n$x\nEOF\n"; cshell_lex(t, (int)strlen(t), 1, 1, &tv, &hd, &nhd); }
        st_check(nhd == 1 && hd[0].quoted == 1, "quoted heredoc delimiter");
    }
    {
        TokVec tv;
        HereDoc *hd = nullptr;
        int nhd = 0;
        { const char *t = "exec 2>&1\n"; cshell_lex(t, (int)strlen(t), 1, 1, &tv, &hd, &nhd); }
        st_check(tv.v[0].type == TK_WORD && tv.v[1].type == TK_IONUM && tv.v[2].type == TK_OP, "io number token");
    }

    /* JSON / S-expression shape */
    {
        const char *t = "echo hi | wc -l";
        SNode *s = cshell_try_parse(t, (int)strlen(t), 1, 1);
        TextBuf b = TextBuf();
        b.init();
        emit_json(s, &b);
        b.putc('\0');
        st_check(strstr(b.p, "\"type\":\"Pipeline\"") != nullptr && strstr(b.p, "\"ops\":[\"|\"]") != nullptr, "json pipeline");
        b.init();
        emit_sexp(s, &b);
        b.putc('\0');
        st_check(strstr(b.p, "(script (list (pipe (simple (word (lit \"echo\")) (word (lit \"hi\"))) (simple (word (lit \"wc\")) (word (lit \"-l\")))))") != nullptr, "sexp pipeline");
    }
    {
        const char *t = "x=$((1+2*3)) echo ${a:-b} >out";
        SNode *s = cshell_try_parse(t, (int)strlen(t), 1, 1);
        TextBuf b = TextBuf();
        b.init();
        emit_json(s, &b);
        b.putc('\0');
        st_check(strstr(b.p, "\"type\":\"Assign\"") != nullptr && strstr(b.p, "\"type\":\"Arith\"") != nullptr, "json assignment + arith");
        st_check(strstr(b.p, "\"name\":\"a\",\"op\":\":-\",\"arg\"") != nullptr, "json param operator");
    }

    /* pretty printer */
    st_check(pretty_is("if true; then echo hi; fi", "if true; then\n    echo hi\nfi"), "pretty if");
    st_check(pretty_is("if a; then b; elif c; then d; else e; fi", "if a; then\n    b\nelif c; then\n    d\nelse\n    e\nfi"), "pretty if/elif/else");
    st_check(pretty_is("for i in 1 2; do echo $i; done", "for i in 1 2; do\n    echo $i\ndone"), "pretty for");
    st_check(pretty_is("while read x; do echo $x; done < f", "while read x; do\n    echo $x\ndone <f"), "pretty while + redirect");
    st_check(pretty_is("until false; do break; done", "until false; do\n    break\ndone"), "pretty until");
    st_check(pretty_is("f() { echo hi; }", "f() {\n    echo hi\n}"), "pretty function");
    st_check(pretty_is("(cd /tmp && ls) | wc -l", "(\n    cd /tmp && ls\n) | wc -l"), "pretty subshell pipeline");
    st_check(pretty_is("{ echo a; echo b; } > o 2>&1", "{\n    echo a\n    echo b\n} >o 2>&1"), "pretty brace group + redirs");
    st_check(pretty_is("case $x in a|b) echo ab ;; c) ;; esac", "case $x in\n    a|b)\n        echo ab\n    ;;\n    c)\n    ;;\nesac"), "pretty case");
    st_check(pretty_is("cat <<EOF\nline $x\nEOF\necho after", "cat <<EOF\nline $x\nEOF\necho after"), "pretty heredoc");
    st_check(pretty_is("cat <<'E'\n$x\nE", "cat <<'E'\n$x\nE"), "pretty quoted heredoc");
    st_check(pretty_is("echo $((1+2*3))", "echo $((1 + 2 * 3))"), "pretty arithmetic");
    st_check(pretty_is("echo $((a ? b : c))", "echo $((a ? b : c))"), "pretty ternary");
    st_check(pretty_is("! a | b", "! a | b"), "pretty bang pipeline");
    st_check(pretty_is("echo one & echo two &", "echo one &\necho two &"), "pretty background");
    st_check(pretty_is("echo 'a b' \"c $d\" e\\ f", "echo 'a b' \"c $d\" e\\ f"), "pretty quoting");
    st_check(pretty_is("echo $'a\\nb'", "echo $'a\\nb'"), "pretty ansi-c quote");
    st_check(pretty_is("echo $(echo nested `date`)", "echo $(echo nested `date`)"), "pretty command substitution");
    st_check(pretty_is("x=1 y+=2 cmd", "x=1 y+=2 cmd"), "pretty assignments");

    /* round trip: pretty is idempotent on a compound script */
    {
        const char *src = "#!/bin/sh\n"
            "usage() {\n"
            "    echo \"usage: $0 [-v] file...\" >&2\n"
            "}\n"
            "for f in \"$@\"; do\n"
            "    case \"$f\" in\n"
            "        -v) verbose=1 ;;\n"
            "        -*) echo \"bad option: $f\" >&2; usage; exit 2 ;;\n"
            "        *) files=\"$files $f\" ;;\n"
            "    esac\n"
            "done\n"
            "if [ -z \"$files\" ]; then\n"
            "    usage\n"
            "    exit 1\n"
            "fi\n"
            "cat \"$files\" <<EOF | tr a-z A-Z\n"
            "total: $(echo ${#files})\n"
            "EOF\n";
        TextBuf p1 = TextBuf();
        TextBuf p2 = TextBuf();
        pretty_of(src, &p1);
        p1.putc('\0');
        pretty_of(p1.p, &p2);
        p2.putc('\0');
        st_check(strcmp(p1.p, p2.p) == 0, "pretty idempotent");
        st_check(strstr(p1.p, "case \"$f\" in") != nullptr && strstr(p1.p, "total: $(echo ${#files})") != nullptr, "pretty preserves compounds");
    }

    /* negative syntax tests */
    st_check(parse_fails("echo \"unterminated"), "error unterminated double quote");
    st_check(parse_fails("echo 'unterminated"), "error unterminated single quote");
    st_check(parse_fails("echo `date"), "error unterminated backquote");
    st_check(parse_fails("echo $(echo"), "error unterminated command substitution");
    st_check(parse_fails("echo ${x"), "error unterminated parameter expansion");
    st_check(parse_fails("echo $((1+2)"), "error unterminated arithmetic");
    st_check(parse_fails("echo $((1 + ))"), "error bad arithmetic");
    st_check(parse_fails("if true; then echo x"), "error missing fi");
    st_check(parse_fails("if true echo x; fi"), "error missing then");
    st_check(parse_fails("while true; do echo x"), "error missing done");
    st_check(parse_fails("for i in 1 2; do echo $i"), "error for missing done");
    st_check(parse_fails("case x in a) echo ;;"), "error case missing esac");
    st_check(parse_fails("echo hi |"), "error dangling pipe");
    st_check(parse_fails("echo hi &&"), "error dangling and");
    st_check(parse_fails("cat <<EOF\nhello\n"), "error unterminated heredoc");
    st_check(parse_fails("then echo hi"), "error unexpected reserved word");
    st_check(parse_fails(")"), "error stray rparen");
    st_check(parse_fails("{ }"), "error empty brace group");
    st_check(parse_fails("echo ${}"), "error bad substitution");
    st_check(parse_fails("echo hi >"), "error redirect without target");
    {
        const char *t = "if true; then\n  echo \"oops\nfi";
        SNode *n = cshell_try_parse(t, (int)strlen(t), 1, 1);
        st_check(n == nullptr && g_err.line == 2 && g_err.col == 8, "error position line/col");
    }
    {
        const char *t = "echo ok";
        SNode *n = cshell_try_parse(t, (int)strlen(t), 1, 1);
        st_check(n != nullptr && g_err.set == 0, "error state cleared on success");
    }

    printf("selftest: %d passed, %d failed, %d total\n", g_st_pass, g_st_fail, g_st_pass + g_st_fail);
    return g_st_fail == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    ShellArena *astp = (ShellArena *)malloc(sizeof(ShellArena));
    if (astp == nullptr) { fprintf(stderr, "%s: cannot allocate the arena\n", g_prog); return 2; }
    *astp = ShellArena(CSHELL_AST_ARENA_BYTES);
    ShellArena src_mem = ShellArena(CSHELL_SRC_ARENA_BYTES);
    if (!astp->is_ready() || !src_mem.is_ready()) { fprintf(stderr, "%s: cannot allocate the arena\n", g_prog); return 2; }
    g_ast = astp;

    const char *path = nullptr;
    const char *code = nullptr;
    int mode = 0; /* 0 json, 1 sexp, 2 tokens, 3 stats, 4 pretty, 5 check */
    int bench = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--json") == 0) mode = 0;
        else if (strcmp(a, "--sexp") == 0) mode = 1;
        else if (strcmp(a, "--tokens") == 0) mode = 2;
        else if (strcmp(a, "--stats") == 0) mode = 3;
        else if (strcmp(a, "--pretty") == 0) mode = 4;
        else if (strcmp(a, "--check") == 0) mode = 5;
        else if (strcmp(a, "--bench") == 0 && i + 1 < argc) bench = atoi(argv[++i]);
        else if (strcmp(a, "-e") == 0 && i + 1 < argc) code = argv[++i];
        else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) { usage(stdout); return 0; }
        else if (strcmp(a, "--version") == 0) { printf("cshell-parser %s\n", CSHELL_VERSION); return 0; }
        else if (strcmp(a, "--selftest") == 0) return selftest();
        else if (strcmp(a, "-") == 0) path = nullptr;
        else if (a[0] == '-') { fprintf(stderr, "%s: unknown option '%s'\n", g_prog, a); return 2; }
        else if (path != nullptr || code != nullptr) { fprintf(stderr, "%s: more than one input given\n", g_prog); return 2; }
        else path = a;
    }

    char *src = nullptr;
    int len = 0;
    if (code) {
        len = (int)strlen(code);
        src = (char *)src_mem.alloc((size_t)len + 1);
        memcpy(src, code, (size_t)len + 1);
        g_file = "<string>";
    } else if (path) {
        FILE *fp = fopen(path, "rb");
        if (!fp) { fprintf(stderr, "%s: cannot open '%s'\n", g_prog, path != nullptr ? path : "?"); return 2; }
        src = read_all(&src_mem, fp, &len);
        fclose(fp);
        g_file = path;
    } else {
        src = read_all(&src_mem, stdin, &len);
        g_file = "<stdin>";
    }

    if (mode == 2) {
        TokVec tv;
        HereDoc *hd = nullptr;
        int nhd = 0;
        shell_error_clear();
        g_err_jmp_armed = 1;
        if (setjmp(g_err_jmp) != 0) {
            g_err_jmp_armed = 0;
            print_syntax_error();
            return 1;
        }
        cshell_lex(src, len, 1, 1, &tv, &hd, &nhd);
        g_err_jmp_armed = 0;
        dump_tokens(&tv);
        return 0;
    }

    if (bench > 0) {
        shell_error_clear();
        g_err_jmp_armed = 1;
        if (setjmp(g_err_jmp) != 0) {
            g_err_jmp_armed = 0;
            print_syntax_error();
            return 1;
        }
        struct timespec t0, t1;
        timespec_get(&t0, TIME_UTC);
        int nodes = 0, toks = 0, depth = 0;
        for (int k = 0; k < bench; k++) {
            arena_reset();
            TokVec tv;
            HereDoc *hd = nullptr;
            int nhd = 0;
            cshell_lex(src, len, 1, 1, &tv, &hd, &nhd);
            SNode *script = parse_tokens(tv.v, tv.n, hd, nhd);
            toks = tv.n;
            nodes = 0;
            depth = 0;
            count_nodes(script, &nodes, &depth, 0);
        }
        g_err_jmp_armed = 0;
        timespec_get(&t1, TIME_UTC);
        double total_ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        double per_ms = total_ms / bench;
        double mbps = per_ms > 0.0 ? ((double)len / 1048576.0) / (per_ms / 1000.0) : 0.0;
        printf("parses: %d\n", bench);
        printf("total_ms: %.3f\n", total_ms);
        printf("per_parse_ms: %.4f\n", per_ms);
        printf("throughput_mb_s: %.2f\n", mbps);
        printf("tokens: %d\n", toks);
        printf("nodes: %d\n", nodes);
        printf("depth: %d\n", depth);
        printf("bytes: %d\n", len);
        return 0;
    }

    SNode *script = cshell_try_parse(src, len, 1, 1);
    if (!script) {
        print_syntax_error();
        return 1;
    }
    if (mode == 5) return 0;

    if (mode == 3) {
        TokVec tv;
        HereDoc *hd = nullptr;
        int nhd = 0;
        cshell_lex(src, len, 1, 1, &tv, &hd, &nhd);
        int nodes = 0, depth = 0;
        count_nodes(script, &nodes, &depth, 0);
        printf("tokens: %d\n", tv.n - 1);
        printf("nodes: %d\n", nodes);
        printf("depth: %d\n", depth);
        printf("heredocs: %d\n", nhd);
        printf("bytes: %d\n", len);
        return 0;
    }

    TextBuf b = TextBuf();
    b.init();
    if (mode == 0) emit_json(script, &b);
    else if (mode == 1) emit_sexp(script, &b);
    else emit_pretty(script, &b);
    if (b.n == 0 || b.p[b.n - 1] != '\n') b.putc('\n');
    if (fwrite(b.p, 1, (size_t)b.n, stdout) != (size_t)b.n) return 2;
    return 0;
}
