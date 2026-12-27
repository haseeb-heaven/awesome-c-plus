/* cmemprof — memory profiler and leak checker for C+ programs.
 *
 * `cmemprof run -- ./program [args]` loads the C+-built interposer
 * (libcmemprof.dylib / .so) into the program, records every malloc / calloc /
 * realloc / free with its backtrace and generation, then analyses the trace
 * and reports leaks, double frees, writes after free, peak heap and a heap
 * timeline (text, JSON or SVG).
 *
 * `cmemprof report trace` analyses a trace file written by a previous run.
 */
#define _GNU_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <cplus/cplus.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include "cm_analyze.hp"

#define CMEMPROF_VERSION "1.0.0"

static const char *CM_HELP =
"cmemprof " CMEMPROF_VERSION " - memory profiler and leak checker for C+ programs\n"
"\n"
"Usage:\n"
"  cmemprof run [options] -- <program> [args...]   run under the interposer and report\n"
"  cmemprof report <trace> [options]               analyse an existing trace\n"
"  cmemprof --selftest                             run the built-in self-tests\n"
"  cmemprof --version | --help\n"
"\n"
"Reporting options:\n"
"      --format text|json      output format (default text)\n"
"      --leaks-only            show only the summary, leaks and violations\n"
"      --include-external      include leaks whose stack is outside the main executable\n"
"      --filter-fn PATTERN     only leaks / sites whose stack contains PATTERN\n"
"      --min-size BYTES        only leaks at least BYTES large\n"
"      --max-size BYTES        only leaks at most BYTES large\n"
"      --top N                 number of top allocation sites to show (default 10)\n"
"      --svg FILE              write an SVG heap timeline to FILE\n"
"      --output FILE           write the report to FILE instead of stdout\n"
"      --no-symbols            do not run atos / addr2line on recorded frames\n"
"      --program PATH          binary to symbolize with (default: recorded path)\n"
"      --fail-on-leak          exit 1 when any leak or violation is reported\n"
"\n"
"Run options:\n"
"      --backtrace-depth N     frames per event, 0..16 (default 6; 0 disables stacks)\n"
"      --quarantine N          freed blocks held for double-free / UAF checks\n"
"                              (default 4096; 0 disables quarantine)\n"
"      --trace-out FILE        write the raw trace to FILE\n"
"      --keep-trace            keep the generated trace file after reporting\n"
"\n"
"What is checked:\n"
"  * leaks at exit: every surviving allocation with byte total and stack trace\n"
"  * double free and realloc-after-free: freed blocks stay in a quarantine\n"
"  * use-after-free writes: quarantined blocks are filled with 0xDD and scanned\n"
"    at exit; modified bytes are reported against the original allocation\n"
"  * heap timeline: live bytes / blocks sampled over the run, peak bytes\n"
"  * top allocation sites aggregated by call stack\n"
"\n"
"Environment:\n"
"  CMEMPROF_LIB   path to libcmemprof.dylib / .so when it is not next to the binary\n"
"\n"
"Exit status:\n"
"  0  success\n"
"  1  --fail-on-leak triggered, or the profiled program exited non-zero (run)\n"
"  2  usage, I/O or trace format error\n"
"  128+signal  the profiled program was killed by a signal (run)\n";

static void cm_print_help(FILE *f) {
    fputs(CM_HELP, f);
}

static int cm_parse_u64_arg(const char *s, uint64_t *out) {
    CPLUS_NULLABLE char *end = NULL;
    unsigned long long v = 0;
    if (!s || *s == 0 || *s == '-')
        return -1;
    errno = 0;
    v = strtoull(s, &end, 10);
    if (errno != 0 || end == s || *end != 0)
        return -1;
    *out = (uint64_t)v;
    return 0;
}

/* Returns 1 when consumed, 0 when not an option (argument), -1 on error. */
static int cm_parse_option(int argc, char **argv, int *idx, CmOpts *o, int run_mode,
                           int *want_help, int *want_version) {
    const char *a = argv[*idx];
    if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
        *want_help = 1;
        return 1;
    }
    if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) {
        *want_version = 1;
        return 1;
    }
    if (strcmp(a, "--leaks-only") == 0) {
        o->leaks_only = 1;
        return 1;
    }
    if (strcmp(a, "--include-external") == 0) {
        o->include_external = 1;
        return 1;
    }
    if (strcmp(a, "--no-symbols") == 0) {
        o->no_symbols = 1;
        return 1;
    }
    if (strcmp(a, "--fail-on-leak") == 0) {
        o->fail_on_leak = 1;
        return 1;
    }
    if (strcmp(a, "--keep-trace") == 0) {
        o->keep_trace = 1;
        return 1;
    }
    if (strcmp(a, "--format") == 0 || strcmp(a, "--filter-fn") == 0 ||
        strcmp(a, "--min-size") == 0 || strcmp(a, "--max-size") == 0 ||
        strcmp(a, "--top") == 0 || strcmp(a, "--svg") == 0 ||
        strcmp(a, "--output") == 0 || strcmp(a, "-o") == 0 ||
        strcmp(a, "--program") == 0 || strcmp(a, "--trace-out") == 0 ||
        strcmp(a, "--backtrace-depth") == 0 || strcmp(a, "--quarantine") == 0) {
        CPLUS_NULLABLE const char *val = NULL;
        uint64_t num = 0;
        if (*idx + 1 >= argc) {
            fprintf(stderr, "cmemprof: %s needs a value\n", a);
            return -1;
        }
        val = argv[++(*idx)];
        if (strcmp(a, "--format") == 0) {
            if (strcmp(val, "json") == 0)
                o->format_json = 1;
            else if (strcmp(val, "text") == 0)
                o->format_json = 0;
            else {
                fprintf(stderr, "cmemprof: unknown format '%s' (text or json)\n", val);
                return -1;
            }
        } else if (strcmp(a, "--filter-fn") == 0) {
            snprintf(o->filter_fn, sizeof(o->filter_fn), "%s", val);
        } else if (strcmp(a, "--min-size") == 0) {
            if (cm_parse_u64_arg(val, &num) != 0) {
                fprintf(stderr, "cmemprof: invalid --min-size '%s'\n", val);
                return -1;
            }
            o->min_size = num;
            o->has_min_size = 1;
        } else if (strcmp(a, "--max-size") == 0) {
            if (cm_parse_u64_arg(val, &num) != 0) {
                fprintf(stderr, "cmemprof: invalid --max-size '%s'\n", val);
                return -1;
            }
            o->max_size = num;
            o->has_max_size = 1;
        } else if (strcmp(a, "--top") == 0) {
            if (cm_parse_u64_arg(val, &num) != 0 || num > 100000u) {
                fprintf(stderr, "cmemprof: invalid --top '%s'\n", val);
                return -1;
            }
            o->top_n = (int)num;
        } else if (strcmp(a, "--svg") == 0) {
            snprintf(o->svg_path, sizeof(o->svg_path), "%s", val);
        } else if (strcmp(a, "--output") == 0 || strcmp(a, "-o") == 0) {
            snprintf(o->out_path, sizeof(o->out_path), "%s", val);
        } else if (strcmp(a, "--program") == 0) {
            snprintf(o->program_override, sizeof(o->program_override), "%s", val);
        } else if (strcmp(a, "--trace-out") == 0) {
            if (!run_mode) {
                fprintf(stderr, "cmemprof: --trace-out is only valid with 'run'\n");
                return -1;
            }
            snprintf(o->trace_out, sizeof(o->trace_out), "%s", val);
        } else if (strcmp(a, "--backtrace-depth") == 0) {
            if (!run_mode) {
                fprintf(stderr, "cmemprof: --backtrace-depth is only valid with 'run'\n");
                return -1;
            }
            if (cm_parse_u64_arg(val, &num) != 0 || num > CM_FRAMES) {
                fprintf(stderr, "cmemprof: --backtrace-depth must be 0..16\n");
                return -1;
            }
            o->depth_opt = (int)num;
        } else if (strcmp(a, "--quarantine") == 0) {
            if (!run_mode) {
                fprintf(stderr, "cmemprof: --quarantine is only valid with 'run'\n");
                return -1;
            }
            if (cm_parse_u64_arg(val, &num) != 0 || num > 65536u) {
                fprintf(stderr, "cmemprof: --quarantine must be 0..65536\n");
                return -1;
            }
            o->quarantine_opt = (int)num;
        }
        return 1;
    }
    return 0;
}

static void cm_opts_default(CmOpts *o) {
    memset(o, 0, sizeof(*o));
    o->top_n = 10;
    o->depth_opt = -1;
    o->quarantine_opt = -1;
}

static int cm_emit_report(CmReport *rep, const CmOpts *opts, const char *trace_path,
                          char *errbuf, size_t errcap) {
    FILE *out = stdout;
    if (opts->out_path[0] != 0) {
        out = fopen(opts->out_path, "w");
        if (!out) {
            snprintf(errbuf, errcap, "cannot write '%s': %s", opts->out_path, strerror(errno));
            return -1;
        }
    }
    if (opts->format_json)
        cm_print_json(out, rep, opts, trace_path);
    else
        cm_print_text(out, rep, opts, trace_path);
    if (opts->svg_path[0] != 0) {
        if (cm_write_svg(opts->svg_path, rep, opts) != 0) {
            snprintf(errbuf, errcap, "cannot write SVG '%s': %s", opts->svg_path, strerror(errno));
            if (out != stdout)
                fclose(out);
            return -1;
        }
        if (out == stdout)
            fprintf(stderr, "cmemprof: wrote SVG timeline to %s\n", opts->svg_path);
    }
    if (out != stdout)
        fclose(out);
    return 0;
}

static int cm_failed_gate(CmReport *rep, const CmOpts *opts) {
    size_t i = 0;
    if (!opts->fail_on_leak)
        return 0;
    if (rep->nviols > 0)
        return 1;
    for (i = 0; i < rep->nleaks; i++) {
        if (cm_leak_matches(rep, &rep->leaks[i], opts))
            return 1;
    }
    return 0;
}

/* ---------- library discovery ---------- */

static int cm_self_dir(char *out, size_t cap) {
    char buf[PATH_MAX];
    char resolved[PATH_MAX];
#ifdef __APPLE__
    uint32_t sz = (uint32_t)sizeof(buf);
    if (_NSGetExecutablePath(buf, &sz) != 0)
        return -1;
#else
    {
        ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (n <= 0)
            return -1;
        buf[n] = 0;
    }
#endif
    if (realpath(buf, resolved) == NULL)
        snprintf(resolved, sizeof(resolved), "%s", buf);
    {
        char *slash = strrchr(resolved, '/');
        if (!slash)
            return -1;
        *slash = 0;
    }
    snprintf(out, cap, "%s", resolved);
    return 0;
}

static int cm_find_lib(char *out, size_t cap) {
    const char *env = getenv("CMEMPROF_LIB");
    char dir[PATH_MAX];
#ifdef __APPLE__
    const char *libname = "libcmemprof.dylib";
#else
    const char *libname = "libcmemprof.so";
#endif
    if (env && env[0] != 0) {
        if (access(env, R_OK) == 0) {
            snprintf(out, cap, "%s", env);
            return 0;
        }
        fprintf(stderr, "cmemprof: CMEMPROF_LIB='%s' is not readable\n", env);
        return -1;
    }
    if (cm_self_dir(dir, sizeof(dir)) == 0) {
        const char *names[4];
        int ni = 0;
        names[0] = libname;
        names[1] = "libcmemprof";
        names[2] = "libcmemprof.dylib";
        names[3] = "libcmemprof.so";
        for (ni = 0; ni < 4; ni++) {
            snprintf(out, cap, "%s/%s", dir, names[ni]);
            if (access(out, R_OK) == 0)
                return 0;
        }
    }
    return -1;
}

/* ---------- run ---------- */

static int cm_cmd_run(int argc, char **argv) {
    CmOpts opts;
    char lib[PATH_MAX];
    char trace_path[PATH_MAX];
    char tmp_trace[PATH_MAX];
    char errbuf[512];
    char argbuf[2048];
#define CM_ARGBUF_SIZE 2048u
    CPLUS_NULLABLE char **prog_argv = NULL;
    int prog_argc = 0;
    int show_help = 0;
    int show_version = 0;
    int i = 0;
    int prog_index = -1;
    int use_tmp = 0;
    int status = 0;
    int child_rc = 0;
    pid_t pid = 0;
    CmReport rep;

    cm_opts_default(&opts);
    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            prog_index = i + 1;
            break;
        }
        {
            int consumed = cm_parse_option(argc, argv, &i, &opts, 1, &show_help, &show_version);
            if (consumed < 0) {
                cm_print_help(stderr);
                return 2;
            }
            if (consumed == 0) {
                prog_index = i;
                break;
            }
        }
        if (show_help) {
            cm_print_help(stdout);
            return 0;
        }
        if (show_version) {
            printf("cmemprof %s\n", CMEMPROF_VERSION);
            return 0;
        }
    }
    if (prog_index < 0 || prog_index >= argc) {
        fprintf(stderr, "cmemprof: run needs a program (use: cmemprof run [options] -- <program> [args...])\n");
        return 2;
    }
    prog_argc = argc - prog_index;
    prog_argv = (char **)calloc((size_t)prog_argc + 1u, sizeof(char *));
    if (!prog_argv)
        return 2;
    for (i = 0; i < prog_argc; i++)
        prog_argv[i] = argv[prog_index + i];
    prog_argv[prog_argc] = NULL;

    if (cm_find_lib(lib, sizeof(lib)) != 0) {
        fprintf(stderr, "cmemprof: cannot find libcmemprof next to the binary; build with apps/cmemprof/build.sh or set CMEMPROF_LIB\n");
        free(prog_argv);
        return 2;
    }
    if (opts.trace_out[0] != 0) {
        snprintf(trace_path, sizeof(trace_path), "%s", opts.trace_out);
    } else {
        snprintf(tmp_trace, sizeof(tmp_trace), "/tmp/cmemprof-%ld.trace", (long)getpid());
        snprintf(trace_path, sizeof(trace_path), "%s", tmp_trace);
        use_tmp = 1;
    }
    {
        size_t used = 0;
        size_t k = 0;
        argbuf[0] = 0;
        for (k = 1; k < (size_t)prog_argc && used + 2u < CM_ARGBUF_SIZE; k++) {
            size_t len = strlen(prog_argv[k]);
            if (used > 0 && used + 1u < CM_ARGBUF_SIZE)
                argbuf[used++] = ' ';
            if (used + len + 1u >= CM_ARGBUF_SIZE)
                len = CM_ARGBUF_SIZE - used - 1u;
            memcpy(argbuf + used, prog_argv[k], len);
            used += len;
            argbuf[used] = 0;
        }
    }
    pid = fork();
    if (pid < 0) {
        fprintf(stderr, "cmemprof: fork failed: %s\n", strerror(errno));
        free(prog_argv);
        return 2;
    }
    if (pid == 0) {
        char pre[PATH_MAX * 2];
        CPLUS_NULLABLE const char *existing = NULL;
#ifdef __APPLE__
        const char *var = "DYLD_INSERT_LIBRARIES";
#else
        const char *var = "LD_PRELOAD";
#endif
        setenv("CMEMPROF_OUT", trace_path, 1);
        setenv("CMEMPROF_PROG", prog_argv[0], 1);
        setenv("CMEMPROF_ARGS", argbuf, 1);
        if (opts.depth_opt >= 0) {
            char nb[16];
            snprintf(nb, sizeof(nb), "%d", opts.depth_opt);
            setenv("CMEMPROF_DEPTH", nb, 1);
        }
        if (opts.quarantine_opt >= 0) {
            char nb[16];
            snprintf(nb, sizeof(nb), "%d", opts.quarantine_opt);
            setenv("CMEMPROF_QUARANTINE", nb, 1);
        }
        existing = getenv(var);
        if (existing && existing[0] != 0)
            snprintf(pre, sizeof(pre), "%s:%s", lib, existing);
        else
            snprintf(pre, sizeof(pre), "%s", lib);
        setenv(var, pre, 1);
        if (opts.format_json && opts.out_path[0] == 0) {
            /* keep stdout clean for the JSON report; the program's stdout goes to stderr */
            dup2(STDERR_FILENO, STDOUT_FILENO);
        }
        execvp(prog_argv[0], prog_argv);
        fprintf(stderr, "cmemprof: cannot execute '%s': %s\n", prog_argv[0], strerror(errno));
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR)
            break;
    }
    if (WIFEXITED(status))
        child_rc = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        child_rc = 128 + WTERMSIG(status);
    else
        child_rc = 1;

    if (child_rc == 127 && access(trace_path, R_OK) != 0) {
        if (use_tmp && !opts.keep_trace)
            unlink(trace_path);
        free(prog_argv);
        return 127;
    }
    {
        int rc = cm_analyze_trace(trace_path, &opts, &rep, errbuf, sizeof(errbuf));
        if (rc != 0) {
            fprintf(stderr, "cmemprof: %s\n", errbuf);
            if (use_tmp && !opts.keep_trace)
                unlink(trace_path);
            free(prog_argv);
            return 2;
        }
    }
    if (cm_emit_report(&rep, &opts, trace_path, errbuf, sizeof(errbuf)) != 0) {
        fprintf(stderr, "cmemprof: %s\n", errbuf);
        cm_report_free(&rep);
        if (use_tmp && !opts.keep_trace)
            unlink(trace_path);
        free(prog_argv);
        return 2;
    }
    if (opts.keep_trace && opts.trace_out[0] == 0)
        fprintf(stderr, "cmemprof: kept trace at %s\n", trace_path);
    {
        int gate = cm_failed_gate(&rep, &opts);
        cm_report_free(&rep);
        if (use_tmp && !opts.keep_trace)
            unlink(trace_path);
        free(prog_argv);
        if (gate)
            return 1;
        return child_rc;
    }
}

/* ---------- report ---------- */

static int cm_cmd_report(int argc, char **argv) {
    CmOpts opts;
    CPLUS_NULLABLE const char *trace_path = NULL;
    char errbuf[512];
    int show_help = 0;
    int show_version = 0;
    int i = 0;
    int rc = 0;
    CmReport rep;

    cm_opts_default(&opts);
    for (i = 0; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != 0) {
            int consumed = cm_parse_option(argc, argv, &i, &opts, 0, &show_help, &show_version);
            if (consumed < 0) {
                cm_print_help(stderr);
                return 2;
            }
            if (consumed == 0) {
                fprintf(stderr, "cmemprof: unknown option '%s'\n", argv[i]);
                return 2;
            }
        } else if (trace_path == NULL) {
            trace_path = argv[i];
        } else {
            fprintf(stderr, "cmemprof: unexpected argument '%s'\n", argv[i]);
            return 2;
        }
        if (show_help) {
            cm_print_help(stdout);
            return 0;
        }
        if (show_version) {
            printf("cmemprof %s\n", CMEMPROF_VERSION);
            return 0;
        }
    }
    if (!trace_path) {
        fprintf(stderr, "cmemprof: report needs a trace file\n");
        return 2;
    }
    rc = cm_analyze_trace(trace_path, &opts, &rep, errbuf, sizeof(errbuf));
    if (rc != 0) {
        fprintf(stderr, "cmemprof: %s\n", errbuf);
        return 2;
    }
    if (cm_emit_report(&rep, &opts, trace_path, errbuf, sizeof(errbuf)) != 0) {
        fprintf(stderr, "cmemprof: %s\n", errbuf);
        cm_report_free(&rep);
        return 2;
    }
    {
        int gate = cm_failed_gate(&rep, &opts);
        cm_report_free(&rep);
        return gate ? 1 : 0;
    }
}

/* ---------- selftest ---------- */

static int cm_write_event(FILE *f, uint32_t kind, uint32_t depth, uint64_t seq, uint64_t gen,
                          uint64_t ptr, uint64_t size, uint64_t new_ptr, uint64_t time_ns,
                          CPLUS_NULLABLE const uint64_t *frames, uint32_t nframes) {
    CmEv ev;
    uint32_t i = 0;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.depth = depth;
    ev.seq = seq;
    ev.gen = gen;
    ev.ptr = ptr;
    ev.size = size;
    ev.new_ptr = new_ptr;
    ev.time_ns = time_ns;
    if (frames != NULL) {
        for (i = 0; i < nframes && i < CM_FRAMES; i++)
            ev.frames[i] = frames[i];
    }
    {
        size_t got = fwrite(&ev, 1, sizeof(ev), f);
        return got == (size_t)sizeof(ev) ? 0 : -1;
    }
}

static CPLUS_NULLABLE char *cm_read_text_file(const char *path, CPLUS_NULLABLE size_t *out_len) {
    FILE *f = fopen(path, "rb");
    long sz = 0;
    CPLUS_NULLABLE char *buf = NULL;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0)
        sz = 0;
    buf = (char *)malloc((size_t)sz + 1u);
    if (!buf)
        return NULL;
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        buf[0] = 0;
    }
    buf[sz] = 0;
    fclose(f);
    if (out_len != NULL)
        *out_len = (size_t)sz;
    return buf;
}

static int cm_write_bytes_file(const char *path, const void *data, size_t len) {
    FILE *w = fopen(path, "wb");
    size_t got = 0;
    if (!w)
        return -1;
    got = fwrite(data, 1, len, w);
    fclose(w);
    return got == len ? 0 : -1;
}

static int cm_st_check(int cond, const char *name, int *n, int *failed) {
    (*n)++;
    if (cond) {
        printf("ok %d - %s\n", *n, name);
        return 1;
    }
    printf("not ok %d - %s\n", *n, name);
    (*failed)++;
    return 0;
}

static CPLUS_NULLABLE const char *cm_make_synthetic_trace(char *path, size_t cap) {
    FILE *f = NULL;
    CmHdr h;
    uint64_t fa[3];
    uint64_t fb[2];
    uint64_t fc[2];
    uint64_t fd[2];
    uint64_t fe[1];
    uint64_t fext[1];
    uint64_t t = 0;
    snprintf(path, cap, "/tmp/cmemprof-selftest-%ld.trace", (long)getpid());
    f = fopen(path, "wb");
    if (!f)
        return NULL;
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, "CMEMPROF", 8);
    h.version = 1;
    h.header_size = CM_HDR_SIZE;
    h.record_size = CM_EV_SIZE;
    h.image_base = 0x100000000ULL;
    h.image_size = 0x100000ULL;
    h.start_ns = 1000000000ULL;
    h.pid = 12345;
    h.pointer_size = 8;
    snprintf(h.program, sizeof(h.program), "%s", "/nonexistent/cmenprof-selftest");
    { size_t gw = fwrite(&h, 1, sizeof(h), f); (void)gw; }

    fa[0] = 0x100000100ULL; fa[1] = 0x100000200ULL; /* leaky_buffer <- main */
    fb[0] = 0x100000200ULL;                         /* main */
    fc[0] = 0x100000300ULL; fc[1] = 0x100000200ULL; /* big_leak <- main */
    fd[0] = 0x100000400ULL; fd[1] = 0x100000200ULL; /* double_free <- main */
    fe[0] = 0x100000100ULL;
    fext[0] = 0x7fff00001234ULL;                    /* an external frame */

    t = 1000000000ULL;
    cm_write_event(f, CM_EV_ALLOC, 2, 1, 1, 0x1000, 64, 0, t + 100000, fa, 2);
    cm_write_event(f, CM_EV_ALLOC, 1, 2, 2, 0x2000, 32, 0, t + 200000, fb, 1);
    cm_write_event(f, CM_EV_FREE, 0, 0, 2, 0x2000, 32, 0, t + 300000, fb, 0);
    cm_write_event(f, CM_EV_ALLOC, 2, 3, 3, 0x3000, 128, 0, t + 400000, fc, 2);
    cm_write_event(f, CM_EV_ALLOC, 2, 4, 4, 0x4000, 48, 0, t + 500000, fd, 2);
    cm_write_event(f, CM_EV_FREE, 0, 0, 4, 0x4000, 48, 0, t + 600000, fd, 0);
    cm_write_event(f, CM_EV_VIOLATION, 1, CM_V_DOUBLE_FREE, 4, 0x4000, 48, 0, t + 700000, fb, 1);
    cm_write_event(f, CM_EV_ALLOC, 1, 5, 5, 0x5000, 24, 0, t + 800000, fe, 1);
    cm_write_event(f, CM_EV_FREE, 0, 0, 5, 0x5000, 24, 0, t + 900000, fe, 0);
    cm_write_event(f, CM_EV_VIOLATION, 0, CM_V_UAF_WRITE, 5, 0x5000, 24, 2, t + 1000000, fe, 0);
    cm_write_event(f, CM_EV_ALLOC, 1, 6, 6, 0x6000, 16, 0, t + 1100000, fext, 1);
    cm_write_event(f, CM_EV_LEAK, 0, 0, 1, 0x1000, 64, 0, t + 1200000, fa, 0);
    cm_write_event(f, CM_EV_LEAK, 0, 0, 3, 0x3000, 128, 0, t + 1210000, fc, 0);
    cm_write_event(f, CM_EV_LEAK, 0, 0, 6, 0x6000, 16, 0, t + 1220000, fext, 0);
    cm_write_event(f, CM_EV_EXIT, 0, 3, 6, 208, 3, 312, t + 1300000, NULL, 0);
    fclose(f);
    return path;
}

static int cm_cmd_selftest(void) {
    int n = 0;
    int failed = 0;
    char trace_path[PATH_MAX];
    char out_text[PATH_MAX];
    char out_json[PATH_MAX];
    char out_svg[PATH_MAX];
    char out_leaks[PATH_MAX];
    char out_filt[PATH_MAX];
    char errbuf[512];
    CmOpts opts;
    CmReport rep;
    CPLUS_NULLABLE char *txt = NULL;
    CPLUS_NULLABLE char *js = NULL;
    CPLUS_NULLABLE char *svg = NULL;

    if (cm_make_synthetic_trace(trace_path, sizeof(trace_path)) == NULL) {
        printf("not ok 1 - cannot create synthetic trace\n");
        return 1;
    }
    cm_opts_default(&opts);
    opts.no_symbols = 1;
    if (cm_analyze_trace(trace_path, &opts, &rep, errbuf, sizeof(errbuf)) != 0) {
        printf("not ok 1 - analyze synthetic trace (%s)\n", errbuf);
        unlink(trace_path);
        return 1;
    }
    /* install readable names for the fake addresses */
    {
        int32_t s0 = cm_sym_intern(&rep.syms, 0x100000100ULL);
        int32_t s1 = cm_sym_intern(&rep.syms, 0x100000200ULL);
        int32_t s2 = cm_sym_intern(&rep.syms, 0x100000300ULL);
        int32_t s3 = cm_sym_intern(&rep.syms, 0x100000400ULL);
        if (s0 >= 0) snprintf(rep.syms.items[s0].text, sizeof(rep.syms.items[s0].text), "leaky_buffer  fixtures/leaky.c:4");
        if (s1 >= 0) snprintf(rep.syms.items[s1].text, sizeof(rep.syms.items[s1].text), "main  fixtures/leaky.c:30");
        if (s2 >= 0) snprintf(rep.syms.items[s2].text, sizeof(rep.syms.items[s2].text), "big_leak  fixtures/leaky.c:9");
        if (s3 >= 0) snprintf(rep.syms.items[s3].text, sizeof(rep.syms.items[s3].text), "double_free  fixtures/leaky.c:14");
    }

    cm_st_check(rep.have_header == 1, "parses the CMEMPROF header", &n, &failed);
    cm_st_check(rep.has_exit == 1, "sees the exit summary record", &n, &failed);
    cm_st_check(rep.total_allocs == 6, "replays 6 allocations", &n, &failed);
    cm_st_check(rep.total_frees == 3, "replays 3 frees (double-free not counted twice)", &n, &failed);
    cm_st_check(rep.total_alloc_bytes == 312, "sums allocated bytes (312)", &n, &failed);
    cm_st_check(rep.total_freed_bytes == 104, "sums freed bytes (104)", &n, &failed);
    cm_st_check(rep.peak_bytes == 240, "finds peak live bytes (240)", &n, &failed);
    cm_st_check(rep.peak_blocks == 3, "finds peak live blocks (3)", &n, &failed);
    cm_st_check(rep.live_bytes == 208 && rep.live_blocks == 3, "tracks live heap at end (208 B / 3)", &n, &failed);
    cm_st_check(rep.nleaks == 3, "reads 3 leak records", &n, &failed);
    cm_st_check(rep.leaks_external_blocks == 1 && rep.leaks_external_bytes == 16,
                "classifies the external-stack leak", &n, &failed);
    cm_st_check(rep.nviols == 2, "reads 2 violations", &n, &failed);
    cm_st_check(rep.nviols >= 1 && rep.viols[0].subtype == CM_V_DOUBLE_FREE,
                "identifies the double free", &n, &failed);
    cm_st_check(rep.nviols >= 2 && rep.viols[1].subtype == CM_V_UAF_WRITE && rep.viols[1].bad_bytes == 2,
                "identifies the use-after-free write", &n, &failed);
    cm_st_check(rep.leaks[0].depth == 2 && rep.leaks[0].frames[0] == 0x100000100ULL,
                "attaches allocation stacks to leaks", &n, &failed);
    cm_st_check(rep.viols[0].alloc_depth == 2 && rep.viols[0].alloc_frames[0] == 0x100000400ULL,
                "attaches allocation stacks to violations", &n, &failed);
    cm_st_check(rep.nsamples >= 3, "samples the heap timeline", &n, &failed);
    cm_st_check(rep.sites.n >= 4, "aggregates allocation sites", &n, &failed);

    snprintf(out_text, sizeof(out_text), "/tmp/cmemprof-selftest-%ld.txt", (long)getpid());
    snprintf(out_json, sizeof(out_json), "/tmp/cmemprof-selftest-%ld.json", (long)getpid());
    snprintf(out_svg, sizeof(out_svg), "/tmp/cmemprof-selftest-%ld.svg", (long)getpid());
    snprintf(out_leaks, sizeof(out_leaks), "/tmp/cmemprof-selftest-%ld.leaks.txt", (long)getpid());
    snprintf(out_filt, sizeof(out_filt), "/tmp/cmemprof-selftest-%ld.filt.txt", (long)getpid());

    {
        CmOpts o = opts;
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_text);
        cm_emit_report(&rep, &o, trace_path, errbuf, sizeof(errbuf));
        txt = cm_read_text_file(out_text, NULL);
        cm_st_check(txt != NULL && strstr(txt, "leaks      2 blocks, 192 B") != NULL,
                    "text report shows 2 internal leaks / 192 B", &n, &failed);
        cm_st_check(txt != NULL && strstr(txt, "double-free") != NULL &&
                    strstr(txt, "use-after-free") != NULL,
                    "text report lists both violation kinds", &n, &failed);
        cm_st_check(txt != NULL && strstr(txt, "top allocation sites") != NULL,
                    "text report includes top allocation sites", &n, &failed);
        cm_st_check(txt != NULL && strstr(txt, "external allocations") != NULL,
                    "text report notes hidden external allocations", &n, &failed);
        free(txt);
    }
    {
        CmOpts o = opts;
        o.format_json = 1;
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_json);
        snprintf(o.svg_path, sizeof(o.svg_path), "%s", out_svg);
        cm_emit_report(&rep, &o, trace_path, errbuf, sizeof(errbuf));
        js = cm_read_text_file(out_json, NULL);
        svg = cm_read_text_file(out_svg, NULL);
        cm_st_check(js != NULL && strstr(js, "\"peak_bytes\": 240") != NULL &&
                    strstr(js, "\"live_blocks\": 3") != NULL,
                    "JSON report carries peak and live totals", &n, &failed);
        cm_st_check(js != NULL && strstr(js, "\"kind\": \"double-free\"") != NULL &&
                    strstr(js, "\"kind\": \"use-after-free\"") != NULL,
                    "JSON report carries violation kinds", &n, &failed);
        cm_st_check(js != NULL && strstr(js, "\"excluded_external\": {\"blocks\": 1, \"bytes\": 16}") != NULL,
                    "JSON report carries the external leak summary", &n, &failed);
        cm_st_check(svg != NULL && strstr(svg, "<svg") != NULL && strstr(svg, "peak 240 B") != NULL &&
                    strstr(svg, "violation(s)") != NULL,
                    "SVG timeline draws the peak and violations", &n, &failed);
        free(js);
        free(svg);
    }
    {
        CmOpts o = opts;
        o.leaks_only = 1;
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_leaks);
        cm_emit_report(&rep, &o, trace_path, errbuf, sizeof(errbuf));
        txt = cm_read_text_file(out_leaks, NULL);
        cm_st_check(txt != NULL && strstr(txt, "top allocation sites") == NULL &&
                    strstr(txt, "double-free") != NULL,
                    "--leaks-only hides sites", &n, &failed);
        free(txt);
    }
    {
        CmOpts o = opts;
        snprintf(o.filter_fn, sizeof(o.filter_fn), "leaky_buffer");
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_filt);
        cm_emit_report(&rep, &o, trace_path, errbuf, sizeof(errbuf));
        txt = cm_read_text_file(out_filt, NULL);
        cm_st_check(txt != NULL && strstr(txt, "leaks      1 block, 64 B") != NULL,
                    "--filter-fn selects leaks by stack function", &n, &failed);
        free(txt);
    }
    {
        CmOpts o = opts;
        o.has_min_size = 1;
        o.min_size = 100;
        o.format_json = 1;
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_filt);
        cm_emit_report(&rep, &o, trace_path, errbuf, sizeof(errbuf));
        txt = cm_read_text_file(out_filt, NULL);
        cm_st_check(txt != NULL && strstr(txt, "\"shown_leaks\": {\"blocks\": 1, \"bytes\": 128}") != NULL,
                    "--min-size filters leaks by size", &n, &failed);
        free(txt);
    }
    cm_report_free(&rep);

    /* negative paths */
    {
        (void)cm_write_bytes_file(out_filt, "NOPE0000", 8u);
        cm_opts_default(&opts);
        cm_st_check(cm_analyze_trace(out_filt, &opts, &rep, errbuf, sizeof(errbuf)) == -2,
                    "rejects a file with a bad magic", &n, &failed);
        cm_report_free(&rep);
    }
    {
        (void)cm_write_bytes_file(out_filt, "CMEMPROF", 8u);
        cm_opts_default(&opts);
        cm_st_check(cm_analyze_trace(out_filt, &opts, &rep, errbuf, sizeof(errbuf)) == -2,
                    "rejects a truncated trace", &n, &failed);
        cm_report_free(&rep);
    }
    {
        /* trace with events but no exit record */
        size_t total = sizeof(CmHdr) + sizeof(CmEv);
        char *raw = (char *)calloc(1, total);
        if (raw != NULL) {
            CmHdr h;
            CmEv ev;
            memset(&h, 0, sizeof(h));
            memcpy(h.magic, "CMEMPROF", 8);
            h.version = 1;
            h.header_size = CM_HDR_SIZE;
            h.record_size = CM_EV_SIZE;
            h.image_base = 0x100000000ULL;
            h.image_size = 0x100000ULL;
            memset(&ev, 0, sizeof(ev));
            ev.kind = CM_EV_ALLOC;
            ev.depth = 1;
            ev.seq = 1;
            ev.gen = 1;
            ev.ptr = 0x1000;
            ev.size = 64;
            ev.time_ns = 1000;
            ev.frames[0] = 0x100000200ULL;
            memcpy(raw, &h, sizeof(h));
            memcpy(raw + sizeof(h), &ev, sizeof(ev));
            (void)cm_write_bytes_file(out_filt, raw, total);
            free(raw);
        }
        cm_opts_default(&opts);
        opts.no_symbols = 1;
        if (cm_analyze_trace(out_filt, &opts, &rep, errbuf, sizeof(errbuf)) == 0) {
            snprintf(opts.out_path, sizeof(opts.out_path), "%s", out_text);
            cm_emit_report(&rep, &opts, out_filt, errbuf, sizeof(errbuf));
            txt = cm_read_text_file(out_text, NULL);
            cm_st_check(rep.has_exit == 0 && txt != NULL && strstr(txt, "did not reach a normal exit") != NULL,
                        "handles a trace without an exit record", &n, &failed);
            free(txt);
        } else {
            cm_st_check(0, "handles a trace without an exit record", &n, &failed);
        }
        cm_report_free(&rep);
    }
    unlink(out_text);
    unlink(out_json);
    unlink(out_svg);
    unlink(out_leaks);
    unlink(out_filt);
    unlink(trace_path);
    printf("%d checks, %d failed\n", n, failed);
    return failed == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        cm_print_help(stderr);
        return 2;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0) {
        cm_print_help(stdout);
        return 0;
    }
    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0 || strcmp(argv[1], "version") == 0) {
        printf("cmemprof %s\n", CMEMPROF_VERSION);
        return 0;
    }
    if (strcmp(argv[1], "--selftest") == 0 || strcmp(argv[1], "selftest") == 0)
        return cm_cmd_selftest();
    if (strcmp(argv[1], "run") == 0)
        return cm_cmd_run(argc - 2, argv + 2);
    if (strcmp(argv[1], "report") == 0)
        return cm_cmd_report(argc - 2, argv + 2);
    fprintf(stderr, "cmemprof: unknown command '%s'\n", argv[1]);
    cm_print_help(stderr);
    return 2;
}
