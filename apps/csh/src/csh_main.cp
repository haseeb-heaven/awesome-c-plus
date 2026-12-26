/* csh — a POSIX-compatible command shell written in C+.
 *
 * csh_main.cp: command line interface, script/file execution, the interactive
 * read-eval loop and the built-in self test.
 */
#include "csh_line.hp"

static const char *CSH_USAGE =
    "Usage: csh [options] [script_file [args...]]\n"
    "       csh [options] -c command_string [command_name [args...]]\n"
    "       csh [options] -s [args...]\n"
    "\n"
    "Options:\n"
    "  -c STRING     execute STRING as a shell command\n"
    "  -s            read commands from standard input\n"
    "  -i            force interactive mode\n"
    "  -e            exit on the first command that fails (errexit)\n"
    "  -u            treat unset variables as an error (nounset)\n"
    "  -x            trace commands before execution (xtrace)\n"
    "  -v            verbose (accepted; input is not echoed in this build)\n"
    "  -n            read commands without executing them (noexec)\n"
    "  -f            disable pathname expansion (noglob)\n"
    "  -C            do not overwrite existing files with > (noclobber)\n"
    "  -a            export all variables assigned (allexport)\n"
    "  -h, --help    show this help text\n"
    "  --version     print version information\n"
    "  --selftest    run the built-in unit self test\n"
    "\n"
    "Scripts run by csh start with:  #!/usr/bin/env csh\n";

static void print_version(void) {
    printf("csh (C+ shell) %s\n", CSH_VERSION);
    printf("POSIX shell with job control and interactive line editing; built with C+.\n");
}

/* ---- interactive support ---- */
static int check_complete(Shell *sh, const char *text, char *err, size_t errsz, int *incomplete) {
    *incomplete = 0;
    Parser p;
    memset(&p, 0, sizeof(p));
    lx_init(&p.lx, sh, text);
    int ok = 1;
    for (;;) {
        Node *cmd = parse_next_command(&p);
        if (!cmd) {
            if (p.incomplete) *incomplete = 1;
            else snprintf(err, errsz, "%s", p.errmsg[0] ? p.errmsg : "syntax error");
            ok = 0;
            break;
        }
        fixup_heredocs(cmd, &p.lx);
        free_node(cmd);
        if (p.error) {
            if (p.incomplete) *incomplete = 1;
            else snprintf(err, errsz, "%s", p.errmsg);
            ok = 0;
            break;
        }
        if (p_peek(&p)->type == TK_EOF) break;
    }
    p_clear_ahead(&p);
    lx_free(&p.lx);
    return ok;
}

static int run_text_guarded(Shell *sh, const char *text) {
    sh->exit_jmp_set = 1;
    if (setjmp(sh->exit_jmp) == 0) {
        int st = csh_run_text(sh, text, 0);
        sh->exit_jmp_set = 0;
        sh->last_status = st;
        return st;
    }
    sh->exit_jmp_set = 0;
    return sh->exit_code;
}

static void job_control_init(Shell *sh) {
    int tty = open("/dev/tty", O_RDWR);
    if (tty < 0) tty = 0;
    sh->tty_fd = tty;
    signal(SIGINT, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);
    signal(SIGTTOU, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    if (tty >= 0 && isatty(tty)) {
        pid_t me = getpid();
        if (getpgrp() != me) {
            if (setpgid(me, me) != 0) { /* already a leader or not allowed */ }
        }
        sh->shell_pgid = getpgrp();
        if (tcgetpgrp(tty) != sh->shell_pgid) {
            tcsetpgrp(tty, sh->shell_pgid);
        }
        if (tcgetattr(tty, &sh->shell_tmodes) == 0) sh->have_tmodes = 1;
        sh->job_control = 1;
    }
}

static int run_interactive(Shell *sh) {
    hist_init();
    for (;;) {
        job_reap(sh, 1);
        job_cull_done(sh);
        if (sh->exit_requested) break;
        const char *ps1 = var_get(sh, "PS1");
        if (!ps1) ps1 = "csh$ ";
        int cancelled = 0;
        int eof = 0;
        char *line = line_edit(sh, ps1, &cancelled, &eof);
        if (eof) {
            if (isatty(0)) line_write("\n");
            break;
        }
        if (cancelled) {
            sh->last_status = 130;
            continue;
        }
        if (!line) break;
        if (!line[0]) {
            free(line);
            continue;
        }
        StrBuf buf;
        sb_init(&buf);
        sb_add(&buf, line);
        for (;;) {
            char err[256];
            int inc = 0;
            if (check_complete(sh, buf.data, err, sizeof(err), &inc)) break;
            if (!inc) {
                fprintf(stderr, "%s: %s\n", csh_progname(), err);
                buf.len = 0;
                break;
            }
            const char *ps2 = var_get(sh, "PS2");
            if (!ps2) ps2 = "> ";
            int c2 = 0, e2 = 0;
            char *more = line_edit(sh, ps2, &c2, &e2);
            if (!more || e2) {
                fprintf(stderr, "%s: syntax error: unexpected end of file\n", csh_progname());
                buf.len = 0;
                break;
            }
            sb_fc(&buf, '\n');
            sb_add(&buf, more);
            free(more);
        }
        free(line);
        if (buf.len > 0) {
            hist_push(buf.data);
            run_text_guarded(sh, buf.data);
        }
        sb_free(&buf);
        if (sh->exit_requested) break;
    }
    hist_save(sh);
    return sh->exit_requested ? sh->exit_code : sh->last_status;
}

static char *read_whole_fd(int fd) {
    StrBuf b;
    sb_init(&b);
    char tmp[8192];
    for (;;) {
        ssize_t n = read(fd, tmp, sizeof(tmp));
        if (n > 0) sb_addn(&b, tmp, (size_t)n);
        else if (n == 0) break;
        else if (errno == EINTR) continue;
        else break;
    }
    return sb_detach(&b);
}

/* ---- built-in self test ---- */
static int st_pass = 0;
static int st_fail = 0;

static void st_check(int cond, const char *name) {
    if (cond) st_pass++;
    else {
        st_fail++;
        printf("FAIL: %s\n", name);
    }
}

static void st_expect_vec(Shell *sh, const char *raw, const char *expect, const char *name) {
    StrVec v;
    sv_init(&v);
    expand_word(sh, raw, &v, 0);
    int ok = 1;
    if (v.count == 0) ok = expect[0] == '\0';
    else if (v.count == 1) ok = strcmp(v.items[0], expect) == 0;
    else ok = 0;
    if (!ok) {
        printf("  %s: got %d field(s):", name, v.count);
        for (int i = 0; i < v.count; i++) printf(" [%s]", v.items[i]);
        printf("\n");
    }
    st_check(ok, name);
    sv_free(&v);
}

static void st_expect_count(Shell *sh, const char *raw, int expect, const char *name) {
    StrVec v;
    sv_init(&v);
    expand_word(sh, raw, &v, 0);
    st_check(v.count == expect, name);
    sv_free(&v);
}

static int selftest_run(void) {
    Shell *sh = (Shell *)csh_xmalloc(sizeof(Shell));
    shell_init(sh, "csh");
    /* expansion basics */
    st_expect_vec(sh, "abc", "abc", "literal word");
    st_expect_vec(sh, "'a b'", "a b", "single quotes preserve space");
    st_expect_vec(sh, "\"a b\"", "a b", "double quotes preserve space");
    st_expect_vec(sh, "a\\ b", "a b", "backslash escapes space");
    var_set(sh, "x", "hello world");
    st_expect_count(sh, "$x", 2, "unquoted var splits on IFS");
    st_expect_vec(sh, "\"$x\"", "hello world", "quoted var does not split");
    st_expect_vec(sh, "${unsetvar:-fallback}", "fallback", "default value expansion");
    st_expect_vec(sh, "${x:+yes}", "yes", "alternative value expansion");
    st_expect_vec(sh, "${#x}", "11", "string length expansion");
    st_expect_vec(sh, "\"${x#hello}\"", " world", "remove shortest prefix");
    st_expect_vec(sh, "\"${x%%world}\"", "hello ", "remove longest suffix");
    st_expect_vec(sh, "$((2+3*4))", "14", "arithmetic precedence");
    var_set(sh, "n", "7");
    st_expect_vec(sh, "$((n*6))", "42", "arithmetic variable");
    st_expect_vec(sh, "$((n++))", "7", "arithmetic post increment");
    st_expect_vec(sh, "$n", "8", "post increment stored");
    st_expect_vec(sh, "$(echo subst)", "subst", "command substitution");
    st_expect_vec(sh, "`echo backtick`", "backtick", "backquote substitution");
    const char *home = var_get(sh, "HOME");
    if (home && home[0]) {
        StrVec hv;
        sv_init(&hv);
        expand_word(sh, "~/x", &hv, 0);
        char *want = csh_asprintf("%s/x", home);
        st_check(hv.count == 1 && strcmp(hv.items[0], want) == 0, "tilde expansion");
        free(want);
        sv_free(&hv);
    }
    /* field splitting */
    var_set(sh, "IFS", ":");
    var_set(sh, "v", "a:b::c");
    StrVec fv;
    sv_init(&fv);
    expand_word(sh, "$v", &fv, 0);
    st_check(fv.count == 4 && strcmp(fv.items[0], "a") == 0 && strcmp(fv.items[1], "b") == 0 &&
             strcmp(fv.items[2], "") == 0 && strcmp(fv.items[3], "c") == 0, "IFS non-whitespace splitting");
    sv_free(&fv);
    var_set(sh, "IFS", " \t\n");
    var_set(sh, "v", "  a   b  ");
    sv_init(&fv);
    expand_word(sh, "$v", &fv, 0);
    st_check(fv.count == 2 && strcmp(fv.items[0], "a") == 0 && strcmp(fv.items[1], "b") == 0, "IFS whitespace trimming");
    sv_free(&fv);

    /* globbing */
    char tmpl[] = "/tmp/csh-selftest-XXXXXX";
    char *tdir = mkdtemp(tmpl);
    if (tdir) {
        char cwd[4096];
        if (getcwd(cwd, sizeof(cwd))) {
            char *p1 = csh_asprintf("%s/a1.txt", tdir);
            char *p2 = csh_asprintf("%s/a2.txt", tdir);
            char *p3 = csh_asprintf("%s/b1.txt", tdir);
            FILE *f = fopen(p1, "w"); if (f) fclose(f);
            f = fopen(p2, "w"); if (f) fclose(f);
            f = fopen(p3, "w"); if (f) fclose(f);
            char *pat = csh_asprintf("%s/*.txt", tdir);
            StrVec gv;
            sv_init(&gv);
            expand_word(sh, pat, &gv, 0);
            st_check(gv.count == 3, "globstar matches three files");
            sv_free(&gv);
            char *pat2 = csh_asprintf("%s/a?.txt", tdir);
            sv_init(&gv);
            expand_word(sh, pat2, &gv, 0);
            st_check(gv.count == 2, "glob question mark matches two files");
            sv_free(&gv);
            char *pat3 = csh_asprintf("%s/'*.txt'", tdir);
            sv_init(&gv);
            expand_word(sh, pat3, &gv, 0);
            st_check(gv.count == 1, "quoted glob stays literal");
            sv_free(&gv);
            free(p1); free(p2); free(p3); free(pat); free(pat2); free(pat3);
        }
        /* cleanup */
        char *rm = csh_asprintf("rm -rf %s", tdir);
        int rc = system(rm);
        (void)rc;
        free(rm);
    }

    /* parser */
    {
        const char *src = "if true; then echo yes; else echo no; fi";
        Parser p;
        memset(&p, 0, sizeof(p));
        lx_init(&p.lx, sh, src);
        Node *n = parse_next_command(&p);
        st_check(n != NULL && n->body != NULL && n->body->kind == NODE_IF, "parse if statement");
        free_node(n);
        p_clear_ahead(&p);
        lx_free(&p.lx);
    }
    {
        const char *src = "for i in 1 2 3; do echo $i; done | cat && echo ok";
        Parser p;
        memset(&p, 0, sizeof(p));
        lx_init(&p.lx, sh, src);
        Node *n2 = parse_next_command(&p);
        st_check(n2 != NULL && n2->body != NULL && n2->body->kind == NODE_AND_OR, "parse pipeline and and-or list");
        free_node(n2);
        p_clear_ahead(&p);
        lx_free(&p.lx);
    }
    {
        const char *src = "while true; do";
        Parser p;
        memset(&p, 0, sizeof(p));
        lx_init(&p.lx, sh, src);
        Node *n3 = parse_next_command(&p);
        st_check(n3 == NULL && p.error && p.incomplete, "incomplete input detected");
        free_node(n3);
        p_clear_ahead(&p);
        lx_free(&p.lx);
    }
    {
        const char *src = "echo 'unterminated";
        Parser p;
        memset(&p, 0, sizeof(p));
        lx_init(&p.lx, sh, src);
        Node *n4 = parse_next_command(&p);
        st_check(n4 == NULL && p.error && p.incomplete, "unterminated quote detected");
        free_node(n4);
        p_clear_ahead(&p);
        lx_free(&p.lx);
    }

    /* pattern matching */
    st_check(shell_pattern_match("*.txt", "notes.txt"), "fnmatch literal suffix");
    st_check(!shell_pattern_match("*.txt", "notes.md"), "fnmatch rejects mismatch");
    st_check(shell_pattern_match("[a-c]?x", "b7x"), "fnmatch character class");

    /* test builtin */
    {
        char *av1[] = {"test", "5", "-gt", "3"};
        st_check(bi_test(sh, 4, av1) == 0, "test integer comparison true");
        char *av2[] = {"test", "a", "=", "b"};
        st_check(bi_test(sh, 4, av2) == 1, "test string comparison false");
        char *av3[] = {"test", "-n", "x"};
        st_check(bi_test(sh, 3, av3) == 0, "test -n");
        char *av4[] = {"test", "-z", ""};
        st_check(bi_test(sh, 3, av4) == 0, "test -z");
    }

    /* execution */
    run_text_guarded(sh, "acc=; for i in 1 2 3; do acc=$acc$i; done");
    st_check(var_get(sh, "acc") && strcmp(var_get(sh, "acc"), "123") == 0, "for loop execution");
    run_text_guarded(sh, "fn() { local q=7; return 3; }; fn; st=$?");
    st_check(var_get(sh, "st") && strcmp(var_get(sh, "st"), "3") == 0, "function return status");
    run_text_guarded(sh, "set -- one two three; shift; n=$#; first=$1");
    st_check(var_get(sh, "n") && strcmp(var_get(sh, "n"), "2") == 0 &&
             var_get(sh, "first") && strcmp(var_get(sh, "first"), "two") == 0, "shift updates positional parameters");
    run_text_guarded(sh, "x=$(echo hi); y=${x}there");
    st_check(var_get(sh, "y") && strcmp(var_get(sh, "y"), "hithere") == 0, "command substitution assignment");
    run_text_guarded(sh, "case foo in bar) r=no;; f*) r=yes;; esac");
    st_check(var_get(sh, "r") && strcmp(var_get(sh, "r"), "yes") == 0, "case pattern matching");

    printf("csh selftest: %d passed, %d failed\n", st_pass, st_fail);
    return st_fail == 0 ? 0 : 1;
}

/* ---- main ---- */
int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    Shell *sh = (Shell *)csh_xmalloc(sizeof(Shell));
    shell_init(sh, argc > 0 ? argv[0] : "csh");

    const char *cmd_string = "";
    const char *script_file = "";
    int have_cmd = 0;
    int have_script = 0;
    int force_interactive = 0;
    int read_stdin = 0;
    int arg_start = argc;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            fputs(CSH_USAGE, stdout);
            return 0;
        }
        if (strcmp(a, "--version") == 0) {
            print_version();
            return 0;
        }
        if (strcmp(a, "--selftest") == 0) {
            int rc = selftest_run();
            return rc;
        }
        if (strcmp(a, "-c") == 0) {
            if (i + 1 >= argc) {
                csh_err_msg("-c requires an argument");
                return 2;
            }
            cmd_string = argv[++i];
            have_cmd = 1;
            arg_start = i + 1;
            break;
        }
        if (strcmp(a, "--") == 0) {
            i++;
            arg_start = i;
            if (i < argc) { script_file = argv[i++]; have_script = 1; }
            arg_start = i;
            break;
        }
        if (a[0] == '-' && a[1] != '\0') {
            for (const char *p = a + 1; *p; p++) {
                if (*p == 'i') force_interactive = 1;
                else if (*p == 's') read_stdin = 1;
                else if (*p == 'c') { /* handled above only as separate arg */ }
                else if (strchr("euxvnfCa", *p)) {
                    char single[2];
                    single[0] = *p;
                    single[1] = '\0';
                    opt_set_named(sh, single, 1);
                } else {
                    csh_err_msg("invalid option: -%c", *p);
                    fputs(CSH_USAGE, stderr);
                    return 2;
                }
            }
            continue;
        }
        if (a[0] == '+' && a[1] != '\0') {
            for (const char *p = a + 1; *p; p++) {
                if (strchr("euxvnfCa", *p)) {
                    char single[2];
                    single[0] = *p;
                    single[1] = '\0';
                    opt_set_named(sh, single, 0);
                }
            }
            continue;
        }
        if (read_stdin) {
            arg_start = i;
            break;
        }
        script_file = a;
        have_script = 1;
        arg_start = i + 1;
        break;
    }
    if (have_cmd) arg_start = i + 1;

    /* positional parameters */
    if (have_cmd) {
        if (arg_start < argc) {
            free(sh->argv0);
            sh->argv0 = csh_strdup(argv[arg_start]);
            pos_set(sh, argv + arg_start + 1, argc - arg_start - 1);
        } else {
            pos_set(sh, argv + argc, 0);
        }
    } else if (have_script) {
        if (have_script) {
            free(sh->argv0);
            sh->argv0 = csh_strdup(script_file);
        }
        if (arg_start < argc) pos_set(sh, argv + arg_start, argc - arg_start);
    } else {
        if (arg_start < argc) pos_set(sh, argv + arg_start, argc - arg_start);
    }

    int interactive = force_interactive || (!have_cmd && !have_script && !read_stdin && isatty(0));
    sh->interactive = interactive;
    if (interactive && isatty(0)) job_control_init(sh);

    int status = 0;
    if (have_cmd) {
        status = run_text_guarded(sh, cmd_string);
    } else if (have_script) {
        int fd = open(script_file, O_RDONLY);
        if (fd < 0) {
            csh_err_msg("%s: %s", script_file, strerror(errno));
            return 127;
        }
        char *text = read_whole_fd(fd);
        close(fd);
        status = run_text_guarded(sh, text);
        free(text);
    } else if (interactive) {
        status = run_interactive(sh);
    } else {
        if (read_stdin || !isatty(0)) {
            /* check if stdin has data; if a terminal was forced non-interactive, read anyway */
            char *text = read_whole_fd(0);
            status = run_text_guarded(sh, text);
            free(text);
        } else {
            status = run_interactive(sh);
        }
    }
    if (sh->have_tmodes && sh->tty_fd >= 0 && sh->job_control) {
        tcsetattr(sh->tty_fd, TCSANOW, &sh->shell_tmodes);
    }
    fflush(stdout);
    fflush(stderr);
    int final_code = sh->exit_requested ? sh->exit_code : status;
    _exit(final_code);
    return final_code;
}
