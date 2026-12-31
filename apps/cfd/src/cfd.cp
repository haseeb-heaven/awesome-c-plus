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
#include <pthread.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "cli_common.hp"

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

/* Worker-local output buffer for parallel subtree walks. */
class GrowBuf {
    char *bytes;
    size_t len;
    size_t cap;

    GrowBuf() {
        this->bytes = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void drop(void) {
        if (this->bytes != (char *)0)
            cplus_release(this->bytes);
        this->bytes = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    size_t size(void) { return this->len; }
    const char *data(void) { return this->bytes == (char *)0 ? "" : this->bytes; }

    int append(const char *src, size_t n) {
        if (n == 0u)
            return 0;
        if (this->len + n > this->cap) {
            size_t next = this->cap == 0u ? (size_t)4096 : this->cap;
            char *grown;
            while (next < this->len + n)
                next *= 2u;
            grown = (char *)cplus_alloc(next);
            if (grown == (char *)0)
                return -1;
            if (this->bytes != (char *)0) {
                memcpy(grown, this->bytes, this->len);
                cplus_release(this->bytes);
            }
            this->bytes = grown;
            this->cap = next;
        }
        memcpy(this->bytes + this->len, src, n);
        this->len += n;
        return 0;
    }

    int append_c(char c) { return this->append(&c, 1u); }
};

class ParArg {
    void *finder;
    const char *root;
    char **names;
    GrowBuf *bufs;
    size_t count;
    size_t *next;
};

static void *bfd_par_proc(void *p);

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

static int bfd_is_regex_meta(char c) {
    return strchr(".^$*+?()[]{}|", c) != (char *)0;
}

/* Literal prefix/suffix that every match of an unanchored-anywhere regex must
 * contain: the leading literal text is a required substring, and the trailing
 * literal text before a final '$' is a required suffix.  Used only as a cheap
 * rejection filter before regexec. */
static void bfd_regex_affixes(const char *pat, char *prefix, size_t *plen,
                              char *suffix, size_t *slen) {
    size_t n = strlen(pat);
    size_t i = 0;
    size_t j;
    size_t k;
    *plen = 0;
    *slen = 0;
    if (n > 0u && pat[0] == '^')
        i = 1u;
    while (i < n) {
        char c = pat[i];
        if (c == '\\') {
            if (i + 1u < n &&
                (bfd_is_regex_meta(pat[i + 1u]) || pat[i + 1u] == '\\')) {
                if (*plen < 255u)
                    prefix[(*plen)++] = pat[i + 1u];
                i += 2u;
                continue;
            }
            break;
        }
        if (bfd_is_regex_meta(c))
            break;
        if (*plen < 255u)
            prefix[(*plen)++] = c;
        i++;
    }
    prefix[*plen] = '\0';
    if (n == 0u || pat[n - 1u] != '$')
        return;
    j = n - 1u;
    {
        size_t back = 0;
        size_t q = j;
        while (q > 0u && pat[q - 1u] == '\\') {
            back++;
            q--;
        }
        if ((back & 1u) != 0u)
            return;
    }
    while (j > 0u) {
        char c = pat[j - 1u];
        if (c == '\\') {
            if (j >= 2u &&
                (bfd_is_regex_meta(pat[j - 2u]) || pat[j - 2u] == '\\')) {
                if (*slen < 255u)
                    suffix[*slen] = pat[j - 2u];
                (*slen)++;
                j -= 2u;
                continue;
            }
            break;
        }
        if (bfd_is_regex_meta(c))
            break;
        if (*slen < 255u)
            suffix[*slen] = c;
        (*slen)++;
        j--;
    }
    for (k = 0; k < *slen / 2u; k++) {
        char t = suffix[k];
        suffix[k] = suffix[*slen - 1u - k];
        suffix[*slen - 1u - k] = t;
    }
    suffix[*slen] = '\0';
}


static int bfd_compile_simple_re(const char *pat, unsigned char *kind,
                                 char *chr, size_t *out_n, int *out_bol,
                                 int *out_eol) {
    size_t n = strlen(pat);
    size_t i = 0;
    size_t end = n;
    size_t count = 0;
    int bol = 0;
    int eol = 0;
    int stars = 0;
    if (n > 0u && pat[0] == '^') {
        bol = 1;
        i = 1u;
    }
    if (end > i && pat[end - 1u] == '$') {
        size_t back = 0;
        size_t q = end - 1u;
        while (q > 0u && pat[q - 1u] == '\\') {
            back++;
            q--;
        }
        if ((back & 1u) == 0u) {
            eol = 1;
            end--;
        }
    }
    while (i < end) {
        char c = pat[i];
        if (count >= 250u)
            return 0;
        if (c == '\\') {
            if (i + 1u >= end)
                return 0;
            {
                char x = pat[i + 1u];
                if (!bfd_is_regex_meta(x) && x != '\\')
                    return 0;
                kind[count] = 0;
                chr[count] = x;
                count++;
                i += 2u;
            }
            continue;
        }
        if (c == '.') {
            if (i + 1u < end && pat[i + 1u] == '*') {
                if (stars > 0)
                    return 0;
                stars++;
                kind[count] = 2;
                chr[count] = 0;
                count++;
                i += 2u;
                continue;
            }
            kind[count] = 1;
            chr[count] = 0;
            count++;
            i++;
            continue;
        }
        if (bfd_is_regex_meta(c))
            return 0;
        kind[count] = 0;
        chr[count] = c;
        count++;
        i++;
    }
    *out_n = count;
    *out_bol = bol;
    *out_eol = eol;
    return 1;
}

static int bfd_simple_seq(const unsigned char *kind, const char *chr,
                          size_t from, size_t to, const char *s, size_t slen,
                          size_t pos, size_t *out_pos) {
    size_t i;
    for (i = from; i < to; i++) {
        if (pos >= slen)
            return 0;
        if (kind[i] == 0 && s[pos] != chr[i])
            return 0;
        pos++;
    }
    *out_pos = pos;
    return 1;
}

static int bfd_simple_match(const unsigned char *kind, const char *chr,
                            size_t n, int bol, int eol, const char *s) {
    size_t slen = strlen(s);
    size_t star = n;
    size_t start;
    size_t i;
    for (i = 0; i < n; i++) {
        if (kind[i] == 2) {
            star = i;
            break;
        }
    }
    for (start = 0; start <= slen; start++) {
        if (bol && start != 0u)
            break;
        if (star == n) {
            size_t e = 0;
            if (bfd_simple_seq(kind, chr, 0, n, s, slen, start, &e)) {
                if (!eol || e == slen)
                    return 1;
            }
        } else {
            size_t head_end = 0;
            size_t gap;
            if (!bfd_simple_seq(kind, chr, 0, star, s, slen, start, &head_end))
                continue;
            for (gap = slen - head_end + 1u; gap > 0u; gap--) {
                size_t tail_start = head_end + (gap - 1u);
                size_t e = 0;
                if (bfd_simple_seq(kind, chr, star + 1u, n, s, slen,
                                   tail_start, &e)) {
                    if (!eol || e == slen)
                        return 1;
                }
            }
        }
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
    char re_prefix[256];
    char re_suffix[256];
    size_t re_prefix_len;
    size_t re_suffix_len;
    int simple_re;
    int re_bol;
    int re_eol;
    unsigned char re_kind[256];
    char re_chr[256];
    size_t re_tok_len;

    void reset(void) {
        this->pattern[0] = '\0';
        this->mode = KIND_AUTO;
        this->fold = 0;
        this->full_path = 0;
        this->has_re = 0;
        this->compile_error = 0;
        this->re_prefix[0] = '\0';
        this->re_suffix[0] = '\0';
        this->re_prefix_len = 0;
        this->re_suffix_len = 0;
        this->simple_re = 0;
        this->re_bol = 0;
        this->re_eol = 0;
        this->re_tok_len = 0;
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
            if (!this->fold) {
                bfd_regex_affixes(pat, this->re_prefix, &this->re_prefix_len,
                                  this->re_suffix, &this->re_suffix_len);
                this->simple_re = bfd_compile_simple_re(
                    pat, this->re_kind, this->re_chr, &this->re_tok_len,
                    &this->re_bol, &this->re_eol);
            }
        }
        return 0;
    }

    int matches(const char *leaf, const char *path) {
        const char *candidate = leaf;
        if (this->pattern[0] == '\0')
            return 1;
        if (this->full_path || strchr(this->pattern, '/') != (char *)0)
            candidate = path;
        if (this->has_re) {
            if (this->re_prefix_len > 0u &&
                strstr(candidate, this->re_prefix) == (char *)0)
                return 0;
            if (this->re_suffix_len > 0u) {
                size_t cl = strlen(candidate);
                if (cl < this->re_suffix_len ||
                    memcmp(candidate + cl - this->re_suffix_len,
                           this->re_suffix, this->re_suffix_len) != 0)
                    return 0;
            }
            if (this->simple_re)
                return bfd_simple_match(this->re_kind, this->re_chr,
                                        this->re_tok_len, this->re_bol,
                                        this->re_eol, candidate);
            return regexec(&this->re, candidate, 0, (regmatch_t *)0, 0) == 0;
        }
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
    int need_stat_filters;
    int type_needs_stat;
    time_t now;
    int parallel;
    int parallel_error;

    BfdFinder(void) {
        this->opts = (BfdOptions *)0;
        this->current_root = ".";
        this->found = 0;
        this->stop = 0;
        this->searched_roots = 0;
        this->anc_dev = (dev_t *)0;
        this->anc_ino = (ino_t *)0;
        this->anc_cap = 0;
        this->need_stat_filters = 0;
        this->type_needs_stat = 0;
        this->now = 0;
        this->parallel = 0;
        this->parallel_error = 0;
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
        nd = (dev_t *)cplus_alloc_array(next, sizeof(dev_t));
        ni = (ino_t *)cplus_alloc_array(next, sizeof(ino_t));
        if (nd == (dev_t *)0 || ni == (ino_t *)0) {
            if (nd != (dev_t *)0)
                cplus_release(nd);
            if (ni != (ino_t *)0)
                cplus_release(ni);
            return -1;
        }
        memset(nd, 0, next * sizeof(dev_t));
        memset(ni, 0, next * sizeof(ino_t));
        for (i = 0; i < this->anc_cap; i++) {
            nd[i] = this->anc_dev[i];
            ni[i] = this->anc_ino[i];
        }
        cplus_release(this->anc_dev);
        cplus_release(this->anc_ino);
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
            cplus_release(this->anc_dev);
        if (this->anc_ino != (ino_t *)0)
            cplus_release(this->anc_ino);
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
        this->need_stat_filters = options->size_count > 0 ||
                                  options->has_within || options->has_before;
        for (i = 0; i < (int)options->types.size(); i++) {
            const char *tn = options->types.at(i);
            if (strcmp(tn, "f") != 0 && strcmp(tn, "file") != 0 &&
                strcmp(tn, "d") != 0 && strcmp(tn, "dir") != 0 &&
                strcmp(tn, "directory") != 0 && strcmp(tn, "l") != 0 &&
                strcmp(tn, "symlink") != 0)
                this->type_needs_stat = 1;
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

    void emit_path(const char *display, int is_dir, GrowBuf *out) {
        char full[PATH_MAX];
        const char *shown = display;
        size_t n;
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
        n = strlen(shown);
        if (out != (GrowBuf *)0) {
            (void)out->append(shown, n);
            if (is_dir)
                (void)out->append_c('/');
            (void)out->append_c(this->opts->print0 ? '\0' : '\n');
            return;
        }
        if (fwrite(shown, 1, n, stdout) != n)
            return;
        if (is_dir)
            fputc('/', stdout);
        fputc(this->opts->print0 ? '\0' : '\n', stdout);
    }

    int consider(const char *name, const char *rel, int depth,
                 const struct stat *st, const struct stat *lst, int is_dir,
                 GrowBuf *out) {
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
        if (!this->time_matches(st, this->now))
            return 0;
        if (!this->matcher.matches(name, display))
            return 0;
        if (this->opts->quiet) {
            this->found++;
            this->stop = 1;
            return 1;
        }
        this->emit_path(display, is_dir, out);
        if (!this->parallel) {
            this->found++;
            if (this->opts->first_only ||
                (this->opts->max_results > 0u &&
                 this->found >= this->opts->max_results))
                this->stop = 1;
        }
        return this->stop;
    }

    int process_entry(const char *root, const char *rel_dir, const char *name,
                      int depth, int anc_count, GrowBuf *out,
                      int entry_type) {
        char child_rel[PATH_MAX];
        char child_path[PATH_MAX];
        struct stat lst = {0};
        struct stat st = {0};
        int is_link = 0;
        int is_dir = 0;
        int have_type = 0;
        int need_stat = 0;
        if (this->stop)
            return 0;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            return 0;
        if (!this->opts->hidden && cli_is_hidden_name(name))
            return 0;
        if (rel_dir[0] == '\0') {
            if (strlen(name) >= sizeof(child_rel))
                return 0;
            memcpy(child_rel, name, strlen(name) + 1u);
        } else if (cli_join_path(rel_dir, name, child_rel,
                                 sizeof(child_rel)) != 0) {
            return 0;
        }
        if (cli_join_path(root, child_rel, child_path,
                          sizeof(child_path)) != 0)
            return 0;
        if (entry_type == 1) {
            have_type = 1;
            is_dir = 1;
        } else if (entry_type == 2) {
            have_type = 1;
        } else if (entry_type == 3) {
            have_type = 1;
            is_link = 1;
        }
        need_stat = !have_type || this->need_stat_filters ||
                    this->type_needs_stat ||
                    (this->opts->follow && (is_link || is_dir));
        if (need_stat) {
            if (lstat(child_path, &lst) != 0) {
                if (this->opts->show_errors)
                    cli_perror_path("bfd", child_path);
                return 0;
            }
            is_link = S_ISLNK(lst.st_mode) ? 1 : 0;
            if (this->opts->follow && is_link) {
                if (stat(child_path, &st) != 0) {
                    if (this->opts->show_errors)
                        cli_perror_path("bfd", child_path);
                    return 0;
                }
            } else {
                st = lst;
            }
            is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
        } else {
            st.st_mode = is_dir ? (mode_t)S_IFDIR
                                : (is_link ? (mode_t)S_IFLNK
                                           : (mode_t)S_IFREG);
            lst = st;
        }
        if (this->consider(name, child_rel, depth, &st, &lst, is_dir, out))
            return 1;
        if (is_dir && !this->stop) {
            int blocked = 0;
            int j;
            if (!this->opts->follow && is_link)
                return 0;
            if (this->opts->max_depth_set &&
                (unsigned long)depth >= this->opts->max_depth)
                return 0;
            if (this->opts->follow) {
                for (j = 0; j < anc_count; j++) {
                    if (this->anc_dev[j] == st.st_dev &&
                        this->anc_ino[j] == st.st_ino) {
                        blocked = 1;
                        break;
                    }
                }
                if (blocked ||
                    this->anc_reserve((size_t)anc_count + 1u) != 0)
                    return 0;
                this->anc_dev[anc_count] = st.st_dev;
                this->anc_ino[anc_count] = st.st_ino;
            }
            (void)this->walk_dir(root, child_rel, depth + 1,
                                 this->opts->follow ? anc_count + 1
                                                    : anc_count,
                                 out);
            return 0;
        }
        return 0;
    }

    int walk_dir(const char *root, const char *rel, int depth, int anc_count,
                 GrowBuf *out) {
        char dirpath[PATH_MAX];
        DIR *d;
        struct dirent *ent;
        int rc = 0;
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
            int et = 0;
#if defined(DT_DIR) && defined(DT_REG) && defined(DT_LNK)
            if (ent->d_type == DT_DIR)
                et = 1;
            else if (ent->d_type == DT_REG)
                et = 2;
            else if (ent->d_type == DT_LNK)
                et = 3;
#endif
            {
                int pr = this->process_entry(root, rel, ent->d_name, depth,
                                             anc_count, out, et);
                if (pr < 0) {
                    rc = -1;
                    break;
                }
                if (pr > 0)
                    break;
            }
        }
        closedir(d);
        return rc;
    }

    int parallel_ok(void) {
        if (this->opts->quiet || this->opts->first_only)
            return 0;
        if (this->opts->max_results > 0u)
            return 0;
        if (this->opts->follow)
            return 0;
        return 1;
    }

    int walk_root_parallel(const char *root) {
        DIR *d;
        if (this->opts->max_depth_set && 1ul > this->opts->max_depth)
            return 0;
        d = opendir(root);
        struct dirent *ent;
        char **names;
        GrowBuf *bufs;
        size_t count = 0;
        size_t cap = 32;
        size_t i;
        size_t threads;
        size_t t;
        long ncpu;
        if (d == (DIR *)0) {
            if (this->opts->show_errors)
                cli_perror_path("bfd", root);
            return -1;
        }
        names = (char **)cplus_alloc_array(cap, sizeof(char *));
        if (names == (char **)0) {
            closedir(d);
            return this->walk_dir(root, "", 1, 1, (GrowBuf *)0);
        }
        while ((ent = readdir(d)) != (struct dirent *)0) {
            const char *nm = ent->d_name;
            size_t nl;
            if (strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0)
                continue;
            if (!this->opts->hidden && cli_is_hidden_name(nm))
                continue;
            if (count == cap) {
                size_t ncap = cap * 2u;
                char **grown =
                    (char **)cplus_realloc(names, ncap * sizeof(char *));
                if (grown == (char **)0)
                    break;
                names = grown;
                cap = ncap;
            }
            nl = strlen(nm);
            names[count] = (char *)cplus_alloc(nl + 1u);
            if (names[count] == (char *)0)
                break;
            memcpy(names[count], nm, nl + 1u);
            count++;
        }
        closedir(d);
        if (count < 8u) {
            this->parallel = 1;
            for (i = 0; i < count; i++)
                (void)this->process_entry(root, "", names[i], 1, 1,
                                          (GrowBuf *)0, 0);
            this->parallel = 0;
            for (i = 0; i < count; i++)
                cplus_release(names[i]);
            cplus_release(names);
            return 0;
        }
        bufs = (GrowBuf *)cplus_alloc_array(count, sizeof(GrowBuf));
        if (bufs == (GrowBuf *)0) {
            for (i = 0; i < count; i++)
                cplus_release(names[i]);
            cplus_release(names);
            return this->walk_dir(root, "", 1, 1, (GrowBuf *)0);
        }
        for (i = 0; i < count; i++) {
            GrowBuf empty = GrowBuf();
            bufs[i] = empty;
        }
        ncpu = sysconf(_SC_NPROCESSORS_ONLN);
        threads = ncpu >= 2 ? (size_t)ncpu : 1u;
        if (threads > 8u)
            threads = 8u;
        if (threads > count)
            threads = count;
        this->parallel = 1;
        this->parallel_error = 0;
        {
            pthread_t tids[8];
            ParArg args[8];
            size_t next = 0;
            for (t = 0; t < threads; t++) {
                args[t].finder = this;
                args[t].root = root;
                args[t].names = names;
                args[t].bufs = bufs;
                args[t].count = count;
                args[t].next = &next;
            }
            for (t = 0; t + 1u < threads; t++)
                (void)pthread_create(&tids[t], (pthread_attr_t *)0,
                                     bfd_par_proc, &args[t]);
            bfd_par_proc(&args[threads - 1u]);
            for (t = 0; t + 1u < threads; t++)
                (void)pthread_join(tids[t], (void **)0);
        }
        this->parallel = 0;
        for (i = 0; i < count; i++) {
            if (bufs[i].size() > 0u)
                (void)fwrite(bufs[i].data(), 1, bufs[i].size(), stdout);
            bufs[i].drop();
            cplus_release(names[i]);
        }
        cplus_release(names);
        cplus_release(bufs);
        return this->parallel_error != 0 ? -1 : 0;
    }

    int consider_root(const char *root) {
        struct stat lst = {0};
        struct stat st = {0};
        int is_link = 0;
        int is_dir = 0;
        this->current_root = root;
        this->now = time((time_t *)0);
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
            if (this->parallel_ok()) {
                if (this->walk_root_parallel(root) != 0)
                    return -1;
            } else if (this->walk_dir(root, "", 1, 1, (GrowBuf *)0) != 0) {
                return -1;
            }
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
            if (!this->time_matches(&st, this->now))
                return 0;
            if (!this->matcher.matches(base, root))
                return 0;
            if (this->opts->quiet) {
                this->found++;
                this->stop = 1;
            } else {
                this->emit_path(root, 0, (GrowBuf *)0);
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

static void *bfd_par_proc(void *p) {
    ParArg *arg = (ParArg *)p;
    BfdFinder *f = (BfdFinder *)arg->finder;
    for (;;) {
        size_t i = __atomic_fetch_add(arg->next, 1u, __ATOMIC_RELAXED);
        if (i >= arg->count)
            break;
        if (f->process_entry(arg->root, "", arg->names[i], 1, 1,
                             &arg->bufs[i], 0) != 0)
            __atomic_fetch_add(&f->parallel_error, 1, __ATOMIC_RELAXED);
    }
    return p;
}

int main(int argc, char **argv) {
    BfdOptions opts = BfdOptions();
    BfdFinder finder = BfdFinder();
    static char outbuf[65536];
    int rc;
    int status = 0;
    size_t r;
    setvbuf(stdout, outbuf, _IOFBF, sizeof(outbuf));
    rc = bfd_parse_args(&opts, argc, argv);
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
