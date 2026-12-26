/* cstudio - full development studio (IDE) in C+.
 * CLI: headless tools, LSP server/client, debugger probe, selftest, GUI launcher.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/stat.h>
#include "cplus/cplus.h"
#include "studio.h"

/* module sources (single translation unit, C+ default safe mode) */
#include "studio_core.cp"
#include "studio_proc.cp"

#ifndef CSA_NO_GUI
#include "studio_gui.cp"
#else
int studio_gui_run(const char *path) {
    (void)path;
    fprintf(stderr, "cstudio: built without the SDL3 GUI\n");
    return 1;
}
#endif

/* ================= CLI helpers ================= */

static int csa_cmd_outline(const char *file, int json) {
    int got = 0;
    CPLUS_NULLABLE char *buf = studio_slurp(file, &got);
    if (buf == NULL) {
        fprintf(stderr, "cstudio: cannot open %s\n", file);
        return 1;
    }
    static StudioSymbol syms[CSA_MAX_SYMBOLS];
    int n = studio_symbols(buf, got, syms, CSA_MAX_SYMBOLS);
    free(buf);
    if (json) {
        printf("[");
        for (int i = 0; i < n; i++) {
            char en[256];
            char es[512];
            studio_json_escape(syms[i].name, en, (int)sizeof en);
            studio_json_escape(syms[i].signature, es, (int)sizeof es);
            printf("%s{\"name\":\"%s\",\"kind\":\"%s\",\"line\":%d,\"col\":%d,\"signature\":\"%s\"}",
                   i > 0 ? "," : "", en, studio_symbol_kind_name(syms[i].kind), syms[i].line, syms[i].col, es);
        }
        printf("]\n");
    } else {
        for (int i = 0; i < n; i++) {
            printf("%d:%d %-9s %s  %s\n", syms[i].line, syms[i].col, studio_symbol_kind_name(syms[i].kind), syms[i].name, syms[i].signature);
        }
    }
    return 0;
}

static int csa_cmd_highlight(const char *file) {
    int got = 0;
    CPLUS_NULLABLE char *buf = studio_slurp(file, &got);
    if (buf == NULL) {
        fprintf(stderr, "cstudio: cannot open %s\n", file);
        return 1;
    }
    int max_tokens = 200000;
    StudioToken *toks = (StudioToken *)malloc(sizeof(StudioToken) * (size_t)max_tokens);
    if (toks == NULL) {
        free(buf);
        return 1;
    }
    int n = studio_lex(buf, got, toks, max_tokens);
    static const char *const names[] = {"plain", "keyword", "type", "string", "number", "comment", "preproc", "func", "punct"};
    int line = 1;
    int col = 1;
    int scan = 0;
    for (int i = 0; i < n; i++) {
        while (scan < toks[i].start) {
            if (buf[scan] == '\n') {
                line++;
                col = 1;
            } else col++;
            scan++;
        }
        char txt[128];
        int tl = toks[i].len < 120 ? toks[i].len : 120;
        memcpy(txt, buf + toks[i].start, (size_t)tl);
        txt[tl] = '\0';
        for (int k = 0; k < tl; k++) {
            if (txt[k] == '\n' || txt[k] == '\t') txt[k] = ' ';
        }
        const char *tn = toks[i].kind >= 0 && toks[i].kind <= 8 ? names[toks[i].kind] : "plain";
        printf("%d:%d %s %s\n", line, col, tn, txt);
    }
    free(toks);
    free(buf);
    return 0;
}

static int csa_cmd_build(const char *dir, int run_tests, int json) {
    StudioConfig cfg;
    studio_config_load(dir, &cfg);
    const char *cmd = run_tests ? cfg.test_cmd : cfg.build_cmd;
    char out[CSA_PROC_CAP];
    int rc = -1;
    if (run_tests) {
        studio_run_capture(dir, cmd, out, (int)sizeof out, &rc, 120000);
        printf("%s", out);
        if (out[0] != '\0' && out[strlen(out) - 1] != '\n') printf("\n");
        printf("TEST %s (exit %d)\n", rc == 0 ? "PASS" : "FAIL", rc);
        return rc == 0 ? 0 : 1;
    }
    studio_run_capture(dir, cmd, out, (int)sizeof out, &rc, 120000);
    printf("%s", out);
    if (out[0] != '\0' && out[strlen(out) - 1] != '\n') printf("\n");
    StudioDiag diags[CSA_MAX_DIAGS];
    int n = studio_parse_diagnostics(out, dir, diags, CSA_MAX_DIAGS);
    int errors = 0;
    for (int i = 0; i < n; i++) {
        studio_diag_print(&diags[i], json);
        if (diags[i].severity == 1) errors++;
    }
    printf("BUILD %s (exit %d, %d diagnostics, %d errors)\n", rc == 0 && errors == 0 ? "OK" : "FAILED", rc, n, errors);
    return rc == 0 && errors == 0 ? 0 : 1;
}

static int csa_cmd_edit(const char *file, const char *old_s, const char *new_s, int all, int save) {
    CPLUS_NULLABLE StudioDoc *d = studio_doc_new();
    if (d == NULL) return 1;
    if (!studio_doc_load(d, file)) {
        fprintf(stderr, "cstudio: cannot open %s\n", file);
        studio_doc_free(d);
        return 1;
    }
    int changed = 0;
    if (old_s != NULL && new_s != NULL) {
        if (all) changed = studio_replace_all(d, old_s, new_s);
        else {
            int at = 0;
            changed = studio_replace_one(d, old_s, new_s, 0, &at) ? 1 : 0;
        }
    }
    int saved = 0;
    if (save) saved = studio_doc_save(d);
    printf("changed=%d saved=%d dirty=%d len=%d lines=%d\n", changed, saved, d->dirty, d->len, studio_line_count(d));
    studio_doc_free(d);
    return 0;
}

static int csa_cmd_term_probe(int argc, char **argv, int start) {
    char cmd[2048];
    cmd[0] = '\0';
    for (int i = start; i < argc; i++) {
        if (i > start) strncat(cmd, " ", sizeof cmd - strlen(cmd) - 1);
        strncat(cmd, argv[i], sizeof cmd - strlen(cmd) - 1);
    }
    if (cmd[0] == '\0') {
        fprintf(stderr, "cstudio: --term-probe needs a command\n");
        return 1;
    }
    StudioPty pty;
    if (!studio_pty_start(&pty, NULL, cmd, 100, 30)) {
        fprintf(stderr, "cstudio: cannot start pty\n");
        return 1;
    }
    long long deadline = studio_now_ms() + 10000;
    while (!pty.done && studio_now_ms() < deadline) {
        studio_pty_update(&pty);
        if (pty.done) break;
        usleep(10000);
    }
    if (!pty.done) studio_pty_close(&pty);
    studio_pty_update(&pty);
    size_t wrote = fwrite(pty.out, 1, (size_t)pty.out_len, stdout);
    (void)wrote;
    int rc = pty.exit_code;
    studio_pty_close(&pty);
    printf("\nTERM_EXIT %d\n", rc);
    return rc == 0 ? 0 : 1;
}

/* ================= selftest ================= */

static int csa_test_buffer(void) {
    CPLUS_NULLABLE StudioDoc *d = studio_doc_new();
    if (d == NULL) return 0;
    studio_doc_set_text(d, "hello", 5);
    d->cursor = 5;
    studio_insert_text(d, " world", 6);
    int ok = d->len == 11 && strcmp(d->data, "hello world") == 0;
    d->cursor = 11;
    studio_backspace(d);
    ok = ok && d->len == 10 && strcmp(d->data, "hello worl") == 0;
    studio_undo(d);
    ok = ok && d->len == 11 && strcmp(d->data, "hello world") == 0;
    studio_redo(d);
    ok = ok && d->len == 10;
    d->cursor = 0;
    studio_delete_fwd(d);
    ok = ok && strcmp(d->data, "ello worl") == 0;
    studio_doc_free(d);
    return ok;
}

static int csa_test_linecol(void) {
    CPLUS_NULLABLE StudioDoc *d = studio_doc_new();
    if (d == NULL) return 0;
    studio_doc_set_text(d, "abc\ndef\nghi", 11);
    int ln = 0;
    int col = 0;
    studio_cursor_line_col(d, 5, &ln, &col);
    int off = studio_offset_of(d, 2, 2);
    int ok = ln == 1 && col == 1 && off == 10 && studio_line_count(d) == 3 && studio_line_len(d, 1) == 3;
    d->cursor = 5;
    studio_move_vertical(d, 1);
    ok = ok && d->cursor == 9;
    d->cursor = 5;
    studio_move_home(d);
    ok = ok && d->cursor == 4;
    studio_move_end(d);
    ok = ok && d->cursor == 7;
    studio_doc_free(d);
    return ok;
}

static int csa_test_roundtrip(const char *tmpdir) {
    char path[CSA_MAX_PATH];
    studio_join_path(path, (int)sizeof path, tmpdir, "round.txt");
    CPLUS_NULLABLE StudioDoc *d = studio_doc_new();
    if (d == NULL) return 0;
    studio_doc_set_text(d, "round trip data\n", 16);
    int saved = studio_doc_save_as(d, path);
    CPLUS_NULLABLE StudioDoc *d2 = studio_doc_new();
    if (d2 == NULL) {
        studio_doc_free(d);
        return 0;
    }
    int loaded = studio_doc_load(d2, path);
    int ok = saved && loaded && strcmp(d2->data, "round trip data\n") == 0 && d2->dirty == 0;
    studio_doc_free(d2);
    studio_doc_free(d);
    return ok;
}

static int csa_test_findreplace(void) {
    CPLUS_NULLABLE StudioDoc *d = studio_doc_new();
    if (d == NULL) return 0;
    studio_doc_set_text(d, "foo Bar foo BAR", 15);
    int at = 0;
    int ok = studio_find(d, "bar", 0, &at, 1) && at == 4;
    int n = studio_replace_all(d, "foo", "baz");
    ok = ok && n == 2 && strcmp(d->data, "baz Bar baz BAR") == 0;
    int pos = 0;
    ok = ok && studio_replace_one(d, "bar", "QUX", 0, &pos) && strstr(d->data, "QUX") != NULL;
    studio_doc_free(d);
    return ok;
}

static int csa_test_lexer(void) {
    const char *src = "#include <stdio.h>\nint work(int a) { /* note */\n  const char *s = \"hi\";\n  return a + 42; // done\n}\n";
    StudioToken toks[128];
    int n = studio_lex(src, (int)strlen(src), toks, 128);
    int has_kw = 0, has_type = 0, has_str = 0, has_num = 0, has_com = 0, has_pre = 0, has_fn = 0;
    for (int i = 0; i < n; i++) {
        if (toks[i].kind == TK_KEYWORD) has_kw = 1;
        if (toks[i].kind == TK_TYPE) has_type = 1;
        if (toks[i].kind == TK_STRING) has_str = 1;
        if (toks[i].kind == TK_NUMBER) has_num = 1;
        if (toks[i].kind == TK_COMMENT) has_com = 1;
        if (toks[i].kind == TK_PREPROC) has_pre = 1;
        if (toks[i].kind == TK_FUNC) has_fn = 1;
    }
    return n > 10 && has_kw && has_type && has_str && has_num && has_com && has_pre && has_fn;
}

static int csa_test_symbols(void) {
    const char *src = "#define MAXN 10\ntypedef struct { int a; } Point;\nstruct Node { int v; };\nenum Color { RED };\nint add(int a, int b) {\n  return a + b;\n}\nstatic void helper(void) { }\n";
    StudioSymbol syms[64];
    int n = studio_symbols(src, (int)strlen(src), syms, 64);
    int has_add = 0, has_helper = 0, has_maxn = 0, has_node = 0, has_point = 0, has_color = 0;
    for (int i = 0; i < n; i++) {
        if (strcmp(syms[i].name, "add") == 0 && syms[i].kind == 0 && syms[i].line == 5) has_add = 1;
        if (strcmp(syms[i].name, "helper") == 0 && syms[i].kind == 0 && syms[i].line == 8) has_helper = 1;
        if (strcmp(syms[i].name, "MAXN") == 0 && syms[i].kind == 3) has_maxn = 1;
        if (strcmp(syms[i].name, "Node") == 0 && syms[i].kind == 1) has_node = 1;
        if (strcmp(syms[i].name, "Point") == 0) has_point = 1;
        if (strcmp(syms[i].name, "Color") == 0 && syms[i].kind == 2) has_color = 1;
    }
    return n >= 5 && has_add && has_helper && has_maxn && has_node && has_point && has_color;
}

static int csa_test_diagnostics(void) {
    const char *out = "warning: C+ runtime source not found\n"
                      "src/main.cp:12:5: error: use of undeclared identifier 'y'\n"
                      "    12 |     return y;\n"
                      "src/main.cp:20:1: warning: unused variable 'z'\n"
                      "/abs/path/other.cp:3:2: error: expected ';'\n"
                      "2 errors generated.\n";
    StudioDiag diags[16];
    int n = studio_parse_diagnostics(out, "/proj", diags, 16);
    return n == 3 && diags[0].severity == 1 && diags[0].line == 12 && diags[0].col == 5 &&
           strcmp(diags[0].file, "/proj/src/main.cp") == 0 && strstr(diags[0].message, "undeclared identifier") != NULL &&
           diags[1].severity == 2 && diags[1].line == 20 &&
           diags[2].severity == 1 && strcmp(diags[2].file, "/abs/path/other.cp") == 0 && diags[2].line == 3;
}

static int csa_test_json(void) {
    const char *j = "{\"id\":42,\"name\":\"a\\\"b\\n\",\"obj\":{\"x\":[1,2,{\"y\":3}]},\"s\":\"ok\"}";
    int iv = 0;
    char sv[64];
    char rv[64];
    int ok = studio_json_get_int(j, "id", &iv) && iv == 42;
    ok = ok && studio_json_get_string(j, "name", sv, (int)sizeof sv) && strcmp(sv, "a\"b\n") == 0;
    ok = ok && studio_json_get_raw(j, "obj", rv, (int)sizeof rv) && strcmp(rv, "{\"x\":[1,2,{\"y\":3}]}") == 0;
    char esc[64];
    studio_json_escape("a\"b\\c", esc, (int)sizeof esc);
    ok = ok && strcmp(esc, "a\\\"b\\\\c") == 0;
    return ok;
}

static int csa_test_themes(void) {
    return studio_theme_count() == 3 && studio_theme_find("dark") == 0 && studio_theme_find("paper") == 2 && studio_theme_find("nope") == -1;
}

static int csa_test_brackets(void) {
    const char *s = "int main() { if (a) { b(); } }";
    int close = 0;
    int ok = studio_bracket_match(s, (int)strlen(s), 11, &close) && close == 29;
    ok = ok && studio_bracket_match(s, (int)strlen(s), 29, &close) && close == 11;
    return ok;
}

static int csa_test_pty(void) {
    StudioPty pty;
    int ok = studio_pty_start(&pty, NULL, "printf 'pty-ok'", 80, 24);
    long long deadline = studio_now_ms() + 5000;
    while (ok && !pty.done && studio_now_ms() < deadline) {
        studio_pty_update(&pty);
        if (pty.done) break;
        usleep(5000);
    }
    studio_pty_update(&pty);
    ok = ok && strstr(pty.out, "pty-ok") != NULL;
    studio_pty_close(&pty);
    return ok;
}

static int csa_test_config(const char *tmpdir) {
    StudioConfig cfg;
    studio_config_load(tmpdir, &cfg);
    return strcmp(cfg.theme, "dark") == 0 && cfg.build_cmd[0] != '\0' && cfg.test_cmd[0] != '\0';
}

static int csa_test_misc(void) {
    char s[32];
    snprintf(s, sizeof s, "abc  \r\n");
    studio_sanitize_line(s);
    int ok = strcmp(s, "abc") == 0;
    ok = ok && strcmp(studio_basename("/a/b/c.cp"), "c.cp") == 0 && studio_ends_with("foo.cp", ".cp") && !studio_ends_with("foo.c", ".cp");
    return ok;
}

static int csa_selftest(void) {
    int total = 13;
    int passed = 0;
    char tmpdir[CSA_MAX_PATH];
    snprintf(tmpdir, sizeof tmpdir, "/tmp/cstudio_selftest_%d", (int)getpid());
    mkdir(tmpdir, 0755);
    if (csa_test_buffer()) passed++; else printf("selftest fail: buffer edit\n");
    if (csa_test_linecol()) passed++; else printf("selftest fail: line/col\n");
    if (csa_test_roundtrip(tmpdir)) passed++; else printf("selftest fail: save/load\n");
    if (csa_test_findreplace()) passed++; else printf("selftest fail: find/replace\n");
    if (csa_test_lexer()) passed++; else printf("selftest fail: lexer\n");
    if (csa_test_symbols()) passed++; else printf("selftest fail: symbols\n");
    if (csa_test_diagnostics()) passed++; else printf("selftest fail: diagnostics\n");
    if (csa_test_json()) passed++; else printf("selftest fail: json helpers\n");
    if (csa_test_themes()) passed++; else printf("selftest fail: themes\n");
    if (csa_test_brackets()) passed++; else printf("selftest fail: bracket match\n");
    if (csa_test_pty()) passed++; else printf("selftest fail: pty\n");
    if (csa_test_config(tmpdir)) passed++; else printf("selftest fail: config\n");
    if (csa_test_misc()) passed++; else printf("selftest fail: misc\n");
    char cleanup[CSA_MAX_PATH];
    studio_join_path(cleanup, (int)sizeof cleanup, tmpdir, "round.txt");
    unlink(cleanup);
    rmdir(tmpdir);
    printf("SELFTEST %s %d/%d\n", passed == total ? "PASS" : "FAIL", passed, total);
    return passed == total ? 0 : 1;
}

/* ================= main ================= */

static void csa_usage(void) {
    printf("cstudio " CSA_VERSION " - native development studio (IDE) for C+\n\n");
    printf("usage: cstudio [project-dir|file]            open the IDE (SDL3 window)\n");
    printf("       cstudio --gui <path>                  same, explicit\n");
    printf("       cstudio --outline <file> [--json]     list functions/structs/enums/defines\n");
    printf("       cstudio --highlight <file>            dump syntax tokens (line:col kind text)\n");
    printf("       cstudio --diagnostics <file|dir> [--json]  run the C+ compiler, parse diagnostics\n");
    printf("       cstudio --build <dir> [--json]        run the project's build.sh, parse diagnostics\n");
    printf("       cstudio --test <dir>                  run the project's tests\n");
    printf("       cstudio --search <dir> <query>        project-wide search (case-insensitive)\n");
    printf("       cstudio --edit <file> [--replace <old> <new> | --all-replace <old> <new>] [--save]\n");
    printf("       cstudio --config <dir>                print the resolved project configuration\n");
    printf("       cstudio --themes                      list built-in themes and palettes\n");
    printf("       cstudio --lsp                         run the C+ language server on stdio\n");
    printf("       cstudio --lsp-probe <file> [--server <cmd>]  drive an LSP server with the client\n");
    printf("       cstudio --term-probe <command...>     run a command inside the pty terminal\n");
    printf("       cstudio --debug-info <dir>            prepare a line-accurate debug build\n");
    printf("       cstudio --debug-probe <dir> <file> <line>  LLDB: break at file:line, run, dump state\n");
    printf("       cstudio --selftest                    run built-in unit tests\n");
    printf("       cstudio --version                     print version\n");
}

int main(int argc, char **argv) {
    char self_abs[CSA_MAX_PATH];
    if (realpath(argv[0], self_abs) != NULL) snprintf(g_csa_self, sizeof g_csa_self, "%s", self_abs);
    else snprintf(g_csa_self, sizeof g_csa_self, "%s", argv[0]);

    if (argc <= 1) {
        csa_usage();
        return 0;
    }
    CPLUS_NULLABLE const char *path = NULL;
    int force_gui = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            csa_usage();
            return 0;
        }
        if (strcmp(a, "--version") == 0) {
            printf("cstudio " CSA_VERSION " (Modern C+ native IDE, SDL3 UI, LSP, LLDB)\n");
            return 0;
        }
        if (strcmp(a, "--selftest") == 0) return csa_selftest();
        if (strcmp(a, "--gui") == 0) {
            force_gui = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') path = argv[++i];
            continue;
        }
        if (strcmp(a, "--outline") == 0 && i + 1 < argc) {
            int json = 0;
            for (int k = 0; k < argc; k++) if (strcmp(argv[k], "--json") == 0) json = 1;
            return csa_cmd_outline(argv[++i], json);
        }
        if (strcmp(a, "--highlight") == 0 && i + 1 < argc) return csa_cmd_highlight(argv[++i]);
        if (strcmp(a, "--diagnostics") == 0 && i + 1 < argc) {
            int json = 0;
            for (int k = 0; k < argc; k++) if (strcmp(argv[k], "--json") == 0) json = 1;
            const char *target = argv[++i];
            StudioDiag diags[CSA_MAX_DIAGS];
            char raw[CSA_PROC_CAP];
            CPLUS_NULLABLE const char *base = NULL;
            struct stat st;
            if (stat(target, &st) == 0 && S_ISDIR(st.st_mode)) base = target;
            int n = studio_run_check(target, base, diags, CSA_MAX_DIAGS, raw, (int)sizeof raw);
            int errors = 0;
            for (int k = 0; k < n; k++) {
                studio_diag_print(&diags[k], json);
                if (diags[k].severity == 1) errors++;
            }
            return errors > 0 ? 1 : 0;
        }
        if (strcmp(a, "--build") == 0 && i + 1 < argc) {
            int json = 0;
            for (int k = 0; k < argc; k++) if (strcmp(argv[k], "--json") == 0) json = 1;
            return csa_cmd_build(argv[++i], 0, json);
        }
        if (strcmp(a, "--test") == 0 && i + 1 < argc) return csa_cmd_build(argv[++i], 1, 0);
        if (strcmp(a, "--search") == 0 && i + 2 < argc) {
            const char *dir = argv[++i];
            const char *q = argv[++i];
            char *out = (char *)malloc(CSA_PROC_CAP);
            if (out == NULL) return 1;
            int hits = 0;
            studio_search_project(dir, q, out, CSA_PROC_CAP, &hits);
            printf("%s", out);
            free(out);
            return hits > 0 ? 0 : 1;
        }
        if (strcmp(a, "--edit") == 0 && i + 1 < argc) {
            const char *file = argv[++i];
            CPLUS_NULLABLE const char *old_s = NULL;
            CPLUS_NULLABLE const char *new_s = NULL;
            int all = 0;
            int save = 0;
            for (int k = i + 1; k < argc; k++) {
                if (strcmp(argv[k], "--replace") == 0 && k + 2 < argc) {
                    old_s = argv[k + 1];
                    new_s = argv[k + 2];
                    k += 2;
                } else if (strcmp(argv[k], "--all-replace") == 0 && k + 2 < argc) {
                    old_s = argv[k + 1];
                    new_s = argv[k + 2];
                    all = 1;
                    k += 2;
                } else if (strcmp(argv[k], "--save") == 0) save = 1;
            }
            return csa_cmd_edit(file, old_s, new_s, all, save);
        }
        if (strcmp(a, "--config") == 0 && i + 1 < argc) {
            StudioConfig cfg;
            studio_config_load(argv[++i], &cfg);
            studio_config_print(&cfg);
            return 0;
        }
        if (strcmp(a, "--themes") == 0) {
            for (int t = 0; t < studio_theme_count(); t++) {
                studio_theme_print(studio_theme_get(t));
                printf("\n");
            }
            return 0;
        }
        if (strcmp(a, "--lsp") == 0) return studio_lsp_server_run();
        if (strcmp(a, "--lsp-probe") == 0 && i + 1 < argc) {
            const char *file = argv[++i];
            CPLUS_NULLABLE const char *server = NULL;
            for (int k = 1; k < argc - 1; k++) {
                if (strcmp(argv[k], "--server") == 0) server = argv[k + 1];
            }
            return studio_lsp_probe(file, server);
        }
        if (strcmp(a, "--term-probe") == 0) return csa_cmd_term_probe(argc, argv, i + 1);
        if (strcmp(a, "--debug-info") == 0 && i + 1 < argc) {
            const char *dir = argv[++i];
            StudioConfig cfg;
            studio_config_load(dir, &cfg);
            char bin[CSA_MAX_PATH];
            if (!studio_debug_prepare(dir, cfg.entry, bin, (int)sizeof bin)) return 1;
            printf("%s\n", bin);
            return 0;
        }
        if (strcmp(a, "--debug-probe") == 0 && i + 3 < argc) {
            const char *dir = argv[++i];
            const char *file = argv[++i];
            int line = atoi(argv[++i]);
            return studio_debug_probe(dir, file, line);
        }
        if (a[0] != '-') path = a;
    }
    (void)force_gui;
    if (path == NULL) path = ".";
    return studio_gui_run(path);
}
