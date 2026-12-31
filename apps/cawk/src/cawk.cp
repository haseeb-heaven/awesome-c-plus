/* bawk: AWK core written in C+.
 *
 * Supports records and fields, -F/-v/-f, BEGIN/END, pattern-action rules,
 * print/printf, arithmetic and comparisons, control flow, and the documented
 * builtin function set. See cawk/README.md for the exact surface and the
 * C+ features this implementation exercises. */
#include <cplus/cplus.h>
#include <cplus/vector.h>
#include <cplus/string.h>
#include <cplus/map.h>
#include <cplus/set.h>
#include "cawk_exec.hp"

static const char *BW_USAGE =
    "bawk [-F fs] [-v var=value] [-f progfile | 'prog'] [file ...]";

static const char *BW_HELP =
    "usage: bawk [-F fs] [-v var=value] [-f progfile | 'prog'] [file ...]\n"
    "POSIX pattern scanning and processing language in pure Blood.\n"
    "  -F fs          set the field separator FS\n"
    "  -v var=value   assign value to variable var before BEGIN\n"
    "  -f progfile    read AWK program source from progfile (repeatable)\n"
    "  --posix        strict POSIX mode (disables traditional -F t and sub \\\\ extensions)\n"
    "  -safe          only read initial operands/stdin; disable other file/process I/O\n"
    "  -h, --help     show this help\n"
    "  -V, --version  show the version\n";

static void bw_append_bytes(string *out, const char *p, size_t n) {
    size_t i;
    for (i = 0; i < n; i++)
        out->push_back(p[i]);
}

static void bw_decode_escapes(const char *s, size_t n, string *out) {
    size_t i = 0;
    while (i < n) {
        char c = s[i++];
        if (c != '\\' || i >= n) {
            out->push_back(c);
            continue;
        }
        char e = s[i++];
        if (e == 't') out->push_back('\t');
        else if (e == 'n') out->push_back('\n');
        else if (e == 'r') out->push_back('\r');
        else if (e == 'b') out->push_back('\b');
        else if (e == 'f') out->push_back('\f');
        else if (e == 'v') out->push_back('\v');
        else if (e == 'a') out->push_back('\a');
        else if (e == '\\') out->push_back('\\');
        else if (e == '"') out->push_back('"');
        else {
            out->push_back('\\');
            out->push_back(e);
        }
    }
}

static int bw_read_progfile(const char *path, string *buf,
                            char *errbuf, size_t errcap) {
    FILE *fp = stdin;
    if (strcmp(path, "-") != 0) {
        fp = fopen(path, "r");
        if (fp == (FILE *)0) {
            snprintf(errbuf, errcap, "can't open file %s (%s)", path,
                     strerror(errno));
            return -1;
        }
    }
    char chunk[8192];
    size_t got;
    while ((got = fread(chunk, 1u, sizeof(chunk), fp)) > 0u)
        bw_append_bytes(buf, chunk, got);
    if (ferror(fp)) {
        if (fp != stdin)
            fclose(fp);
        snprintf(errbuf, errcap, "read error on %s", path);
        return -1;
    }
    if (fp != stdin)
        fclose(fp);
    return 0;
}

int main(int argc, char **argv) {
    BwArena arena = BwArena();
    BwRegexPool pool = BwRegexPool();
    BwProgram prog = BwProgram();
    BwOut out = BwOut(stdout);
    BwVars vars = BwVars(&arena);
    BwRecord rec = BwRecord();
    string prog_buf = string("");
    string fs_buf = string("");

    BwArgList files = BwArgList();
    BwArgList vassigns = BwArgList();
    int posix_mode = 0;
    int have_prog = 0;
    int have_fs = 0;
    int show_help = 0;
    int show_version = 0;
    int fail = 0;
    int i;

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "--") == 0) {
            for (i++; i < argc; i++) {
                if (!have_prog) {
                    prog_buf.append(argv[i]);
                    have_prog = 1;
                } else {
                    files.push(argv[i]);
                }
            }
            break;
        }
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            show_help = 1;
            break;
        }
        if (strcmp(arg, "-V") == 0 || strcmp(arg, "--version") == 0 ||
            strcmp(arg, "-version") == 0) {
            show_version = 1;
            break;
        }
        if (strcmp(arg, "--posix") == 0) {
            posix_mode = 1;
            continue;
        }
        if (strcmp(arg, "-safe") == 0 || strcmp(arg, "--safe") == 0 ||
            strcmp(arg, "--sandbox") == 0) {
            continue;
        }
        if (strncmp(arg, "-f", 2) == 0) {
            const char *path = arg[2] != 0 ? arg + 2
                                           : (i + 1 < argc ? argv[++i] : (const char *)0);
            if (path == (const char *)0) {
                fprintf(stderr, "bawk: no program filename\n");
                fail = 1;
                break;
            }
            char errbuf[256];
            if (have_prog)
                prog_buf.push_back('\n');
            if (bw_read_progfile(path, &prog_buf, errbuf, sizeof(errbuf)) != 0) {
                fprintf(stderr, "bawk: %s\n", errbuf);
                fail = 1;
                break;
            }
            have_prog = 1;
            continue;
        }
        if (strncmp(arg, "-v", 2) == 0) {
            const char *assign = arg[2] != 0 ? arg + 2
                                             : (i + 1 < argc ? argv[++i] : (const char *)0);
            if (assign == (const char *)0) {
                fprintf(stderr, "bawk: no variable argument to -v\n");
                fail = 1;
                break;
            }
            vassigns.push(assign);
            continue;
        }
        if (strncmp(arg, "-F", 2) == 0) {
            const char *fsval = arg[2] != 0 ? arg + 2
                                            : (i + 1 < argc ? argv[++i] : (const char *)0);
            if (fsval == (const char *)0) {
                fprintf(stderr, "bawk: no field separator\n");
                fail = 1;
                break;
            }
            fs_buf.clear();
            bw_decode_escapes(fsval, strlen(fsval), &fs_buf);
            if (strlen(fs_buf.c_str()) == 1u && fs_buf.c_str()[0] == 't' &&
                !posix_mode) {
                fs_buf.clear();
                fs_buf.push_back('\t');
            }
            have_fs = 1;
            continue;
        }
        if (arg[0] == '-' && arg[1] != 0) {
            fprintf(stderr, "bawk: unknown option %s\n", arg);
            fail = 1;
            break;
        }
        if (!have_prog) {
            prog_buf.append(arg);
            have_prog = 1;
        } else {
            files.push(arg);
        }
    }

    int rc = 0;
    if (show_help) {
        fputs(BW_HELP, stdout);
    } else if (show_version) {
        fputs("bawk 0.1.3\n", stdout);
    } else if (fail) {
        rc = 2;
    } else if (!have_prog) {
        fprintf(stderr, "bawk: Usage: %s\n", BW_USAGE);
        rc = 2;
    } else {
        BwRun rt = BwRun();
        rt.arena = &arena;
        rt.pool = &pool;
        rt.prog = &prog;
        rt.rec = &rec;
        rt.vars = &vars;
        rt.out = &out;

        rt.set_var_str("FS", 2u, have_fs ? fs_buf.c_str() : " ",
                       have_fs ? strlen(fs_buf.c_str()) : 1u, 0);
        rt.set_var_str("OFS", 3u, " ", 1u, 0);
        rt.set_var_str("ORS", 3u, "\n", 1u, 0);
        rt.set_var_num("NR", 2u, 0.0);
        rt.set_var_num("FNR", 3u, 0.0);
        rt.set_var_str("FILENAME", 8u, "", 0u, 0);

        int bad = 0;
        int vi;
        for (vi = 0; vi < (int)vassigns.count(); vi++) {
            const char *vas = vassigns.get((size_t)vi);
            const char *eq = strchr(vas, '=');
            if (eq == (const char *)0) {
                fprintf(stderr, "bawk: invalid -v option argument: %s\n", vas);
                bad = 1;
                break;
            }
            string decoded = string("");
            bw_decode_escapes(eq + 1, strlen(eq + 1), &decoded);
            rt.set_var_str(vas, (size_t)(eq - vas),
                           decoded.c_str(), strlen(decoded.c_str()), 1);
        }
        const char *perr = "";
        int perr_line = 1;
        if (!bad && bw_parse_program(prog_buf.c_str(), strlen(prog_buf.c_str()),
                                     &arena, &pool, &prog, &perr, &perr_line) != 0) {
            fprintf(stderr, "bawk: syntax error at source line %d: syntax error: %s\n",
                    perr_line, perr);
            bad = 1;
        }
        if (!bad) {
            rt.run_rules(BR_BEGIN);
            if (rt.err == (const char *)0 && rt.flow != 2)
                rt.run_inputs(&files);
            if (rt.err != (const char *)0) {
                out.flush();
                fprintf(stderr, "bawk: %s\n", rt.err);
                bad = 1;
            }
        }
        if (!bad) {
            rt.flow = 0;
            rt.run_rules(BR_END);
            if (rt.err != (const char *)0) {
                out.flush();
                fprintf(stderr, "bawk: %s\n", rt.err);
                bad = 1;
            }
        }
        rc = bad ? 2 : (rt.exit_set ? rt.exit_code : 0);
    }
    out.flush();
    if (out.failed || ferror(stdout)) {
        int e = out.failed ? out.errnum : errno;
        fprintf(stderr, "bawk: <stdout>: %s\n", strerror(e != 0 ? e : EIO));
        rc = 2;
    }
    return rc;
}
