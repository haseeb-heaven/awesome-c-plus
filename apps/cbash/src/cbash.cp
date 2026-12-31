/* cbash: a Bash-inspired shell written in Modern C+.
 *
 * Arrays, brace expansion, arithmetic, [[ ]] conditionals, functions with
 * local, printf, here-strings, process substitution, parameter expansion,
 * history, tab completion, traps, readline-style editing and a programmable
 * prompt. See apps/cbash/README.md for the full feature and compatibility
 * matrix. */
#include "cplus/cplus.h"
#include <cplus/vector.h>
#include <cplus/string.h>
#include <cplus/map.h>
#include <cplus/set.h>
#include <cplus/span.h>
#include "stdlib/string.hp"
#include "cb_core.hp"
#include "cb_ast.hp"
#include "cb_arith.hp"
#include "cb_expand.hp"
#include "cb_exec.hp"
#include "cb_builtins.hp"
#include "cb_line.hp"

#define CBASH_VERSION_STR "1.1.0"

static const char *CBASH_HELP =
"cbash — a Bash-inspired shell written in Modern C+\n"
"\n"
"Usage: cbash [options] [script-file [arguments...]]\n"
"       cbash [options] -c command [arguments...]\n"
"\n"
"Options:\n"
"  -c command       execute command string and exit\n"
"  -i               force interactive mode (line editing, completion, history)\n"
"  -n               read commands but do not execute them (syntax check)\n"
"  -e               exit on the first failing command (errexit)\n"
"  -u               treat unset variables as an error (nounset)\n"
"  -x               print expanded commands before running them (xtrace)\n"
"  -o pipefail      a pipeline fails when any stage fails\n"
"  -s               read commands from standard input\n"
"  --norc           do not read ~/.cbashrc when interactive\n"
"  --rcfile FILE    read FILE instead of ~/.cbashrc\n"
"  --dump-ast       parse the -c string or script and print the AST summary\n"
"  --selftest       run the built-in self tests and exit\n"
"  --version        print the version and exit\n"
"  -h, --help       show this help\n"
"\n"
"Features: arrays (indexed + associative), brace expansion, $(( )) arithmetic,\n"
"[[ ]] conditionals, functions with local, printf, here-strings and here-docs,\n"
"process substitution, parameter expansion, history, tab completion, traps,\n"
"readline-style editing and a programmable prompt.\n";

/* ------------------------------------------------------------------ */
/* Self test                                                           */
/* ------------------------------------------------------------------ */

typedef struct CbSelfTest {
    int passed;
    int failed;
} CbSelfTest;

static void cb_st_check(CbSelfTest *t, int cond, const char *name) {
    if (cond) {
        t->passed++;
    } else {
        t->failed++;
        printf("FAIL: %s\n", name);
    }
}

static int cb_st_expand_one(CbShell *sh, const char *raw, const char *expect,
                            CbSelfTest *t, const char *name) {
    char * CPLUS_NULLABLE out = (char *)0;
    char err[256];
    int rc = cb_expand_one(sh, raw, 0, &out, err, sizeof(err));
    if (rc != 0) {
        t->failed++;
        printf("FAIL: %s (error: %s)\n", name, err);
        return 0;
    }
    int ok = strcmp(out, expect) == 0;
    if (!ok) {
        t->failed++;
        printf("FAIL: %s (got `%s', want `%s')\n", name, out, expect);
    } else {
        t->passed++;
    }
    cb_release_ptr(out);
    return ok;
}

static int cb_selftest(CbShell *sh) {
    CbSelfTest t;
    t.passed = 0;
    t.failed = 0;
    /* pattern matching */
    cb_st_check(&t, cb_pat_match("*.cp", "main.cp"), "pat star suffix");
    cb_st_check(&t, !cb_pat_match("*.cp", "main.hp"), "pat star reject");
    cb_st_check(&t, cb_pat_match("c?wk", "cawk") && !cb_pat_match("c?wk", "cawk2"), "pat question");
    cb_st_check(&t, cb_pat_match("[a-c]x", "bx"), "pat class range");
    cb_st_check(&t, !cb_pat_match("[!a-c]x", "bx"), "pat negated class");
    cb_st_check(&t, cb_pat_match("a\\*b", "a*b"), "pat escaped star");
    cb_st_check(&t, !cb_pat_match("a\\*b", "axb"), "pat escaped star reject");

    /* arithmetic */
    long long v = 0;
    char err[128];
    cb_st_check(&t, cb_arith_eval(sh, "1 + 2 * 3", &v, err, sizeof(err)) == 0 && v == 7,
                "arith precedence");
    cb_st_check(&t, cb_arith_eval(sh, "(1 + 2) * 3", &v, err, sizeof(err)) == 0 && v == 9,
                "arith parens");
    cb_st_check(&t, cb_arith_eval(sh, "10 / 3", &v, err, sizeof(err)) == 0 && v == 3,
                "arith division");
    cb_st_check(&t, cb_arith_eval(sh, "2 ** 10", &v, err, sizeof(err)) == 0 && v == 1024,
                "arith power");
    cb_st_check(&t, cb_arith_eval(sh, "1 << 4", &v, err, sizeof(err)) == 0 && v == 16,
                "arith shift");
    cb_st_check(&t, cb_arith_eval(sh, "5 > 3 && 2 < 4", &v, err, sizeof(err)) == 0 && v == 1,
                "arith logic");
    cb_st_check(&t, cb_arith_eval(sh, "0x10 + 010", &v, err, sizeof(err)) == 0 && v == 24,
                "arith hex/octal");
    cb_st_check(&t, cb_arith_eval(sh, "i = 5, i += 3, i", &v, err, sizeof(err)) == 0 && v == 8,
                "arith assignment");
    cb_st_check(&t, cb_arith_eval(sh, "1 / 0", &v, err, sizeof(err)) != 0,
                "arith divide by zero");
    cb_st_check(&t, cb_arith_eval(sh, "1 +", &v, err, sizeof(err)) != 0,
                "arith syntax error");

    /* brace expansion */
    CbStrs br = CbStrs();
    br.init();
    cb_brace_expand("a{b,c}d", &br);
    cb_st_check(&t, br.len() == 2u && strcmp(br.get(0), "abd") == 0 &&
                        strcmp(br.get(1), "acd") == 0,
                "brace list");
    br.free_all();
    br.free_all();
    cb_brace_expand("{1..5}", &br);
    cb_st_check(&t, br.len() == 5u && strcmp(br.get(4), "5") == 0, "brace range");
    br.free_all();
    br.free_all();
    cb_brace_expand("x{1..7..2}y", &br);
    cb_st_check(&t, br.len() == 4u && strcmp(br.get(0), "x1y") == 0 &&
                        strcmp(br.get(3), "x7y") == 0,
                "brace range step");
    br.free_all();
    br.free_all();
    cb_brace_expand("{a,b}{1,2}", &br);
    cb_st_check(&t, br.len() == 4u && strcmp(br.get(3), "b2") == 0,
                "brace cartesian");
    br.free_all();

    /* parameter expansion */
    CbVar *xv = sh->get_var("ST_X");
    cb_release_ptr(xv->value);
    xv->value = cb_xstrdup("hello world");
    xv->is_set = 1;
    cb_st_expand_one(sh, "${ST_X}", "hello world", &t, "param plain");
    cb_st_expand_one(sh, "${#ST_X}", "11", &t, "param length");
    cb_st_expand_one(sh, "${ST_X:-def}", "hello world", &t, "param default set");
    cb_st_expand_one(sh, "${ST_NOPE:-def}", "def", &t, "param default unset");
    cb_st_expand_one(sh, "${ST_NOPE:-a b}", "a b", &t, "param default word");
    cb_st_expand_one(sh, "${ST_X//o/0}", "hell0 w0rld", &t, "param replace all");
    cb_st_expand_one(sh, "${ST_X/o/0}", "hell0 world", &t, "param replace first");
    cb_st_expand_one(sh, "${ST_X#hello }", "world", &t, "param remove prefix");
    cb_st_expand_one(sh, "${ST_X%% *}", "hello", &t, "param remove suffix");
    cb_st_expand_one(sh, "${ST_X:0:5}", "hello", &t, "param substring");
    cb_st_expand_one(sh, "${ST_X: -5}", "world", &t, "param negative offset");
    cb_st_expand_one(sh, "${ST_X^^}", "HELLO WORLD", &t, "param uppercase");
    cb_st_expand_one(sh, "${ST_X^}", "Hello world", &t, "param first upper");
    cb_st_expand_one(sh, "${#ST_X}!", "11!", &t, "param length literal");

    /* arrays */
    CbVar *av = sh->get_var("ST_ARR");
    cb_release_ptr(av->value);
    av->value = cb_xstrdup("one");
    av->kind = CB_VAR_INDEXED;
    av->elems_push("one");
    av->elems_push("two");
    av->elems_push("three");
    av->is_set = 1;
    cb_st_expand_one(sh, "${ST_ARR[1]}", "two", &t, "array index");
    cb_st_expand_one(sh, "${ST_ARR[@]}", "one two three", &t, "array all");
    cb_st_expand_one(sh, "${#ST_ARR[@]}", "3", &t, "array count");
    cb_st_expand_one(sh, "${ST_ARR[*]:1:2}", "two three", &t, "array slice");
    cb_st_expand_one(sh, "${ST_ARR[-1]}", "three", &t, "array negative index");
    CbVar *mv = sh->get_var("ST_MAP");
    mv->kind = CB_VAR_ASSOC;
    mv->keys_push("alpha");
    mv->vals_push("1");
    mv->keys_push("beta");
    mv->vals_push("2");
    cb_release_ptr(mv->value);
    mv->value = cb_xstrdup("");
    mv->is_set = 1;
    cb_st_expand_one(sh, "${ST_MAP[beta]}", "2", &t, "assoc lookup");
    cb_st_expand_one(sh, "${#ST_MAP[@]}", "2", &t, "assoc count");

    /* splitting */
    CbStrs fields = CbStrs();
    fields.init();
    if (cb_expand_word(sh, "$ST_X", EXP_SPLIT | EXP_GLOB, &fields, err,
                       sizeof(err)) == 0)
        cb_st_check(&t, fields.len() == 2u, "word splitting");
    else
        cb_st_check(&t, 0, "word splitting");
    fields.free_all();
    fields.free_all();
    if (cb_expand_word(sh, "\"$ST_X\"", EXP_SPLIT | EXP_GLOB, &fields, err,
                       sizeof(err)) == 0)
        cb_st_check(&t, fields.len() == 1u, "quoted no split");
    else
        cb_st_check(&t, 0, "quoted no split");
    fields.free_all();

    /* arithmetic expansion through the expander */
    cb_st_expand_one(sh, "$((6 * 7))", "42", &t, "arith expansion");
    cb_st_expand_one(sh, "$((ST_NUM = 9))-$ST_NUM", "9-9", &t, "arith assign var");

    /* pathname globbing */
    fields.free_all();
    fields.init();
    const char *globpat = "apps/cbash/src/cb_*.hp";
    if (access("apps/cbash/src", F_OK) != 0)
        globpat = "src/cb_*.hp";
    if (cb_expand_word(sh, globpat, EXP_SPLIT | EXP_GLOB,
                       &fields, err, sizeof(err)) == 0)
        cb_st_check(&t, fields.len() >= 5u, "glob matches source files");
    else
        cb_st_check(&t, 0, "glob matches source files");
    fields.free_all();

    printf("cbash selftest: %d passed, %d failed\n", t.passed, t.failed);
    return t.failed == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* AST dump (for tests / debugging)                                    */
/* ------------------------------------------------------------------ */

static const char *cb_kind_name(int k) {
    switch (k) {
        case NODE_SIMPLE: return "simple";
        case NODE_LIST: return "list";
        case NODE_PIPE: return "pipe";
        case NODE_ANDOR: return "andor";
        case NODE_SUBSHELL: return "subshell";
        case NODE_GROUP: return "group";
        case NODE_IF: return "if";
        case NODE_IFBRANCH: return "ifbranch";
        case NODE_WHILE: return "while";
        case NODE_FOR: return "for";
        case NODE_FORARITH: return "forarith";
        case NODE_CASE: return "case";
        case NODE_CASEITEM: return "caseitem";
        case NODE_FUNC: return "func";
        case NODE_ARITH: return "arith";
        case NODE_COND: return "cond";
        default: return "?";
    }
}

static void cb_dump_node(CbNode *n, int depth) {
    for (CbNode *c = n; c != (CbNode *)0; c = c->next) {
        for (int i = 0; i < depth; i++)
            printf("  ");
        printf("%s", cb_kind_name(c->kind));
        if (c->name != (char *)0)
            printf(" name=%s", c->name);
        if (c->text != (char *)0)
            printf(" text=%s", c->text);
        for (size_t i = 0; i < c->words_len(); i++)
            printf(" [%s]", c->words_get(i));
        printf("\n");
        if (c->kind == NODE_LIST)
            cb_dump_node(c->a, depth + 1);
        else {
            if (c->a != (CbNode *)0)
                cb_dump_node(c->a, depth + 1);
            if (c->b != (CbNode *)0)
                cb_dump_node(c->b, depth + 1);
            if (c->c != (CbNode *)0)
                cb_dump_node(c->c, depth + 1);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Environment and defaults                                            */
/* ------------------------------------------------------------------ */

static void cb_shell_import_env(CbShell *sh) {
    char **e = environ;
    if (e == (char **)0)
        return;
    for (int i = 0; e[i] != (char *)0; i++) {
        const char *eq = strchr(e[i], '=');
        if (eq == (const char *)0)
            continue;
        char *name = cb_xstrndup(e[i], (size_t)(eq - e[i]));
        if (!cb_valid_ident(name)) {
            cb_release_ptr(name);
            continue;
        }
        CbVar *v = sh->get_var(name);
        cb_release_ptr(v->value);
        v->value = cb_xstrdup(eq + 1);
        v->is_set = 1;
        v->kind = CB_VAR_SCALAR;
        v->flags |= CB_V_EXPORT;
        cb_release_ptr(name);
    }
}

static void cb_shell_set_defaults(CbShell *sh) {
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) != (char *)0) {
        CbVar *pv = sh->get_var("PWD");
        cb_release_ptr(pv->value);
        pv->value = cb_xstrdup(cwd);
        pv->is_set = 1;
        pv->flags |= CB_V_EXPORT;
    }
    CbVar *path = sh->find_var("PATH");
    if (path == (CbVar *)0 || !path->is_set) {
        path = sh->get_var("PATH");
        cb_release_ptr(path->value);
        path->value = cb_xstrdup("/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin");
        path->is_set = 1;
        path->flags |= CB_V_EXPORT;
    }
    CbVar *ver = sh->get_var("CBASH_VERSION");
    cb_release_ptr(ver->value);
    ver->value = cb_xasprintf("%s (C+ 0.3.3-alpha)", CBASH_VERSION_STR);
    ver->is_set = 1;
    CbVar *ps1 = sh->find_var("PS1");
    if (ps1 == (CbVar *)0 || !ps1->is_set) {
        ps1 = sh->get_var("PS1");
        cb_release_ptr(ps1->value);
        ps1->value = cb_xstrdup("\\u@\\h:\\w\\$ ");
        ps1->is_set = 1;
    }
    CbVar *ps2 = sh->find_var("PS2");
    if (ps2 == (CbVar *)0 || !ps2->is_set) {
        ps2 = sh->get_var("PS2");
        cb_release_ptr(ps2->value);
        ps2->value = cb_xstrdup("> ");
        ps2->is_set = 1;
    }
    CbVar * CPLUS_NULLABLE hf = sh->find_var("HISTFILE");
    if (hf == (CbVar *)0 || !hf->is_set) {
        const char *home = getenv("HOME");
        hf = sh->get_var("HISTFILE");
        cb_release_ptr(hf->value);
        if (home != (const char *)0)
            hf->value = cb_xasprintf("%s/.cbash_history", home);
        else
            hf->value = cb_xstrdup("");
        hf->is_set = 1;
    }
    CbVar * CPLUS_NULLABLE hs = sh->find_var("HISTSIZE");
    if (hs == (CbVar *)0 || !hs->is_set) {
        hs = sh->get_var("HISTSIZE");
        cb_release_ptr(hs->value);
        hs->value = cb_xstrdup("1000");
        hs->is_set = 1;
    }
    sh->histsize = 1000;
}

static void cb_shell_load_hist_config(CbShell *sh) {
    char * CPLUS_NULLABLE hf = (char *)0;
    if (cb_lookup_var(sh, "HISTFILE", &hf) && hf != (char *)0) {
        cb_release_ptr(sh->histfile);
        sh->histfile = cb_xstrdup(hf);
    }
    cb_release_ptr(hf);
    char * CPLUS_NULLABLE hs = (char *)0;
    if (cb_lookup_var(sh, "HISTSIZE", &hs) && hs != (char *)0)
        sh->histsize = (size_t)atol(hs);
    cb_release_ptr(hs);
}

static void cb_shell_finish(CbShell *sh, int status) {
    if (sh->trap_exit != (char *)0 && sh->trap_exit[0] != 0) {
        char *cmd = cb_xstrdup(sh->trap_exit);
        sh->trap_exit = (char *)0; /* avoid recursion */
        int saved = sh->last_status;
        sh->last_status = status;
        int pe = 0;
        cb_exec_string(sh, cmd, &pe);
        cb_release_ptr(cmd);
        sh->last_status = saved;
    }
}

int main(int argc, char **argv) {
    CbShell shell = CbShell();
    CbShell *sh = &shell;
    cb_shell_import_env(sh);
    cb_shell_set_defaults(sh);

    const char * CPLUS_NULLABLE cmd_str = (const char *)0;
    const char * CPLUS_NULLABLE script = (const char *)0;
    const char * CPLUS_NULLABLE rcfile = (const char *)0;
    int norc = 0;
    int force_interactive = 0;
    int read_stdin = 0;
    int do_selftest = 0;
    int dump_ast = 0;
    int i = 1;
    while (i < argc) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            fputs(CBASH_HELP, stdout);
            return 0;
        }
        if (strcmp(a, "--version") == 0) {
            printf("cbash %s (C+ 0.3.3-alpha, Modern C+ default safe mode)\n",
                   CBASH_VERSION_STR);
            return 0;
        }
        if (strcmp(a, "--selftest") == 0) {
            do_selftest = 1;
            i++;
            continue;
        }
        if (strcmp(a, "--dump-ast") == 0) {
            dump_ast = 1;
            i++;
            continue;
        }
        if (strcmp(a, "--norc") == 0) {
            norc = 1;
            i++;
            continue;
        }
        if (strcmp(a, "--rcfile") == 0 && i + 1 < argc) {
            rcfile = argv[i + 1];
            i += 2;
            continue;
        }
        if (strcmp(a, "-c") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cbash: -c: option requires an argument\n");
                return 2;
            }
            cmd_str = argv[i + 1];
            i += 2;
            /* remaining args become $0, $1, ... */
            if (i < argc) {
                cb_release_ptr(sh->arg0);
                sh->arg0 = cb_xstrdup(argv[i]);
                i++;
                while (i < argc) {
                    sh->pos_push(argv[i]);
                    i++;
                }
            }
            break;
        }
        if (strcmp(a, "-i") == 0) {
            force_interactive = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-s") == 0) {
            read_stdin = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-n") == 0) {
            sh->opt_n = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-e") == 0) {
            sh->opt_e = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-u") == 0) {
            sh->opt_u = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-x") == 0) {
            sh->opt_x = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-v") == 0) {
            sh->opt_verbose = 1;
            i++;
            continue;
        }
        if (strcmp(a, "-o") == 0 && i + 1 < argc) {
            const char *opt = argv[i + 1];
            if (strcmp(opt, "pipefail") == 0)
                sh->opt_pipefail = 1;
            else if (strcmp(opt, "errexit") == 0)
                sh->opt_e = 1;
            else if (strcmp(opt, "nounset") == 0)
                sh->opt_u = 1;
            else if (strcmp(opt, "xtrace") == 0)
                sh->opt_x = 1;
            else {
                fprintf(stderr, "cbash: -o: %s: invalid option name\n", opt);
                return 2;
            }
            i += 2;
            continue;
        }
        if (strcmp(a, "--") == 0) {
            i++;
            if (i < argc) {
                script = argv[i];
                i++;
                while (i < argc) {
                    sh->pos_push(argv[i]);
                    i++;
                }
            }
            break;
        }
        if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "cbash: %s: invalid option\n", a);
            fprintf(stderr, "Try 'cbash --help' for more information.\n");
            return 2;
        }
        script = a;
        i++;
        while (i < argc) {
            sh->pos_push(argv[i]);
            i++;
        }
        break;
    }

    if (do_selftest) {
        int st = cb_selftest(sh);
        return st;
    }
    if (dump_ast) {
        const char *src = cmd_str != (const char *)0 ? cmd_str : "";
        if (script != (const char *)0) {
            FILE *f = fopen(script, "r");
            if (f == (FILE *)0) {
                fprintf(stderr, "cbash: %s: %s\n", script, strerror(errno));
                return 1;
            }
            CbBuf b = CbBuf();
            char chunk[4096];
            size_t got;
            while ((got = fread(chunk, 1u, sizeof(chunk), f)) > 0u)
                b.app(chunk, got);
            fclose(f);
            src = b.take();
        }
        CbNode *ast = (CbNode *)0;
        char errbuf[256];
        int inc = 0;
        if (cb_parse(src, sh, &ast, errbuf, sizeof(errbuf), &inc) != 0) {
            fprintf(stderr, "cbash: %s\n", errbuf);
            return 2;
        }
        cb_dump_node(ast, 0);
        cb_node_free(ast);
        return 0;
    }

    if (script != (const char *)0) {
        cb_release_ptr(sh->arg0);
        sh->arg0 = cb_xstrdup(script);
    }

    int status = 0;
    if (cmd_str != (const char *)0) {
        int pe = 0;
        status = cb_exec_string(sh, cmd_str, &pe);
        if (sh->flow == FLOW_EXIT) {
            status = sh->exit_code;
            sh->flow = FLOW_NONE;
        }
    } else if (script != (const char *)0) {
        status = cb_exec_file(sh, script);
        if (sh->flow == FLOW_EXIT) {
            status = sh->exit_code;
            sh->flow = FLOW_NONE;
        }
    } else if (read_stdin || !(isatty(0) && isatty(1)) ||
               !force_interactive) {
        if (!force_interactive && !(isatty(0) && isatty(1))) {
            status = cb_exec_file(sh, "-");
            if (sh->flow == FLOW_EXIT) {
                status = sh->exit_code;
                sh->flow = FLOW_NONE;
            }
        } else {
            /* interactive */
            if (!norc) {
                const char *home = getenv("HOME");
                if (rcfile != (const char *)0) {
                    if (access(rcfile, R_OK) == 0)
                        cb_exec_file(sh, rcfile);
                } else if (home != (const char *)0) {
                    CbBuf rc = CbBuf();
                    rc.appf("%s/.cbashrc", home);
                    if (access(rc.cstr(), R_OK) == 0)
                        cb_exec_file(sh, rc.cstr());
                }
            }
            cb_shell_load_hist_config(sh);
            status = cb_interactive_loop(sh);
            if (sh->flow == FLOW_EXIT) {
                status = sh->exit_code;
                sh->flow = FLOW_NONE;
            }
        }
    } else {
        if (!norc) {
            const char *home = getenv("HOME");
            if (rcfile != (const char *)0) {
                if (access(rcfile, R_OK) == 0)
                    cb_exec_file(sh, rcfile);
            } else if (home != (const char *)0) {
                CbBuf rc = CbBuf();
                rc.appf("%s/.cbashrc", home);
                if (access(rc.cstr(), R_OK) == 0)
                    cb_exec_file(sh, rc.cstr());
            }
        }
        cb_shell_load_hist_config(sh);
        status = cb_interactive_loop(sh);
        if (sh->flow == FLOW_EXIT) {
            status = sh->exit_code;
            sh->flow = FLOW_NONE;
        }
    }
    cb_shell_finish(sh, status);
    return status & 0xff;
}
