/* ccoreutils — busybox-style multicall of 30 core Unix utilities in Modern C+.
 *
 * Invoke as `ccoreutils <utility> [args...]` or through a symlink/hardlink
 * named after the utility (bin/ls -> ccoreutils).
 */
#include "selftest.hp"

static const char *cc_util_list =
    "ls cat cp mv rm mkdir touch head tail wc sort uniq cut tr tee stat chmod "
    "find xargs sha256sum base64 date sleep env printf seq ln readlink du df";

static int cc_is_utility(const char *name) {
    if (name == (const char *)0)
        return 0;
    return strstr(cc_util_list, name) != (const char *)0 && 1;
}

static int cc_known_utility(const char *name) {
    static const char *names[] = {
        "ls", "cat", "cp", "mv", "rm", "mkdir", "touch", "head", "tail", "wc",
        "sort", "uniq", "cut", "tr", "tee", "stat", "chmod", "find", "xargs",
        "sha256sum", "base64", "date", "sleep", "env", "printf", "seq", "ln",
        "readlink", "du", "df", (const char *)0
    };
    int i;
    for (i = 0; names[i] != (const char *)0; i++) {
        if (strcmp(names[i], name) == 0)
            return 1;
    }
    return 0;
}

static int cc_dispatch(const char *util, int argc, char **argv) {
    cc_set_prog(util);
    if (strcmp(util, "ls") == 0) return cc_ls(argc, argv);
    if (strcmp(util, "cat") == 0) return cc_cat(argc, argv);
    if (strcmp(util, "cp") == 0) return cc_cp(argc, argv);
    if (strcmp(util, "mv") == 0) return cc_mv(argc, argv);
    if (strcmp(util, "rm") == 0) return cc_rm(argc, argv);
    if (strcmp(util, "mkdir") == 0) return cc_mkdir(argc, argv);
    if (strcmp(util, "touch") == 0) return cc_touch(argc, argv);
    if (strcmp(util, "head") == 0) return cc_head(argc, argv);
    if (strcmp(util, "tail") == 0) return cc_tail(argc, argv);
    if (strcmp(util, "wc") == 0) return cc_wc(argc, argv);
    if (strcmp(util, "sort") == 0) return cc_sort(argc, argv);
    if (strcmp(util, "uniq") == 0) return cc_uniq(argc, argv);
    if (strcmp(util, "cut") == 0) return cc_cut(argc, argv);
    if (strcmp(util, "tr") == 0) return cc_tr(argc, argv);
    if (strcmp(util, "tee") == 0) return cc_tee(argc, argv);
    if (strcmp(util, "stat") == 0) return cc_stat(argc, argv);
    if (strcmp(util, "chmod") == 0) return cc_chmod(argc, argv);
    if (strcmp(util, "find") == 0) return cc_find(argc, argv);
    if (strcmp(util, "xargs") == 0) return cc_xargs(argc, argv);
    if (strcmp(util, "sha256sum") == 0) return cc_sha256sum(argc, argv);
    if (strcmp(util, "base64") == 0) return cc_base64(argc, argv);
    if (strcmp(util, "date") == 0) return cc_date(argc, argv);
    if (strcmp(util, "sleep") == 0) return cc_sleep(argc, argv);
    if (strcmp(util, "env") == 0) return cc_env(argc, argv);
    if (strcmp(util, "printf") == 0) return cc_printf(argc, argv);
    if (strcmp(util, "seq") == 0) return cc_seq(argc, argv);
    if (strcmp(util, "ln") == 0) return cc_ln(argc, argv);
    if (strcmp(util, "readlink") == 0) return cc_readlink(argc, argv);
    if (strcmp(util, "du") == 0) return cc_du(argc, argv);
    if (strcmp(util, "df") == 0) return cc_df(argc, argv);
    return 2;
}

static void cc_print_version(void) {
    printf("%s %s\n", CC_NAME, CC_VERSION);
    printf("Modern C+ core Unix utilities (multicall); compiler C+ 0.3.3-alpha, safe mode\n");
    printf("Utilities: %s\n", cc_util_list);
}

static void cc_print_help(void) {
    printf("Usage: %s <utility> [args...]\n", CC_NAME);
    printf("       <utility> [args...]        (when invoked via a symlink or hard link)\n");
    printf("\n");
    printf("Utilities:\n");
    printf("  file:    ls cat cp mv rm mkdir touch stat chmod ln readlink du df\n");
    printf("  text:    head tail wc sort uniq cut tr tee sha256sum base64\n");
    printf("  process: find xargs env printf seq date sleep\n");
    printf("\n");
    printf("Options:\n");
    printf("  --help      show this help\n");
    printf("  --version   show version information\n");
    printf("  --selftest  run built-in end-to-end self-test\n");
    printf("  --list      list the available utilities\n");
    printf("\n");
    printf("Every utility implements POSIX flags and `--help`; unsupported flags\n");
    printf("report an error.  See apps/ccoreutils/README.md for the compatibility matrix.\n");
}

static void cc_selftest_resolve_self(const char *argv0) {
    char resolved[PATH_MAX];
    if (realpath(argv0, resolved) != (char *)0) {
        snprintf(selftest_self, sizeof(selftest_self), "%s", resolved);
        return;
    }
    {
        char *cwd = getcwd((char *)0, 0);
        if (cwd != (char *)0) {
            snprintf(selftest_self, sizeof(selftest_self), "%s/%s", cwd, argv0);
            free(cwd);
            return;
        }
    }
    snprintf(selftest_self, sizeof(selftest_self), "%s", argv0);
}

int main(int argc, char **argv) {
    const char *argv0 = cc_argv_get(argv, 0);
    char base[64];
    cc_basename(argv0, base, sizeof(base));
    if (cc_known_utility(base)) {
        cc_set_prog(base);
        return cc_dispatch(base, argc, argv);
    }
    if (argc < 2) {
        cc_print_help();
        return 2;
    }
    {
        const char *first = cc_argv_get(argv, 1);
        if (strcmp(first, "--help") == 0 || strcmp(first, "-h") == 0 || strcmp(first, "help") == 0) {
            cc_print_help();
            return 0;
        }
        if (strcmp(first, "--version") == 0 || strcmp(first, "-V") == 0 || strcmp(first, "-v") == 0) {
            cc_print_version();
            return 0;
        }
        if (strcmp(first, "--list") == 0) {
            printf("%s\n", cc_util_list);
            return 0;
        }
        if (strcmp(first, "--selftest") == 0) {
            cc_selftest_resolve_self(argv0);
            return cc_selftest();
        }
    }
    {
        const char *util = cc_argv_get(argv, 1);
        char sub_base[64];
        if (cc_known_utility(util)) {
            return cc_dispatch(util, argc - 1, argv + 1);
        }
        /* a symlinked name passed as the first argument may include a path */
        cc_basename(util, sub_base, sizeof(sub_base));
        if (cc_known_utility(sub_base)) {
            return cc_dispatch(sub_base, argc - 1, argv + 1);
        }
        fprintf(stderr, "%s: unknown utility '%s'\n", CC_NAME, util);
        fprintf(stderr, "Run '%s --help' for the list of utilities.\n", CC_NAME);
        return 2;
    }
}
