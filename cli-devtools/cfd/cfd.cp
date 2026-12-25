/* bfd — a fast, fd-compatible file finder written in C+.
 *
 * Implements the core of Blood's bfd (0.1.5) with C+ owned resources:
 * a regex/literal/glob matcher, a recursive directory walker, and a
 * documented flag subset.  Unknown or unsupported flags exit 2 with a
 * message instead of being ignored.
 */
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "app/cli_common.hp"

#define BFD_VERSION "0.1.5"
#define BFD_MAX_BUFFER 2048

enum pattern_kind {
    KIND_AUTO = 0,
    KIND_FIXED = 1,
    KIND_GLOB = 2,
    KIND_EXACT = 3,
    KIND_REGEX = 4
};

static void bfd_usage(FILE *out) {
    fprintf(out,
            "bfd %s (C+ port) - a file finder\n\n"
            "usage: bfd [OPTIONS] [PATTERN] [PATH...]\n\n"
            "  -e, --extension EXT     only files with this extension\n"
            "  -t, --type TYPE         f|file d|dir l|symlink x|executable\n"
            "                          e|empty s|socket p|pipe b|block c|char\n"
            "  -d, --max-depth N       do not descend deeper than N\n"
            "      --min-depth N       only entries at least N deep\n"
            "      --exact-depth N     only entries exactly N deep\n"
            "  -H, --hidden            include hidden entries\n"
            "  -I, --no-ignore         do not read ignore files\n"
            "  -u, --unrestricted      --hidden --no-ignore\n"
            "  -L, --follow            follow symbolic links\n"
            "      --no-follow         do not follow symbolic links (default)\n"
            "  -E, --exclude GLOB      skip entries matching GLOB\n"
            "  -S, --size SPEC         [+|-]N[b|k|m|g|t] size filter\n"
            "      --changed-within WHEN   modified within the last WHEN\n"
            "      --changed-before WHEN   modified before the last WHEN\n"
            "  -p, --full-path         match the whole path, not just the name\n"
            "  -i, --ignore-case       fold ASCII case\n"
            "  -s, --case-sensitive    never fold case (smart case is default)\n"
            "  -F, --fixed-strings     PATTERN is a literal substring\n"
            "  -g, --glob              PATTERN is a shell glob\n"
            "      --exact             PATTERN must equal the whole name\n"
            "      --regex             PATTERN is a regular expression (default)\n"
            "  -0, --print0            end each path with NUL\n"
            "  -a, --absolute-path     print absolute paths\n"
            "      --relative-path     undo -a\n"
            "  -1                      stop after the first result\n"
            "      --max-results N     stop after N results\n"
            "  -q, --quiet             no output; exit 1 when nothing matched\n"
            "      --has-results       alias for --quiet\n"
            "      --show-errors       report entries the walk could not read\n"
            "  -j, --threads N         accepted; this port walks sequentially\n"
            "  -h, --help              this text\n"
            "  -V, --version           print version\n\n"
            "Not supported (exit 2): -x/--exec, -X/--exec-batch, -l/--list-details,\n"
            "--color, --hyperlink, --format, --tracked, --owner, --prune,\n"
            "--one-file-system, --path-separator, --ignore-file, --ignore-contain,\n"
            "--and, --base-directory, --search-path, --strip-cwd-prefix, --batch-size.\n",
            BFD_VERSION);
}

class BfdOptions {
    const char *pattern;
    int kind;
    int case_mode; /* 0 smart, 1 ignore case, 2 sensitive */
    int full_path;
    int hidden;
    int no_ignore;
    int follow;
    int print0;
    int absolute;
    int quiet;
    int show_errors;
    int first_only;
    int max_depth_set;
    int min_depth_set;
    unsigned long max_depth;
    unsigned long min_depth;
    unsigned long max_results;
    long long within_secs;
    long long before_secs;
    int has_within;
    int has_before;
    StrVec roots;
    StrVec exts;
    StrVec types;
    StrVec excludes;
    int size_count;
    int size_sign[8];
    unsigned long long size_value[8];

    BfdOptions(void) {
        this->pattern = "";
        this->kind = KIND_AUTO;
        this->case_mode = 0;
        this->full_path = 0;
        this->hidden = 0;
        this->no_ignore = 0;
        this->follow = 0;
        this->print0 = 0;
        this->absolute = 0;
        this->quiet = 0;
        this->show_errors = 0;
        this->first_only = 0;
        this->max_depth_set = 0;
        this->min_depth_set = 0;
        this->max_depth = 0;
        this->min_depth = 0;
        this->max_results = 0;
        this->within_secs = 0;
        this->before_secs = 0;
        this->has_within = 0;
        this->has_before = 0;
        this->size_count = 0;
        this->roots.init();
        this->exts.init();
        this->types.init();
        this->excludes.init();
    }

    int add_size(const char *spec) {
        unsigned long long value = 0;
        int sign = 0;
        const char *p = spec;
        if (this->size_count >= 8)
            return -1;
        if (*p == '+') {
            sign = 1;
            p++;
        } else if (*p == '-') {
            sign = -1;
            p++;
        }
        if (cli_parse_size(p, &value) != 0)
            return -1;
        this->size_sign[this->size_count] = sign;
        this->size_value[this->size_count] = value;
        this->size_count++;
        return 0;
    }

    int add_type(const char *name) {
        char code = '\0';
        if (strcmp(name, "f") == 0 || strcmp(name, "file") == 0)
            code = 'f';
        else if (strcmp(name, "d") == 0 || strcmp(name, "dir") == 0 ||
                 strcmp(name, "directory") == 0)
            code = 'd';
        else if (strcmp(name, "l") == 0 || strcmp(name, "symlink") == 0)
            code = 'l';
        else if (strcmp(name, "x") == 0 || strcmp(name, "executable") == 0)
            code = 'x';
        else if (strcmp(name, "e") == 0 || strcmp(name, "empty") == 0)
            code = 'e';
        else if (strcmp(name, "s") == 0 || strcmp(name, "socket") == 0)
            code = 's';
        else if (strcmp(name, "p") == 0 || strcmp(name, "pipe") == 0 ||
                 strcmp(name, "fifo") == 0)
            code = 'p';
        else if (strcmp(name, "b") == 0 || strcmp(name, "block-device") == 0)
            code = 'b';
        else if (strcmp(name, "c") == 0 || strcmp(name, "char-device") == 0)
            code = 'c';
        else
            return -1;
        return this->types.push(name);
    }

    void drop(void) {
        this->roots.drop();
        this->exts.drop();
        this->types.drop();
        this->excludes.drop();
    }
};

/* Parses relative WHEN values: Ns, Nmin, Nh, Nd, Nw, Nmo, Ny. */
static int bfd_parse_when(const char *text, long long *seconds) {
    char *end = (char *)text;
    unsigned long long value = 0;
    unsigned long long factor = 0;
    if (text == (const char *)0 || *text < '0' || *text > '9')
        return -1;
    errno = 0;
    value = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end == '\0')
        return -1;
    if (strcmp(end, "s") == 0)
        factor = 1ull;
    else if (strcmp(end, "min") == 0)
        factor = 60ull;
    else if (strcmp(end, "h") == 0)
        factor = 3600ull;
    else if (strcmp(end, "d") == 0)
        factor = 86400ull;
    else if (strcmp(end, "w") == 0)
        factor = 604800ull;
    else if (strcmp(end, "mo") == 0)
        factor = 2592000ull;
    else if (strcmp(end, "y") == 0)
        factor = 31536000ull;
    else
        return -1;
    if (factor == 0ull || value > (unsigned long long)LLONG_MAX / factor)
        return -1;
    *seconds = (long long)(value * factor);
    return 0;
}

static int bfd_has_upper(const char *text) {
    const char *p;
    for (p = text; *p != '\0'; p++) {
        if (*p >= 'A' && *p <= 'Z')
            return 1;
    }
    return 0;
}

class BfdMatcher {
    char pattern[BFD_MAX_BUFFER];
    int mode;
    int fold;
    int full_path;
    regex_t re;
    int has_re;
    int compile_error;

    void reset(void) {
        this->pattern[0] = '\0';
        this->mode = KIND_AUTO;
        this->fold = 0;
        this->full_path = 0;
        this->has_re = 0;
        this->compile_error = 0;
    }

    int init(const char *pat, int kind, int case_mode, int full) {
        size_t n = strlen(pat);
        int flags = REG_EXTENDED;
        if (n >= sizeof(this->pattern))
            return -1;
        memcpy(this->pattern, pat, n + 1u);
        this->mode = kind;
        this->full_path = full;
        if (case_mode == 2)
            this->fold = 0;
        else if (case_mode == 1)
            this->fold = 1;
        else
            this->fold = bfd_has_upper(pat) ? 0 : 1;
        this->has_re = 0;
        if (kind == KIND_REGEX || (kind == KIND_AUTO && cli_has_regex_meta(pat))) {
            if (this->fold)
                flags |= REG_ICASE;
            if (regcomp(&this->re, pat, flags) != 0) {
                this->compile_error = 1;
                return -1;
            }
            this->has_re = 1;
        }
        return 0;
    }

    int matches(const char *leaf, const char *path) {
        const char *candidate = leaf;
        if (this->pattern[0] == '\0')
            return 1;
        if (this->full_path || strchr(this->pattern, '/') != (char *)0)
            candidate = path;
        if (this->has_re)
            return regexec(&this->re, candidate, 0, (regmatch_t *)0, 0) == 0;
        if (this->mode == KIND_GLOB)
            return cli_glob_match(this->pattern, candidate, this->fold);
        if (this->mode == KIND_EXACT)
            return cli_exact_match(this->pattern, candidate, this->fold);
        return cli_contains(candidate, this->pattern, this->fold);
    }

    int failed(void) { return this->compile_error; }

    void drop(void) {
        if (this->has_re)
            regfree(&this->re);
        this->has_re = 0;
    }
};

class BfdFinder {
    BfdOptions *opts;
    BfdMatcher matcher;
    IgnoreRules rules;
    const char *current_root;
    unsigned long found;
    int stop;
    int searched_roots;
    dev_t *anc_dev;
    ino_t *anc_ino;
    size_t anc_cap;

    BfdFinder(void) {
        this->opts = (BfdOptions *)0;
        this->current_root = ".";
        this->found = 0;
        this->stop = 0;
        this->searched_roots = 0;
        this->anc_dev = (dev_t *)0;
        this->anc_ino = (ino_t *)0;
        this->anc_cap = 0;
        this->matcher.reset();
        this->rules.init();
    }

    int anc_reserve(size_t need) {
        size_t next;
        dev_t *nd;
        ino_t *ni;
        size_t i;
        if (need <= this->anc_cap)
            return 0;
        next = this->anc_cap == 0u ? (size_t)64 : this->anc_cap;
        while (next < need) {
            if (next > ((size_t)-1) / 2u)
                return -1;
            next *= 2u;
        }
        nd = (dev_t *)stdlib_calloc(next, sizeof(dev_t));
        ni = (ino_t *)stdlib_calloc(next, sizeof(ino_t));
        if (nd == (dev_t *)0 || ni == (ino_t *)0) {
            if (nd != (dev_t *)0)
                stdlib_release(nd);
            if (ni != (ino_t *)0)
                stdlib_release(ni);
            return -1;
        }
        for (i = 0; i < this->anc_cap; i++) {
            nd[i] = this->anc_dev[i];
            ni[i] = this->anc_ino[i];
        }
        if (this->anc_dev != (dev_t *)0)
            stdlib_release(this->anc_dev);
        if (this->anc_ino != (ino_t *)0)
            stdlib_release(this->anc_ino);
        this->anc_dev = nd;
        this->anc_ino = ni;
        this->anc_cap = next;
        return 0;
    }

    int setup_error(void) { return this->matcher.failed() ? -2 : -1; }
    void cleanup(void) {
        this->matcher.drop();
        this->rules.drop();
        if (this->anc_dev != (dev_t *)0)
            stdlib_release(this->anc_dev);
        if (this->anc_ino != (ino_t *)0)
            stdlib_release(this->anc_ino);
        this->anc_dev = (dev_t *)0;
        this->anc_ino = (ino_t *)0;
        this->anc_cap = 0;
    }
    int should_stop(void) { return this->stop; }
    int roots_searched(void) { return this->searched_roots; }
    unsigned long found_count(void) { return this->found; }

    int setup(BfdOptions *options) {
        int i;
        this->opts = options;
        this->found = 0;
        this->stop = 0;
        this->searched_roots = 0;
        if (this->matcher.init(options->pattern, options->kind,
                               options->case_mode, options->full_path) != 0) {
            if (this->matcher.failed()) {
                fprintf(stderr, "bfd: invalid regular expression '%s'\n",
                        options->pattern);
                return -2;
            }
            return -1;
        }
        if (options->no_ignore)
            this->rules.disable();
        for (i = 0; i < options->exts.size(); i++) {
            const char *ext = options->exts.at(i);
            if (*ext == '.')
                ext++;
            if (*ext == '\0')
                return -1;
        }
        return 0;
    }

    int has_extension(const char *name) {
        int i;
        size_t nlen = strlen(name);
        for (i = 0; i < (int)this->opts->exts.size(); i++) {
            const char *ext = this->opts->exts.at(i);
            size_t elen;
            if (*ext == '.')
                ext++;
            elen = strlen(ext);
            if (elen + 1u <= nlen) {
                char prev = 0;
                __builtin_memcpy(&prev, name + nlen - elen - 1u, 1);
                if (prev == '.' && strcmp(name + nlen - elen, ext) == 0)
                    return 1;
            }
        }
        return 0;
    }

    int is_empty_dir(const char *path) {
        DIR *d = opendir(path);
        struct dirent *ent;
        int empty = 1;
        if (d == (DIR *)0)
            return 0;
        while ((ent = readdir(d)) != (struct dirent *)0) {
            if (strcmp(ent->d_name, ".") != 0 &&
                strcmp(ent->d_name, "..") != 0) {
                empty = 0;
                break;
            }
        }
        closedir(d);
        return empty;
    }

    int type_matches(const struct stat *st, const struct stat *lst,
                     const char *path) {
        int i;
        if (this->opts->types.size() == 0u)
            return 1;
        for (i = 0; i < (int)this->opts->types.size(); i++) {
            const char *name = this->opts->types.at(i);
            char code = '\0';
            if (strcmp(name, "f") == 0 || strcmp(name, "file") == 0)
                code = 'f';
            else if (strcmp(name, "d") == 0 || strcmp(name, "dir") == 0 ||
                     strcmp(name, "directory") == 0)
                code = 'd';
            else if (strcmp(name, "l") == 0 || strcmp(name, "symlink") == 0)
                code = 'l';
            else if (strcmp(name, "x") == 0 || strcmp(name, "executable") == 0)
                code = 'x';
            else if (strcmp(name, "e") == 0 || strcmp(name, "empty") == 0)
                code = 'e';
            else if (strcmp(name, "s") == 0 || strcmp(name, "socket") == 0)
                code = 's';
            else if (strcmp(name, "p") == 0 || strcmp(name, "pipe") == 0 ||
                     strcmp(name, "fifo") == 0)
                code = 'p';
            else if (strcmp(name, "b") == 0 || strcmp(name, "block-device") == 0)
                code = 'b';
            else if (strcmp(name, "c") == 0 || strcmp(name, "char-device") == 0)
                code = 'c';
            if (code == 'f' && S_ISREG(st->st_mode))
                return 1;
            if (code == 'd' && S_ISDIR(st->st_mode))
                return 1;
            if (code == 'l' && S_ISLNK(lst->st_mode))
                return 1;
            if (code == 'x' && S_ISREG(st->st_mode) &&
                access(path, X_OK) == 0)
                return 1;
            if (code == 'e') {
                if (S_ISDIR(st->st_mode) && this->is_empty_dir(path))
                    return 1;
                if (S_ISREG(st->st_mode) && st->st_size == 0)
                    return 1;
            }
            if (code == 's' && S_ISSOCK(st->st_mode))
                return 1;
            if (code == 'p' && S_ISFIFO(st->st_mode))
                return 1;
            if (code == 'b' && S_ISBLK(st->st_mode))
                return 1;
            if (code == 'c' && S_ISCHR(st->st_mode))
                return 1;
        }
        return 0;
    }

    int size_matches(const struct stat *st) {
        int i;
        for (i = 0; i < this->opts->size_count; i++) {
            unsigned long long size = (unsigned long long)st->st_size;
            if (this->opts->size_sign[i] > 0 && size < this->opts->size_value[i])
                return 0;
            if (this->opts->size_sign[i] < 0 && size > this->opts->size_value[i])
                return 0;
            if (this->opts->size_sign[i] == 0 &&
                size != this->opts->size_value[i])
                return 0;
        }
        return 1;
    }

    int time_matches(const struct stat *st, time_t now) {
        long long mtime = (long long)st->st_mtime;
        if (this->opts->has_within &&
            mtime < (long long)now - this->opts->within_secs)
            return 0;
        if (this->opts->has_before &&
            mtime > (long long)now - this->opts->before_secs)
            return 0;
        return 1;
    }

    int excluded(const char *name, const char *rel) {
        int i;
        for (i = 0; i < (int)this->opts->excludes.size(); i++) {
            const char *pat = this->opts->excludes.at(i);
            if (cli_glob_match(pat, name, 0) || cli_glob_match(pat, rel, 0))
                return 1;
        }
        return 0;
    }

    void emit_path(const char *display, int is_dir) {
        char out[PATH_MAX + 8];
        char full[PATH_MAX];
        const char *shown = display;
        if (this->opts->absolute) {
            if (realpath(display, full) != (char *)0) {
                shown = full;
            } else if (display[0] != '/') {
                const char *rel = display;
                char cwd[PATH_MAX];
                if (strncmp(rel, "./", 2) == 0)
                    rel += 2;
                if (getcwd(cwd, sizeof(cwd)) != (char *)0 &&
                    cli_join_path(cwd, rel, full, sizeof(full)) == 0)
                    shown = full;
            }
        }
        if (strncmp(shown, "./", 2) == 0)
            shown += 2;
        snprintf(out, sizeof(out), "%s%s", shown, is_dir ? "/" : "");
        if (this->opts->print0) {
            size_t n = strlen(out);
            out[n] = '\0';
            {
                size_t wrote = fwrite(out, 1, n + 1u, stdout);
                if (wrote != n + 1u)
                    return;
            }
        } else {
            fprintf(stdout, "%s\n", out);
        }
    }

    int consider(const char *name, const char *rel, int depth,
                 const struct stat *st, const struct stat *lst, int is_dir) {
        char display[PATH_MAX];
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            return 0;
        if (!this->opts->hidden && cli_is_hidden_name(name))
            return 0;
        if (this->rules.matches(rel, name, is_dir))
            return 0;
        if (this->excluded(name, rel))
            return 0;
        if (depth < (int)this->opts->min_depth)
            return 0;
        if (this->opts->exts.size() > 0u) {
            if (is_dir || !this->has_extension(name))
                return 0;
        }
        if (cli_join_path(this->current_root, rel, display,
                          sizeof(display)) != 0)
            return 0;
        if (!this->type_matches(st, lst, display))
            return 0;
        if (!this->size_matches(st))
            return 0;
        if (!this->time_matches(st, time((time_t *)0)))
            return 0;
        if (!this->matcher.matches(name, display))
            return 0;
        if (this->opts->quiet) {
            this->found++;
            this->stop = 1;
            return 1;
        }
        this->emit_path(display, is_dir);
        this->found++;
        if (this->opts->first_only ||
            (this->opts->max_results > 0u &&
             this->found >= this->opts->max_results))
            this->stop = 1;
        return this->stop;
    }

    int walk_dir(const char *root, const char *rel, int depth, int anc_count) {
        char dirpath[PATH_MAX];
        char child_rel[PATH_MAX];
        char child_path[PATH_MAX];
        DIR *d;
        struct dirent *ent;
        if (this->stop)
            return 0;
        if (this->opts->max_depth_set &&
            (unsigned long)depth > this->opts->max_depth)
            return 0;
        if (rel[0] == '\0') {
            if (strlen(root) >= sizeof(dirpath))
                return -1;
            memcpy(dirpath, root, strlen(root) + 1u);
        } else if (cli_join_path(root, rel, dirpath, sizeof(dirpath)) != 0) {
            return -1;
        }
        d = opendir(dirpath);
        if (d == (DIR *)0) {
            if (this->opts->show_errors)
                cli_perror_path("bfd", dirpath);
            return -1;
        }
        while (!this->stop && (ent = readdir(d)) != (struct dirent *)0) {
            const char *name = ent->d_name;
            struct stat lst = {0};
            struct stat st = {0};
            int is_link = 0;
            int is_dir = 0;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
                continue;
            if (!this->opts->hidden && cli_is_hidden_name(name))
                continue;
            if (rel[0] == '\0') {
                if (strlen(name) >= sizeof(child_rel))
                    continue;
                memcpy(child_rel, name, strlen(name) + 1u);
            } else if (cli_join_path(rel, name, child_rel,
                                     sizeof(child_rel)) != 0) {
                continue;
            }
            if (cli_join_path(root, child_rel, child_path,
                              sizeof(child_path)) != 0)
                continue;
            if (lstat(child_path, &lst) != 0) {
                if (this->opts->show_errors)
                    cli_perror_path("bfd", child_path);
                continue;
            }
            is_link = S_ISLNK(lst.st_mode) ? 1 : 0;
            if (this->opts->follow && is_link) {
                if (stat(child_path, &st) != 0) {
                    if (this->opts->show_errors)
                        cli_perror_path("bfd", child_path);
                    continue;
                }
            } else {
                st = lst;
            }
            is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
            if (this->consider(name, child_rel, depth, &st, &lst, is_dir))
                break;
            if (is_dir && !this->stop) {
                int blocked = 0;
                int j;
                if (!this->opts->follow && is_link)
                    continue;
                if (this->opts->max_depth_set &&
                    (unsigned long)depth >= this->opts->max_depth)
                    continue;
                for (j = 0; j < anc_count; j++) {
                    if (this->anc_dev[j] == st.st_dev &&
                        this->anc_ino[j] == st.st_ino) {
                        blocked = 1;
                        break;
                    }
                }
                if (blocked ||
                    this->anc_reserve((size_t)anc_count + 1u) != 0)
                    continue;
                this->anc_dev[anc_count] = st.st_dev;
                this->anc_ino[anc_count] = st.st_ino;
                this->walk_dir(root, child_rel, depth + 1, anc_count + 1);
            }
        }
        closedir(d);
        return 0;
    }

    int consider_root(const char *root) {
        struct stat lst = {0};
        struct stat st = {0};
        int is_link = 0;
        int is_dir = 0;
        this->current_root = root;
        if (lstat(root, &lst) != 0) {
            if (this->opts->show_errors)
                cli_perror_path("bfd", root);
            return -1;
        }
        this->searched_roots++;
        if (!this->opts->no_ignore)
            this->rules.load_root(root);
        is_link = S_ISLNK(lst.st_mode) ? 1 : 0;
        if (this->opts->follow && is_link) {
            if (stat(root, &st) != 0) {
                if (this->opts->show_errors)
                    cli_perror_path("bfd", root);
                return -1;
            }
        } else {
            st = lst;
        }
        is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
        if (is_dir) {
            if (this->anc_reserve(1u) != 0)
                return -1;
            this->anc_dev[0] = st.st_dev;
            this->anc_ino[0] = st.st_ino;
            if (this->walk_dir(root, "", 1, 1) != 0)
                return -1;
        } else {
            const char *base = root;
            const char *slash = strrchr(root, '/');
            if (slash != (const char *)0)
                base = slash + 1;
            if (!this->opts->hidden && cli_is_hidden_name(base))
                return 0;
            if (!this->opts->no_ignore &&
                this->rules.matches(base, base, 0))
                return 0;
            if (this->excluded(base, base))
                return 0;
            if (this->opts->exts.size() > 0u && !this->has_extension(base))
                return 0;
            if (!this->type_matches(&st, &lst, root))
                return 0;
            if (!this->size_matches(&st))
                return 0;
            if (!this->time_matches(&st, time((time_t *)0)))
                return 0;
            if (!this->matcher.matches(base, root))
                return 0;
            if (this->opts->quiet) {
                this->found++;
                this->stop = 1;
            } else {
                this->emit_path(root, 0);
                this->found++;
            }
        }
        return 0;
    }
};

static int bfd_parse_args(BfdOptions *o, int argc, char **argv) {
    int i = 1;
    int have_pattern = 0;
    while (i < argc) {
        const char *arg = cli_argv_get(argv, i);
        if (strcmp(arg, "--") == 0) {
            i++;
            while (i < argc) {
                const char *arg2 = cli_argv_get(argv, i);
                if (!have_pattern) {
                    o->pattern = arg2;
                    have_pattern = 1;
                } else if (o->roots.push(arg2) != 0) {
                    return -1;
                }
                i++;
            }
            break;
        }
        if (arg[0] == '-' && arg[1] != '\0') {
            const char *value = arg;
            int has_value = 0;
            char name[256];
            const char *eq = strchr(arg, '=');
            size_t nlen;
            if (arg[1] != '-' && arg[2] != '\0' &&
                strchr("etdESj", arg[1]) != (char *)0) {
                name[0] = '-';
                name[1] = arg[1];
                name[2] = '\0';
                value = arg + 2;
                has_value = 1;
            } else if (eq != (const char *)0) {
                nlen = (size_t)(eq - arg);
                if (nlen >= sizeof(name))
                    return -1;
                memcpy(name, arg, nlen);
                name[nlen] = '\0';
                value = eq + 1;
                has_value = 1;
            } else {
                if (strlen(arg) >= sizeof(name))
                    return -1;
                memcpy(name, arg, strlen(arg) + 1u);
            }
            if (strcmp(name, "-h") == 0 || strcmp(name, "--help") == 0) {
                bfd_usage(stdout);
                return 1;
            }
            if (strcmp(name, "-V") == 0 || strcmp(name, "--version") == 0) {
                printf("bfd %s (C+ port)\n", BFD_VERSION);
                return 1;
            }
            if (strcmp(name, "-H") == 0 || strcmp(name, "--hidden") == 0) {
                o->hidden = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-I") == 0 || strcmp(name, "--no-ignore") == 0) {
                o->no_ignore = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-u") == 0 || strcmp(name, "--unrestricted") == 0) {
                o->hidden = 1;
                o->no_ignore = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-L") == 0 || strcmp(name, "--follow") == 0) {
                o->follow = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--no-follow") == 0) {
                o->follow = 0;
                i++;
                continue;
            }
            if (strcmp(name, "-p") == 0 || strcmp(name, "--full-path") == 0) {
                o->full_path = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-i") == 0 || strcmp(name, "--ignore-case") == 0) {
                o->case_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-s") == 0 || strcmp(name, "--case-sensitive") == 0) {
                o->case_mode = 2;
                i++;
                continue;
            }
            if (strcmp(name, "-F") == 0 || strcmp(name, "--fixed-strings") == 0 ||
                strcmp(name, "--literal") == 0) {
                o->kind = KIND_FIXED;
                i++;
                continue;
            }
            if (strcmp(name, "-g") == 0 || strcmp(name, "--glob") == 0) {
                o->kind = KIND_GLOB;
                i++;
                continue;
            }
            if (strcmp(name, "--exact") == 0) {
                o->kind = KIND_EXACT;
                i++;
                continue;
            }
            if (strcmp(name, "--regex") == 0) {
                o->kind = KIND_REGEX;
                i++;
                continue;
            }
            if (strcmp(name, "-0") == 0 || strcmp(name, "--print0") == 0) {
                o->print0 = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-a") == 0 || strcmp(name, "--absolute-path") == 0) {
                o->absolute = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--relative-path") == 0) {
                o->absolute = 0;
                i++;
                continue;
            }
            if (strcmp(name, "-1") == 0) {
                o->first_only = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-q") == 0 || strcmp(name, "--quiet") == 0 ||
                strcmp(name, "--has-results") == 0) {
                o->quiet = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--show-errors") == 0) {
                o->show_errors = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-e") == 0 || strcmp(name, "--extension") == 0 ||
                strcmp(name, "-t") == 0 || strcmp(name, "--type") == 0 ||
                strcmp(name, "-d") == 0 || strcmp(name, "--max-depth") == 0 ||
                strcmp(name, "--min-depth") == 0 ||
                strcmp(name, "--exact-depth") == 0 ||
                strcmp(name, "-E") == 0 || strcmp(name, "--exclude") == 0 ||
                strcmp(name, "-S") == 0 || strcmp(name, "--size") == 0 ||
                strcmp(name, "--changed-within") == 0 ||
                strcmp(name, "--changed-before") == 0 ||
                strcmp(name, "-j") == 0 || strcmp(name, "--threads") == 0 ||
                strcmp(name, "--max-results") == 0) {
                unsigned long num = 0;
                if (!has_value) {
                    if (i + 1 >= argc)
                        return -2;
                    value = cli_argv_get(argv, i + 1);
                    i += 2;
                } else {
                    i++;
                }
                if (strcmp(name, "-e") == 0 || strcmp(name, "--extension") == 0) {
                    if (o->exts.push(value) != 0)
                        return -1;
                } else if (strcmp(name, "-t") == 0 || strcmp(name, "--type") == 0) {
                    if (o->add_type(value) != 0)
                        return -1;
                } else if (strcmp(name, "-d") == 0 || strcmp(name, "--max-depth") == 0) {
                    if (cli_parse_ulong(value, &num) != 0)
                        return -1;
                    o->max_depth = num;
                    o->max_depth_set = 1;
                } else if (strcmp(name, "--min-depth") == 0) {
                    if (cli_parse_ulong(value, &num) != 0)
                        return -1;
                    o->min_depth = num;
                    o->min_depth_set = 1;
                } else if (strcmp(name, "--exact-depth") == 0) {
                    if (cli_parse_ulong(value, &num) != 0)
                        return -1;
                    o->min_depth = num;
                    o->min_depth_set = 1;
                    o->max_depth = num;
                    o->max_depth_set = 1;
                } else if (strcmp(name, "-E") == 0 || strcmp(name, "--exclude") == 0) {
                    if (o->excludes.push(value) != 0)
                        return -1;
                } else if (strcmp(name, "-S") == 0 || strcmp(name, "--size") == 0) {
                    if (o->add_size(value) != 0)
                        return -1;
                } else if (strcmp(name, "--changed-within") == 0) {
                    if (bfd_parse_when(value, &o->within_secs) != 0)
                        return -1;
                    o->has_within = 1;
                } else if (strcmp(name, "--changed-before") == 0) {
                    if (bfd_parse_when(value, &o->before_secs) != 0)
                        return -1;
                    o->has_before = 1;
                } else if (strcmp(name, "-j") == 0 || strcmp(name, "--threads") == 0) {
                    if (cli_parse_ulong(value, &num) != 0)
                        return -1;
                } else if (strcmp(name, "--max-results") == 0) {
                    if (cli_parse_ulong(value, &num) != 0 || num == 0u)
                        return -1;
                    o->max_results = num;
                }
                continue;
            }
            fprintf(stderr, "bfd: unsupported or unknown option '%s'\n", arg);
            return -2;
        }
        if (!have_pattern) {
            o->pattern = arg;
            have_pattern = 1;
        } else if (o->roots.push(arg) != 0) {
            return -1;
        }
        i++;
    }
    if (o->roots.size() == 0u) {
        if (o->roots.push(".") != 0)
            return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    BfdOptions opts = BfdOptions();
    BfdFinder finder = BfdFinder();
    int rc = bfd_parse_args(&opts, argc, argv);
    int status = 0;
    size_t r;
    if (rc == 1)
        return 0;
    if (rc == -2)
        return 2;
    if (rc != 0) {
        fprintf(stderr, "bfd: invalid option value\n");
        return 2;
    }
    {
        int setup_rc = finder.setup(&opts);
        if (setup_rc != 0) {
            if (setup_rc != -2)
                fprintf(stderr, "bfd: invalid option value\n");
            return 2;
        }
    }
    for (r = 0; r < opts.roots.size(); r++) {
        if (finder.consider_root(opts.roots.at(r)) < 0)
            status = 1;
        if (finder.should_stop())
            break;
    }
    if (finder.roots_searched() == 0)
        status = 1;
    if (opts.quiet)
        status = finder.found_count() > 0 ? 0 : 1;
    finder.cleanup();
    opts.drop();
    return status;
}
