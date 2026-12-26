/* cemacs.cp — an extensible, Emacs-style terminal editor written in Modern C+.
 *
 * Modules (all included from this translation unit):
 *   ce_base.hp    memory, strings, files, paths
 *   ce_editor.hp  buffers, undo, windows, keymaps, editor state
 *   ce_lex.hp     per-mode syntax classification
 *   ce_lisp.hp    the C+ mini-language (init files, M-:)
 *   ce_ui.hp      cell-grid screen, ANSI output, window rendering
 *   ce_cmd.hp     command registry, keymaps, minibuffer, all commands
 *   ce_loop.hp    raw terminal input, script driver, selftest
 */
#include "ce_loop.hp"

#define CEMACS_VERSION "1.0.0"

static void print_version(void) {
    printf("cemacs %s (C+ 0.3.3-alpha, safe mode, ABIs: macOS arm64)\n", CEMACS_VERSION);
}

static void print_help(FILE *out) {
    fprintf(out,
            "cemacs %s — an extensible terminal editor in C+\n"
            "\n"
            "USAGE\n"
            "  cemacs [OPTIONS] [FILE...]          open FILEs in the interactive terminal UI\n"
            "  cemacs --script FILE [FILE...]      run a scripted session and print a report\n"
            "  cemacs --keys \"C-x C-f a.txt RET\"   run a key sequence non-interactively\n"
            "  cemacs --eval \"(concat \\\"a\\\" \\\"b\\\")\"   evaluate a C+ mini-language expression\n"
            "\n"
            "OPTIONS\n"
            "  -h, --help                 show this help and exit\n"
            "  -v, --version              show the version and exit\n"
            "  --selftest                 run the built-in self test (unit/integration checks)\n"
            "  --script FILE              run the session script FILE (see SCRIPT FILES)\n"
            "  --keys TOKENS              feed a key sequence (tokens like C-x, M-x, RET, SPC)\n"
            "  --eval EXPR                evaluate EXPR in the C+ mini-language and print it\n"
            "  --list-commands            print every registered command (name and docstring)\n"
            "  --describe-command NAME    print the documentation and bindings of NAME\n"
            "  --dump-buffer              after --script/--keys, print the current buffer\n"
            "  --dump-screen              after --script/--keys, print the rendered screen\n"
            "  --size WxH                 set the viewport for --dump-screen (default 100x30)\n"
            "  --mode NAME                set the initial major mode (cplus, python, json, markdown, text)\n"
            "  --init FILE                load FILE as the init script (overrides ~/.cemacsrc)\n"
            "  --no-init                  do not load the init script\n"
            "\n"
            "INIT FILE\n"
            "  ~/.cemacsrc (or $CEMACS_INIT, or --init FILE) is evaluated at start-up in the C+\n"
            "  mini-language: (setq tab-width 4), (global-set-key \"C-c c\" \"comment-dwim\"),\n"
            "  (add-hook \"before-save\" (lambda () ...)), (command \"name\" \"doc\" (lambda () ...)).\n"
            "  See README.md for the full reference and examples/init.cemacsrc.\n"
            "\n"
            "SCRIPT FILES (one directive per line, # comments)\n"
            "  type TEXT                 type literal text\n"
            "  keys TOKENS               feed key tokens (C-x, M-x, RET, SPC, TAB, ESC, BS, UP, ...)\n"
            "  eval EXPR                 evaluate a mini-language expression\n"
            "  resize WxH                change the viewport size\n"
            "  assert-buffer: TEXT       whole current buffer must equal TEXT (\\n, \\t escapes)\n"
            "  assert-contains: TEXT     current buffer must contain TEXT\n"
            "  assert-not-contains: TEXT current buffer must not contain TEXT\n"
            "  assert-echo: TEXT         echo area must contain TEXT\n"
            "  assert-point: N           point must be at byte offset N\n"
            "  assert-line: N            point must be on 1-based line N\n"
            "  assert-col: N             point must be on 1-based column N\n"
            "  assert-mode: NAME         current buffer mode must be NAME\n"
            "  assert-buffer-name: NAME  current buffer name must be NAME\n"
            "  assert-modified: yes|no   buffer modified flag\n"
            "  assert-windows: N         window count\n"
            "  assert-screen-contains: TEXT      the rendered screen must contain TEXT\n"
            "  assert-screen-not-contains: TEXT  the rendered screen must not contain TEXT\n"
            "  assert-file-contains: PATH TEXT   file at PATH must contain TEXT\n"
            "  assert-file-exists: PATH  file must exist\n"
            "  assert-file-missing: PATH file must not exist\n"
            "  dump-buffer / dump-echo / dump-screen   print the current state\n"
            "\n"
            "KEYS IN THE INTERACTIVE UI\n"
            "  C-x C-f find file      C-x C-s save            C-x C-w write file    C-x C-c quit\n"
            "  C-x b switch buffer    C-x C-b buffer list     C-x k kill buffer     C-x d dired\n"
            "  C-x 2/3 split          C-x o other window      C-x 1 delete others   C-x 0 delete window\n"
            "  C-s / C-r incremental search            M-%% query replace       M-x command\n"
            "  C-/ undo  M-_ redo     C-k kill line   M-d kill word   C-y yank     C-w kill region\n"
            "  C-SPC set mark         C-x C-x exchange mark   C-h ? cheatsheet      M-: eval\n"
            "  TAB indent  M-; comment  M-q fill paragraph    M-! shell command     C-g quit\n"
            "\n"
            "ENVIRONMENT\n"
            "  CEMACS_INIT   path of the init script (default ~/.cemacsrc)\n",
            CEMACS_VERSION);
}

static int print_commands(Editor *ed) {
    for (int i = 0; i < ed->ncmds; i++) {
        printf("%s\t%s\n", ed->cmds[i].name, ed->cmds[i].doc);
    }
    return 0;
}

static int describe_command_cli(Editor *ed, const char *name) {
    Cmd *c = cmd_find(ed, name);
    if (!c) {
        fprintf(stderr, "cemacs: no such command: %s\n", name);
        return 1;
    }
    printf("%s\n  %s\n  source: %s\n", c->name, c->doc[0] ? c->doc : "(no documentation)",
           c->user ? "init script" : "built-in");
    int found = 0;
    for (int i = 0; i < ed->global.n; i++) {
        if (strcmp(ed->global.binds[i].cmd, name) == 0) {
            printf("  bound to: %s\n", ed->global.binds[i].seq);
            found++;
        }
    }
    for (int m = 0; m < ed->nmode_maps; m++) {
        for (int i = 0; i < ed->mode_maps[m].n; i++) {
            if (strcmp(ed->mode_maps[m].binds[i].cmd, name) == 0) {
                printf("  bound to: %s (%s mode)\n", ed->mode_maps[m].binds[i].seq, ed->mode_maps[m].name);
                found++;
            }
        }
    }
    if (!found) printf("  (not bound to any key)\n");
    return 0;
}

static CPLUS_NULLABLE const char *arg_value(const char *a, int *i, int argc, char **argv, const char *opt, bool *missing) {
    size_t ol = strlen(opt);
    if (strncmp(a, opt, ol) == 0 && a[ol] == '=') return a + ol + 1;
    if (strcmp(a, opt) == 0) {
        if (*i + 1 >= argc) {
            *missing = true;
            return NULL;
        }
        (*i)++;
        return argv[*i];
    }
    return NULL;
}

int main(int argc, char **argv) {
    CPLUS_NULLABLE const char *script_path = NULL;
    CPLUS_NULLABLE const char *keys_str = NULL;
    CPLUS_NULLABLE const char *eval_str = NULL;
    CPLUS_NULLABLE const char *init_file = NULL;
    CPLUS_NULLABLE const char *describe_name = NULL;
    CPLUS_NULLABLE const char *mode_opt = NULL;
    bool no_init = false;
    bool selftest = false;
    bool list_cmds = false;
    bool dump_buf = false;
    bool dump_scr = false;
    bool size_set = false;
    const char *files[64];
    int nfiles = 0;
    int sizew = 100;
    int sizeh = 30;

    for (int i = 1; i < argc; i++) {
        char *a = argv[i];
        bool missing = false;
        CPLUS_NULLABLE const char *v = NULL;
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            print_help(stdout);
            return 0;
        } else if (strcmp(a, "--version") == 0 || strcmp(a, "-v") == 0) {
            print_version();
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            selftest = true;
        } else if (strcmp(a, "--list-commands") == 0) {
            list_cmds = true;
        } else if (strcmp(a, "--no-init") == 0) {
            no_init = true;
        } else if (strcmp(a, "--dump-buffer") == 0) {
            dump_buf = true;
        } else if (strcmp(a, "--dump-screen") == 0) {
            dump_scr = true;
        } else if ((v = arg_value(a, &i, argc, argv, "--script", &missing)) != NULL) {
            script_path = v;
        } else if (missing) {
            fprintf(stderr, "cemacs: option requires an argument: %s\n", a);
            return 2;
        } else if ((v = arg_value(a, &i, argc, argv, "--keys", &missing)) != NULL) {
            keys_str = v;
        } else if (missing) {
            fprintf(stderr, "cemacs: option requires an argument: %s\n", a);
            return 2;
        } else if ((v = arg_value(a, &i, argc, argv, "--eval", &missing)) != NULL) {
            eval_str = v;
        } else if (missing) {
            fprintf(stderr, "cemacs: option requires an argument: %s\n", a);
            return 2;
        } else if ((v = arg_value(a, &i, argc, argv, "--init", &missing)) != NULL) {
            init_file = v;
        } else if (missing) {
            fprintf(stderr, "cemacs: option requires an argument: %s\n", a);
            return 2;
        } else if ((v = arg_value(a, &i, argc, argv, "--describe-command", &missing)) != NULL) {
            describe_name = v;
        } else if (missing) {
            fprintf(stderr, "cemacs: option requires an argument: %s\n", a);
            return 2;
        } else if ((v = arg_value(a, &i, argc, argv, "--mode", &missing)) != NULL) {
            mode_opt = v;
        } else if (missing) {
            fprintf(stderr, "cemacs: option requires an argument: %s\n", a);
            return 2;
        } else if ((v = arg_value(a, &i, argc, argv, "--size", &missing)) != NULL) {
            int w = 0, h = 0;
            if (sscanf(v, "%dx%d", &w, &h) != 2 || w < 20 || h < 5 || w > 500 || h > 200) {
                fprintf(stderr, "cemacs: invalid --size '%s' (expected WxH, e.g. 100x30)\n", v);
                return 2;
            }
            sizew = w;
            sizeh = h;
            size_set = true;
        } else if (missing) {
            fprintf(stderr, "cemacs: option requires an argument: %s\n", a);
            return 2;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "cemacs: unknown option: %s (try --help)\n", a);
            return 2;
        } else if (nfiles < 64) {
            files[nfiles++] = a;
        } else {
            fprintf(stderr, "cemacs: too many files\n");
            return 2;
        }
    }
    (void)size_set;

    Editor *ed = (Editor *)xmalloc(sizeof(Editor));
    ed_init(ed);
    ce_register_commands(ed);
    ce_setup_keymaps(ed);
    ed->screen_w = sizew;
    ed->screen_h = sizeh;
    ed->no_init = no_init;

    if (selftest) {
        return run_selftest();
    }

    if (!no_init) {
        char init_path[1024];
        init_path[0] = 0;
        bool explicit_init = false;
        if (init_file) {
            snprintf(init_path, sizeof init_path, "%s", init_file);
            explicit_init = true;
        } else {
            const char *env = getenv("CEMACS_INIT");
            if (env && env[0]) snprintf(init_path, sizeof init_path, "%s", env);
            else {
                const char *home = getenv("HOME");
                snprintf(init_path, sizeof init_path, "%s/.cemacsrc", home ? home : ".");
            }
        }
        char expanded[2048];
        path_expand(init_path, expanded, sizeof expanded);
        if (file_exists(expanded)) {
            CPLUS_NULLABLE char *data = NULL;
            size_t len = 0;
            if (file_read_all(expanded, &data, &len, NULL) != 0) {
                fprintf(stderr, "cemacs: cannot read init file %s\n", expanded);
                if (explicit_init) return 1;
            } else {
                char err[256];
                err[0] = 0;
                lisp_eval_string(ed, data, err, sizeof err);
                free(data);
                if (err[0]) {
                    fprintf(stderr, "cemacs: init error in %s: %s\n", expanded, err);
                    ed_error(ed, "Init error: %s", err);
                    if (explicit_init) return 1;
                }
            }
        } else if (explicit_init) {
            fprintf(stderr, "cemacs: init file not found: %s\n", expanded);
            return 1;
        }
    }

    if (list_cmds) return print_commands(ed);
    if (describe_name) return describe_command_cli(ed, describe_name);
    if (eval_str) {
        char err[256];
        err[0] = 0;
        SVal *v = lisp_eval_string(ed, eval_str, err, sizeof err);
        if (err[0]) {
            fprintf(stderr, "cemacs: eval error: %s\n", err);
            return 1;
        }
        Str out;
        str_init(&out);
        lisp_print_val(&out, v);
        printf("%s\n", out.data ? out.data : "nil");
        str_free(&out);
        return 0;
    }

    int open_rc = 0;
    for (int i = 0; i < nfiles; i++) {
        char err[256];
        err[0] = 0;
        Buffer *b = buf_open_path(ed, files[i], err, sizeof err, NULL);
        if (!b) {
            fprintf(stderr, "cemacs: %s\n", err[0] ? err : "cannot open file");
            open_rc = 1;
            continue;
        }
        if (i == 0 || (nfiles == 1)) ed_show_buffer(ed, b, 0);
    }
    if (mode_opt && cur_buf(ed)) buf_set_mode(cur_buf(ed), mode_opt);

    int script_rc = 0;
    bool have_script = false;
    if (script_path) {
        have_script = true;
        bool failed = false;
        script_rc = script_run_file(ed, script_path, &failed);
        if (failed && script_rc != 2) script_rc = 1;
    }
    if (keys_str) {
        have_script = true;
        feed_keys_line(ed, keys_str);
    }
    if (dump_buf) {
        Buffer *b = cur_buf(ed);
        if (b) {
            if (b->len) fwrite(b->text, 1, b->len, stdout);
            if (b->len == 0 || b->text[b->len - 1] != '\n') printf("\n");
        }
    }
    if (dump_scr) {
        if (!ed->screen) {
            ed->screen = (Screen *)xmalloc(sizeof(Screen));
            screen_init(ed->screen, ed->screen_w, ed->screen_h);
        }
        draw_frame(ed);
        dump_screen_plain(ed);
    }
    if (have_script || dump_buf || dump_scr) {
        return script_rc != 0 ? script_rc : open_rc;
    }

    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "cemacs: interactive mode needs a terminal; use --script, --keys, --eval or --help\n");
        return 2;
    }
    if (ed->echo[0] == 0) {
        ed_message(ed, "cemacs %s — C-h ? help  M-x commands  C-x C-f open  C-x C-c quit", CEMACS_VERSION);
    }
    run_interactive(ed);
    return open_rc;
}
