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

class Driver {
public:
    Shell *sh;
    Interpreter interp;
    LineEditor editor;
    int st_pass;
    int st_fail;

    void init(Shell *v_Shell_sh) {
        this->sh = v_Shell_sh;
        this->interp.init(v_Shell_sh);
        this->editor.init();
        this->st_pass = 0;
        this->st_fail = 0;
    }

    void print_version(void) {
        printf("csh (C+ shell) %s\n", CSH_VERSION);
        printf("POSIX shell with job control and interactive line editing; built with C+.\n");
    }

    int check_complete(const char *text, char *err, size_t errsz, int *incomplete) {
        *incomplete = 0;
        Parser v_Parser_p;
        v_Parser_p.init(this->sh, text);
        int ok = 1;
        for (;;) {
            Node *v_Node_cmd = v_Parser_p.next_command();
            if (!v_Node_cmd) {
                if (v_Parser_p.incomplete) *incomplete = 1;
                else snprintf(err, errsz, "%s", v_Parser_p.errmsg[0] ? v_Parser_p.errmsg : "syntax error");
                ok = 0;
                break;
            }
            v_Node_cmd->fixup_heredocs(&v_Parser_p.lx);
            v_Node_cmd->release();
            if (v_Parser_p.error) {
                if (v_Parser_p.incomplete) *incomplete = 1;
                else snprintf(err, errsz, "%s", v_Parser_p.errmsg);
                ok = 0;
                break;
            }
            if (v_Parser_p.peek()->type == TK_EOF) break;
        }
        v_Parser_p.release();
        return ok;
    }

    int run_text_guarded(const char *text) {
        this->sh->exit_jmp_set = 1;
        if (setjmp(this->sh->exit_jmp) == 0) {
            int st = this->interp.run_text(text, 0);
            this->sh->exit_jmp_set = 0;
            this->sh->last_status = st;
            return st;
        }
        this->sh->exit_jmp_set = 0;
        return this->sh->exit_code;
    }

    void job_control_init(void) {
        Shell *v_Shell_sh = this->sh;
        int tty = open("/dev/tty", O_RDWR);
        if (tty < 0) tty = 0;
        v_Shell_sh->tty_fd = tty;
        signal(SIGINT, SIG_IGN);
        signal(SIGQUIT, SIG_IGN);
        signal(SIGTSTP, SIG_IGN);
        signal(SIGTTIN, SIG_IGN);
        signal(SIGTTOU, SIG_IGN);
        signal(SIGPIPE, SIG_IGN);
        if (tty >= 0 && isatty(tty)) {
            pid_t me = getpid();
            if (getpgrp() != me) {
                if (setpgid(me, me) != 0) { }
            }
            v_Shell_sh->shell_pgid = getpgrp();
            if (tcgetpgrp(tty) != v_Shell_sh->shell_pgid) {
                tcsetpgrp(tty, v_Shell_sh->shell_pgid);
            }
            if (tcgetattr(tty, &v_Shell_sh->shell_tmodes) == 0) v_Shell_sh->have_tmodes = 1;
            v_Shell_sh->job_control = 1;
        }
    }

    int run_interactive(void) {
        Shell *v_Shell_sh = this->sh;
        LineEditor *v_LineEditor_ed = &this->editor;
        for (;;) {
            v_Shell_sh->job_reap(1);
            v_Shell_sh->job_cull_done();
            if (v_Shell_sh->exit_requested) break;
            const char *ps1 = v_Shell_sh->var_get("PS1");
            if (!ps1) ps1 = "csh$ ";
            int cancelled = 0;
            int eof = 0;
            char *line = v_LineEditor_ed->read_line(v_Shell_sh, ps1, &cancelled, &eof);
            if (eof) {
                if (isatty(0)) line_write("\n");
                break;
            }
            if (cancelled) {
                v_Shell_sh->last_status = 130;
                continue;
            }
            if (!line) break;
            if (!line[0]) {
                free(line);
                continue;
            }
            StrBuf v_StrBuf_buf;
            v_StrBuf_buf.init();
            v_StrBuf_buf.add(line);
            for (;;) {
                char err[256];
                int inc = 0;
                if (this->check_complete(v_StrBuf_buf.chars(), err, sizeof(err), &inc)) break;
                if (!inc) {
                    fprintf(stderr, "%s: %s\n", v_Shell_sh->progname(), err);
                    v_StrBuf_buf.clear();
                    break;
                }
                const char *ps2 = v_Shell_sh->var_get("PS2");
                if (!ps2) ps2 = "> ";
                int c2 = 0, e2 = 0;
                char *more = v_LineEditor_ed->read_line(v_Shell_sh, ps2, &c2, &e2);
                if (!more || e2) {
                    fprintf(stderr, "%s: syntax error: unexpected end of file\n", v_Shell_sh->progname());
                    v_StrBuf_buf.clear();
                    break;
                }
                v_StrBuf_buf.fc('\n');
                v_StrBuf_buf.add(more);
                free(more);
            }
            free(line);
            if (v_StrBuf_buf.len() > 0) {
                HistoryBuf *v_HistoryBuf_h = &v_LineEditor_ed->hist;
                HistoryBuf_push(v_HistoryBuf_h, v_StrBuf_buf.chars());
                this->run_text_guarded(v_StrBuf_buf.chars());
            }
            v_StrBuf_buf.release();
            if (v_Shell_sh->exit_requested) break;
        }
        v_LineEditor_ed->hist_save(v_Shell_sh);
        return v_Shell_sh->exit_requested ? v_Shell_sh->exit_code : v_Shell_sh->last_status;
    }

    char *read_whole_fd(int fd) {
        StrBuf v_StrBuf_b;
        v_StrBuf_b.init();
        char tmp[8192];
        for (;;) {
            ssize_t n = read(fd, tmp, sizeof(tmp));
            if (n > 0) v_StrBuf_b.addn(tmp, (size_t)n);
            else if (n == 0) break;
            else if (errno == EINTR) continue;
            else break;
        }
        return v_StrBuf_b.detach();
    }

    /* ---- built-in self test ---- */
    void st_check(int cond, const char *name) {
        if (cond) this->st_pass++;
        else {
            this->st_fail++;
            printf("FAIL: %s\n", name);
        }
    }

    void st_expect_vec(Shell *v_Shell_sh, const char *raw, const char *expect, const char *name) {
        Interpreter *v_Interpreter_in = &this->interp;
        StrVec v_StrVec_v;
        v_StrVec_v.init();
        v_Interpreter_in->expand_word(raw, &v_StrVec_v, 0);
        int ok = 1;
        if (v_StrVec_v.count() == 0) ok = expect[0] == '\0';
        else if (v_StrVec_v.count() == 1) ok = strcmp(v_StrVec_v.at(0), expect) == 0;
        else ok = 0;
        if (!ok) {
            printf("  %s: got %d field(s):", name, v_StrVec_v.count());
            for (int i = 0; i < v_StrVec_v.count(); i++) printf(" [%s]", v_StrVec_v.at(i));
            printf("\n");
        }
        this->st_check(ok, name);
        v_StrVec_v.release();
    }

    void st_expect_count(Shell *v_Shell_sh, const char *raw, int expect, const char *name) {
        StrVec v_StrVec_v;
        v_StrVec_v.init();
        this->interp.expand_word(raw, &v_StrVec_v, 0);
        this->st_check(v_StrVec_v.count() == expect, name);
        v_StrVec_v.release();
    }

    int selftest_run(void) {
        Shell v_Shell_localsh;
        v_Shell_localsh.init("csh");
        Shell *v_Shell_sh = &v_Shell_localsh;
        this->init(v_Shell_sh);
        Interpreter *v_Interpreter_in = &this->interp;
        this->st_expect_vec(v_Shell_sh, "abc", "abc", "literal word");
        this->st_expect_vec(v_Shell_sh, "'a b'", "a b", "single quotes preserve space");
        this->st_expect_vec(v_Shell_sh, "\"a b\"", "a b", "double quotes preserve space");
        this->st_expect_vec(v_Shell_sh, "a\\ b", "a b", "backslash escapes space");
        v_Shell_sh->var_set("x", "hello world");
        this->st_expect_count(v_Shell_sh, "$x", 2, "unquoted var splits on IFS");
        this->st_expect_vec(v_Shell_sh, "\"$x\"", "hello world", "quoted var does not split");
        this->st_expect_vec(v_Shell_sh, "${unsetvar:-fallback}", "fallback", "default value expansion");
        this->st_expect_vec(v_Shell_sh, "${x:+yes}", "yes", "alternative value expansion");
        this->st_expect_vec(v_Shell_sh, "${#x}", "11", "string length expansion");
        this->st_expect_vec(v_Shell_sh, "\"${x#hello}\"", " world", "remove shortest prefix");
        this->st_expect_vec(v_Shell_sh, "\"${x%%world}\"", "hello ", "remove longest suffix");
        this->st_expect_vec(v_Shell_sh, "$((2+3*4))", "14", "arithmetic precedence");
        v_Shell_sh->var_set("n", "7");
        this->st_expect_vec(v_Shell_sh, "$((n*6))", "42", "arithmetic variable");
        this->st_expect_vec(v_Shell_sh, "$((n++))", "7", "arithmetic post increment");
        this->st_expect_vec(v_Shell_sh, "$n", "8", "post increment stored");
        this->st_expect_vec(v_Shell_sh, "$(echo subst)", "subst", "command substitution");
        this->st_expect_vec(v_Shell_sh, "`echo backtick`", "backtick", "backquote substitution");
        const char *home = v_Shell_sh->var_get("HOME");
        if (home && home[0]) {
            StrVec v_StrVec_hv;
            v_StrVec_hv.init();
            v_Interpreter_in->expand_word("~/x", &v_StrVec_hv, 0);
            char *want = csh_asprintf("%s/x", home);
            this->st_check(v_StrVec_hv.count() == 1 && strcmp(v_StrVec_hv.at(0), want) == 0, "tilde expansion");
            free(want);
            v_StrVec_hv.release();
        }
        v_Shell_sh->var_set("IFS", ":");
        v_Shell_sh->var_set("v", "a:b::c");
        StrVec v_StrVec_fv;
        v_StrVec_fv.init();
        v_Interpreter_in->expand_word("$v", &v_StrVec_fv, 0);
        this->st_check(v_StrVec_fv.count() == 4 && strcmp(v_StrVec_fv.at(0), "a") == 0 && strcmp(v_StrVec_fv.at(1), "b") == 0 &&
                       strcmp(v_StrVec_fv.at(2), "") == 0 && strcmp(v_StrVec_fv.at(3), "c") == 0, "IFS non-whitespace splitting");
        v_StrVec_fv.release();
        v_Shell_sh->var_set("IFS", " \t\n");
        v_Shell_sh->var_set("v", "  a   b  ");
        StrVec v_StrVec_fv2;
        v_StrVec_fv2.init();
        v_Interpreter_in->expand_word("$v", &v_StrVec_fv2, 0);
        this->st_check(v_StrVec_fv2.count() == 2 && strcmp(v_StrVec_fv2.at(0), "a") == 0 && strcmp(v_StrVec_fv2.at(1), "b") == 0, "IFS whitespace trimming");
        v_StrVec_fv2.release();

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
                StrVec v_StrVec_gv;
                v_StrVec_gv.init();
                v_Interpreter_in->expand_word(pat, &v_StrVec_gv, 0);
                this->st_check(v_StrVec_gv.count() == 3, "globstar matches three files");
                v_StrVec_gv.release();
                char *pat2 = csh_asprintf("%s/a?.txt", tdir);
                StrVec v_StrVec_gv2;
                v_StrVec_gv2.init();
                v_Interpreter_in->expand_word(pat2, &v_StrVec_gv2, 0);
                this->st_check(v_StrVec_gv2.count() == 2, "glob question mark matches two files");
                v_StrVec_gv2.release();
                char *pat3 = csh_asprintf("%s/'*.txt'", tdir);
                StrVec v_StrVec_gv3;
                v_StrVec_gv3.init();
                v_Interpreter_in->expand_word(pat3, &v_StrVec_gv3, 0);
                this->st_check(v_StrVec_gv3.count() == 1, "quoted glob stays literal");
                v_StrVec_gv3.release();
                free(p1); free(p2); free(p3); free(pat); free(pat2); free(pat3);
            }
            char *rm = csh_asprintf("rm -rf %s", tdir);
            int rc = system(rm);
            (void)rc;
            free(rm);
        }

        {
            const char *src = "if true; then echo yes; else echo no; fi";
            Parser v_Parser_p;
            v_Parser_p.init(v_Shell_sh, src);
            Node *v_Node_n = v_Parser_p.next_command();
            this->st_check(v_Node_n != NULL && v_Node_n->body != NULL && v_Node_n->body->kind == NODE_IF, "parse if statement");
            node_release(v_Node_n);
            v_Parser_p.release();
        }
        {
            const char *src = "for i in 1 2 3; do echo $i; done | cat && echo ok";
            Parser v_Parser_p;
            v_Parser_p.init(v_Shell_sh, src);
            Node *v_Node_n2 = v_Parser_p.next_command();
            this->st_check(v_Node_n2 != NULL && v_Node_n2->body != NULL && v_Node_n2->body->kind == NODE_AND_OR, "parse pipeline and and-or list");
            node_release(v_Node_n2);
            v_Parser_p.release();
        }
        {
            const char *src = "while true; do";
            Parser v_Parser_p;
            v_Parser_p.init(v_Shell_sh, src);
            Node *v_Node_n3 = v_Parser_p.next_command();
            this->st_check(v_Node_n3 == NULL && v_Parser_p.error && v_Parser_p.incomplete, "incomplete input detected");
            node_release(v_Node_n3);
            v_Parser_p.release();
        }
        {
            const char *src = "echo 'unterminated";
            Parser v_Parser_p;
            v_Parser_p.init(v_Shell_sh, src);
            Node *v_Node_n4 = v_Parser_p.next_command();
            this->st_check(v_Node_n4 == NULL && v_Parser_p.error && v_Parser_p.incomplete, "unterminated quote detected");
            node_release(v_Node_n4);
            v_Parser_p.release();
        }

        this->st_check(shell_pattern_match("*.txt", "notes.txt"), "fnmatch literal suffix");
        this->st_check(!shell_pattern_match("*.txt", "notes.md"), "fnmatch rejects mismatch");
        this->st_check(shell_pattern_match("[a-c]?x", "b7x"), "fnmatch character class");

        {
            char *av1[] = {(char *)"test", (char *)"5", (char *)"-gt", (char *)"3"};
            this->st_check(v_Interpreter_in->bi_test(4, av1) == 0, "test integer comparison true");
            char *av2[] = {(char *)"test", (char *)"a", (char *)"=", (char *)"b"};
            this->st_check(v_Interpreter_in->bi_test(4, av2) == 1, "test string comparison false");
            char *av3[] = {(char *)"test", (char *)"-n", (char *)"x"};
            this->st_check(v_Interpreter_in->bi_test(3, av3) == 0, "test -n");
            char *av4[] = {(char *)"test", (char *)"-z", (char *)""};
            this->st_check(v_Interpreter_in->bi_test(3, av4) == 0, "test -z");
        }

        this->run_text_guarded("acc=; for i in 1 2 3; do acc=$acc$i; done");
        this->st_check(v_Shell_sh->var_get("acc") && strcmp(v_Shell_sh->var_get("acc"), "123") == 0, "for loop execution");
        this->run_text_guarded("fn() { local q=7; return 3; }; fn; st=$?");
        this->st_check(v_Shell_sh->var_get("st") && strcmp(v_Shell_sh->var_get("st"), "3") == 0, "function return status");
        this->run_text_guarded("set -- one two three; shift; n=$#; first=$1");
        this->st_check(v_Shell_sh->var_get("n") && strcmp(v_Shell_sh->var_get("n"), "2") == 0 &&
                       v_Shell_sh->var_get("first") && strcmp(v_Shell_sh->var_get("first"), "two") == 0, "shift updates positional parameters");
        this->run_text_guarded("x=$(echo hi); y=${x}there");
        this->st_check(v_Shell_sh->var_get("y") && strcmp(v_Shell_sh->var_get("y"), "hithere") == 0, "command substitution assignment");
        this->run_text_guarded("case foo in bar) r=no;; f*) r=yes;; esac");
        this->st_check(v_Shell_sh->var_get("r") && strcmp(v_Shell_sh->var_get("r"), "yes") == 0, "case pattern matching");

        printf("csh selftest: %d passed, %d failed\n", this->st_pass, this->st_fail);
        return this->st_fail == 0 ? 0 : 1;
    }

    int run(int argc, char **argv) {
        signal(SIGPIPE, SIG_IGN);
        Shell v_Shell_sh;
        v_Shell_sh.init(argc > 0 ? argv[0] : "csh");
        this->init(&v_Shell_sh);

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
                this->print_version();
                return 0;
            }
            if (strcmp(a, "--selftest") == 0) {
                int rc = this->selftest_run();
                return rc;
            }
            if (strcmp(a, "-c") == 0) {
                if (i + 1 >= argc) {
                    v_Shell_sh.error("-c requires an argument");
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
                    else if (*p == 'c') { }
                    else if (strchr("euxvnfCa", *p)) {
                        char single[2];
                        single[0] = *p;
                        single[1] = '\0';
                        v_Shell_sh.opt_set_named(single, 1);
                    } else {
                        v_Shell_sh.error("invalid option: -%c", *p);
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
                        v_Shell_sh.opt_set_named(single, 0);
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

        if (have_cmd) {
            if (arg_start < argc) {
                free(v_Shell_sh.argv0);
                v_Shell_sh.argv0 = csh_strdup(argv[arg_start]);
                v_Shell_sh.pos_set(argv + arg_start + 1, argc - arg_start - 1);
            } else {
                v_Shell_sh.pos_set(argv + argc, 0);
            }
        } else if (have_script) {
            free(v_Shell_sh.argv0);
            v_Shell_sh.argv0 = csh_strdup(script_file);
            if (arg_start < argc) v_Shell_sh.pos_set(argv + arg_start, argc - arg_start);
        } else {
            if (arg_start < argc) v_Shell_sh.pos_set(argv + arg_start, argc - arg_start);
        }

        int interactive = force_interactive || (!have_cmd && !have_script && !read_stdin && isatty(0));
        v_Shell_sh.interactive = interactive;
        if (interactive && isatty(0)) this->job_control_init();

        int status = 0;
        if (have_cmd) {
            status = this->run_text_guarded(cmd_string);
        } else if (have_script) {
            int fd = open(script_file, O_RDONLY);
            if (fd < 0) {
                v_Shell_sh.error("%s: %s", script_file, strerror(errno));
                return 127;
            }
            char *text = this->read_whole_fd(fd);
            close(fd);
            status = this->run_text_guarded(text);
            free(text);
        } else if (interactive) {
            status = this->run_interactive();
        } else {
            if (read_stdin || !isatty(0)) {
                char *text = this->read_whole_fd(0);
                status = this->run_text_guarded(text);
                free(text);
            } else {
                status = this->run_interactive();
            }
        }
        if (v_Shell_sh.have_tmodes && v_Shell_sh.tty_fd >= 0 && v_Shell_sh.job_control) {
            tcsetattr(v_Shell_sh.tty_fd, TCSANOW, &v_Shell_sh.shell_tmodes);
        }
        fflush(stdout);
        fflush(stderr);
        int final_code = v_Shell_sh.exit_requested ? v_Shell_sh.exit_code : status;
        _exit(final_code);
        return final_code;
    }
};

int main(int argc, char **argv) {
    Driver v_Driver_d;
    v_Driver_d.init((Shell *)0);
    return v_Driver_d.run(argc, argv);
}
