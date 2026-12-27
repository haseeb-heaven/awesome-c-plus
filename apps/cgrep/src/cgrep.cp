/* bgrep — a grep/ripgrep-compatible line search tool written in C+.
 *
 * Implements the core of Blood's bgrep (0.1.9): literal fast path via
 * memmem/strstr, POSIX ERE regex fallback, recursive walking with ignore and
 * glob filters, context, counts, and vimgrep output.  Unsupported flags fail
 * with exit 2 instead of being ignored.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "cli_common.hp"

#define BGREP_VERSION "0.1.9"
#define BGREP_MAX_PATTERNS 64
#define BGREP_MAX_TYPE_NAME 32

typedef struct bgrep_type {
    const char *name;
    const char *exts;
} bgrep_type;

static const bgrep_type bgrep_types[] = {
    {"c", "c h"},
    {"cpp", "cpp cc cxx hpp hh hxx inl"},
    {"cs", "cs"},
    {"css", "css"},
    {"go", "go"},
    {"html", "html htm"},
    {"java", "java"},
    {"js", "js jsx mjs cjs"},
    {"json", "json"},
    {"log", "log"},
    {"lua", "lua"},
    {"md", "md markdown mdx"},
    {"make", "mk mak makefile"},
    {"py", "py pyi"},
    {"rb", "rb"},
    {"rs", "rs"},
    {"sh", "sh bash zsh"},
    {"toml", "toml"},
    {"ts", "ts tsx mts cts"},
    {"txt", "txt"},
    {"xml", "xml"},
    {"yaml", "yaml yml"},
    {"blood", "blood"},
    {NULL, NULL}};

static void bgrep_type_list(FILE *out) {
    int i;
    for (i = 0; bgrep_types[i].name != NULL; i++) {
        const char *exts = bgrep_types[i].exts;
        const char *p = exts;
        int first = 1;
        fprintf(out, "%s: ", bgrep_types[i].name);
        while (*p != '\0') {
            const char *start = p;
            size_t n;
            while (*p != '\0' && *p != ' ')
                p++;
            n = (size_t)(p - start);
            if (!first)
                fprintf(out, ", ");
            fprintf(out, "*.%.*s", (int)n, start);
            first = 0;
            while (*p == ' ')
                p++;
        }
        fprintf(out, "\n");
    }
}

static int bgrep_type_known(const char *name) {
    int i;
    for (i = 0; bgrep_types[i].name != NULL; i++) {
        if (strcmp(bgrep_types[i].name, name) == 0)
            return 1;
    }
    return 0;
}

static int bgrep_type_matches(const char *name, const char *filename) {
    int i;
    const char *dot = strrchr(filename, '.');
    if (dot == (const char *)0)
        return 0;
    for (i = 0; bgrep_types[i].name != NULL; i++) {
        const char *exts;
        const char *p;
        if (strcmp(bgrep_types[i].name, name) != 0)
            continue;
        exts = bgrep_types[i].exts;
        p = exts;
        while (*p != '\0') {
            const char *start = p;
            size_t n;
            while (*p != '\0' && *p != ' ')
                p++;
            n = (size_t)(p - start);
            if (strlen(dot + 1) == n && strncmp(dot + 1, start, n) == 0)
                return 1;
            while (*p == ' ')
                p++;
        }
        return 0;
    }
    return 0;
}

static void bgrep_usage(FILE *out) {
    fprintf(out,
            "bgrep %s (C+ port) - search files for a pattern\n\n"
            "usage: bgrep [OPTIONS] PATTERN [PATH...]\n"
            "       bgrep [OPTIONS] -e PATTERN... [PATH...]\n"
            "       bgrep [OPTIONS] --files [PATH...]\n\n"
            "  -e, --regexp PATTERN     pattern (repeatable)\n"
            "  -f, --file FILE          read patterns one per line from FILE\n"
            "  -F, --fixed-strings      literal patterns (memmem/strstr path)\n"
            "  -i, --ignore-case        fold ASCII case\n"
            "  -S, --smart-case         ignore case unless a pattern has uppercase\n"
            "  -s, --case-sensitive     never fold case\n"
            "  -w, --word-regexp        match whole words only\n"
            "  -x, --line-regexp        match whole lines only\n"
            "  -v, --invert-match       select non-matching lines\n"
            "  -n, --line-number        show line numbers\n"
            "  -N, --no-line-number     suppress line numbers\n"
            "  -H, --with-filename      show file names\n"
            "  -I, --no-filename        suppress file names\n"
            "  -c, --count              count matching lines per file\n"
            "  -l, --files-with-matches print names of files with matches\n"
            "      --files-without-match  print names of files without matches\n"
            "  -o, --only-matching      print only matched text\n"
            "      --column             show 1-based column of the first match\n"
            "      --vimgrep            path:line:column:text per match\n"
            "  -A, --after-context N    print N lines after each match\n"
            "  -B, --before-context N   print N lines before each match\n"
            "  -C, --context N          print N lines before and after\n"
            "  -m, --max-count N        stop after N matching lines per file\n"
            "  -q, --quiet              no output; exit 0 on the first match\n"
            "  -a, --text               search binary files as text\n"
            "      --files              list files that would be searched\n"
            "  -t, --type TYPE          only files of TYPE (repeatable)\n"
            "  -T, --type-not TYPE      exclude files of TYPE\n"
            "  -g, --glob GLOB          include/exclude files by glob\n"
            "      --hidden             include hidden files and directories\n"
            "  -u, --unrestricted       skip ignore rules and include hidden files\n"
            "      --no-ignore          do not read ignore files\n"
            "      --no-heading         accepted (this port always uses flat output)\n"
            "      --type-list          list built-in file types\n"
            "  -h, --help               this text\n"
            "  -V, --version            print version\n\n"
            "Not supported (exit 2): --json, -r/--replace, -z/--search-zip, -U,\n"
            "-P/--pcre2, --heading, --color, --pre, --pre-glob, --cache, --sort.\n",
            BGREP_VERSION);
}

class GrepSlot {
    regex_t re;
    int is_regex;
    int compiled;
    void init(void) {
        this->is_regex = 0;
        this->compiled = 0;
    }
    int is_re(void) { return this->is_regex; }
    int compile(const char *pat, int fold) {
        int flags = REG_EXTENDED | (fold ? REG_ICASE : 0);
        if (regcomp(&this->re, pat, flags) != 0)
            return -1;
        this->is_regex = 1;
        this->compiled = 1;
        return 0;
    }
    int find(const char *text, size_t from, size_t *start, size_t *end) {
        regmatch_t m = {0};
        int flags = from > 0 ? REG_NOTBOL : 0;
        if (regexec(&this->re, text + from, 1, &m, flags) != 0)
            return 0;
        *start = from + (size_t)m.rm_so;
        *end = from + (size_t)m.rm_eo;
        return 1;
    }
    void drop(void) {
        if (this->compiled)
            regfree(&this->re);
        this->compiled = 0;
        this->is_regex = 0;
    }
};

static int bgrep_has_upper(const char *text) {
    const char *p;
    for (p = text; *p != '\0'; p++) {
        if (*p >= 'A' && *p <= 'Z')
            return 1;
    }
    return 0;
}

static int bgrep_is_word_byte(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static int bgrep_word_bounds(const char *line, size_t len, size_t start,
                             size_t end) {
    char before = 0;
    char after = 0;
    if (start > 0u) {
        __builtin_memcpy(&before, line + start - 1u, 1);
        if (bgrep_is_word_byte(before))
            return 0;
    }
    if (end < len) {
        __builtin_memcpy(&after, line + end, 1);
        if (bgrep_is_word_byte(after))
            return 0;
    }
    return 1;
}

/* Relative frequency of bytes in ordinary source/JSON/TSV text; a higher
 * rank means memchr will hit it more often.  The scanner anchors on the
 * rarest byte of the pattern so memchr skips nearly the whole buffer per
 * candidate instead of stopping at every common letter. */
static unsigned char bgrep_byte_rank(unsigned char c) {
    if (c < 0x30u)
        return 2u;
    if (c <= 0x39u)
        return 4u;
    if (c < 0x41u)
        return 2u;
    if (c <= 0x5au)
        return 5u;
    if (c < 0x61u)
        return 3u;
    if (c <= 0x7au) {
        switch (c) {
        case 'e': case 't': case 'a': case 'o': case 'i':
        case 'n': case 's': case 'h': case 'r':
            return 10u;
        case 'd': case 'l': case 'u': case 'c': case 'm':
        case 'f': case 'p': case 'g': case 'w': case 'y':
        case 'b':
            return 8u;
        default:
            return 6u;
        }
    }
    if (c == 0x7fu)
        return 2u;
    return 6u;
}

static size_t bgrep_anchor_index(const char *pat, size_t plen) {
    size_t best = 0u;
    size_t best_rank = 255u;
    size_t i;
    for (i = 0u; i < plen; i++) {
        unsigned char c = 0;
        unsigned char r;
        __builtin_memcpy(&c, pat + i, 1);
        r = bgrep_byte_rank(c);
        if (r < best_rank) {
            best_rank = r;
            best = i;
            if (r <= 2u)
                break;
        }
    }
    return best;
}

/* Literal search over an arbitrary buffer, anchored on the rarest pattern
 * byte and confirmed with memcmp.  The anchor offset and key byte are
 * precomputed once per pattern by the caller. */
static const char * CPLUS_NULLABLE bgrep_buf_find_at(const char *hay, size_t hlen,
                                                     const char *pat, size_t plen,
                                                     size_t anchor, char key) {
    const char *p = hay;
    const char *limit;
    if (plen == 0u || plen > hlen)
        return (const char *)0;
    limit = hay + hlen - plen;
    while (p <= limit) {
        const char *hit = (const char *)memchr(
            p + anchor, (int)(unsigned char)key,
            (size_t)((limit - p) + 1u));
        if (hit == (const char *)0)
            return (const char *)0;
        if (memcmp(hit - anchor, pat, plen) == 0)
            return hit - anchor;
        p = hit - anchor + 1u;
    }
    return (const char *)0;
}

static const char * CPLUS_NULLABLE bgrep_buf_find(const char *hay, size_t hlen,
                                                   const char *pat, size_t plen) {
    char key = 0;
    size_t anchor;
    if (plen == 0u || plen > hlen)
        return (const char *)0;
    anchor = bgrep_anchor_index(pat, plen);
    __builtin_memcpy(&key, pat + anchor, 1);
    return bgrep_buf_find_at(hay, hlen, pat, plen, anchor, key);
}

typedef struct grep_scan_cfg {
    int count_mode;
    int list_files_with;
    int list_files_without;
    int quiet;
    int show_filename;
    int show_line;
    int show_column;
    int text_mode;
    unsigned long max_count;
    int max_count_set;
    const char *pat;
    size_t plen;
    size_t anchor;
    char key;
} grep_scan_cfg;

typedef struct grep_file_entry {
    size_t path_off;
    long long size;
} grep_file_entry;

typedef struct grep_result {
    size_t out_off;
    size_t len;
    int matched;
    int error;
    int errnum;
    int worker;
} grep_result;

typedef struct grep_scan_buf {
    char *bytes;
    size_t cap;
} grep_scan_buf;

/* Worker-local byte buffer using plain malloc so scan workers never touch
 * the shared checked-heap metadata table. */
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
        free(this->bytes);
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
            grown = (char *)malloc(next);
            if (grown == (char *)0)
                return -1;
            if (this->bytes != (char *)0) {
                memcpy(grown, this->bytes, this->len);
                free(this->bytes);
            }
            this->bytes = grown;
            this->cap = next;
        }
        memcpy(this->bytes + this->len, src, n);
        this->len += n;
        return 0;
    }

    char *take(size_t *out_len) {
        char *p = this->bytes;
        *out_len = this->len;
        this->bytes = (char *)0;
        this->len = 0;
        this->cap = 0;
        return p;
    }
};

static size_t bgrep_fmt_ulong(char *out, unsigned long v) {
    char tmp[24];
    size_t n = 0;
    size_t i;
    if (v == 0ul) {
        out[0] = '0';
        return 1u;
    }
    while (v > 0ul) {
        unsigned long d = v % 10ul;
        tmp[n] = "0123456789"[d];
        n++;
        v /= 10ul;
    }
    for (i = 0; i < n; i++)
        out[i] = tmp[n - 1u - i];
    return n;
}

static void grep_buf_line_prefix(GrowBuf *b, const grep_scan_cfg *cfg,
                                 const char *filename, size_t lineno,
                                 size_t col) {
    char tmp[32];
    size_t n;
    if (cfg->show_filename) {
        (void)b->append(filename, strlen(filename));
        (void)b->append(":", 1);
    }
    if (cfg->show_line) {
        n = bgrep_fmt_ulong(tmp, (unsigned long)lineno);
        (void)b->append(tmp, n);
        (void)b->append(":", 1);
    }
    if (cfg->show_column) {
        n = bgrep_fmt_ulong(tmp, (unsigned long)col);
        tmp[n] = ':';
        (void)b->append(tmp, n + 1u);
    }
}

/* Count newlines in [p, p + n) eight bytes at a time. */
static size_t bgrep_count_nl(const char *p, size_t n) {
    size_t cnt = 0;
    size_t i = 0;
    while (i + 8u <= n) {
        unsigned long long w = 0;
        __builtin_memcpy(&w, p + i, 8u);
        unsigned long long x = w ^ 0x0a0a0a0a0a0a0a0aULL;
        unsigned long long m = (x - 0x0101010101010101ULL) &
                               ~x & 0x8080808080808080ULL;
        cnt += (size_t)__builtin_popcountll(m);
        i += 8u;
    }
    while (i < n) {
        if (p[i] == '\n')
            cnt++;
        i++;
    }
    return cnt;
}

/* Scan one whole buffer for a literal and append this file's output to outb.
 * Returns 1 when at least one line matched. */
static int grep_scan_literal(const grep_scan_cfg *cfg, const char *data, size_t n,
                             const char *filename, GrowBuf *outb) {
    const char *end = data + n;
    const char *cur = data;
    size_t newline_scan = 0;
    size_t line_no = 0;
    unsigned long count = 0;
    size_t scan = n < 65536u ? n : 65536u;
    int zero_limit = cfg->max_count_set && cfg->max_count == 0u;
    if (!cfg->text_mode && memchr(data, '\0', scan) != (const char *)0)
        return 0;
    while (cur < end && !zero_limit) {
        const char *hit = bgrep_buf_find_at(cur, (size_t)(end - cur), cfg->pat,
                                            cfg->plen, cfg->anchor, cfg->key);
        const char *ls;
        const char *le;
        size_t len;
        size_t lineno;
        if (hit == (const char *)0)
            break;
        ls = hit;
        le = hit;
        while (ls > data && ls[-1] != '\n')
            ls--;
        while (le < end && *le != '\n')
            le++;
        len = (size_t)(le - ls);
        if (len > 0u && ls[len - 1u] == '\r')
            len--;
        {
            size_t at = newline_scan;
            size_t upto = (size_t)(ls - data);
            if (upto > at) {
                line_no += bgrep_count_nl(data + at, upto - at);
                newline_scan = upto;
            }
        }
        lineno = line_no + 1u;
        count++;
        if (cfg->quiet)
            break;
        if (cfg->list_files_with || cfg->list_files_without)
            break;
        if (!cfg->count_mode) {
            grep_buf_line_prefix(outb, cfg, filename, lineno,
                                 (size_t)(hit - ls) + 1u);
            (void)outb->append(ls, len);
            (void)outb->append("\n", 1);
        }
        if (cfg->max_count_set && count >= cfg->max_count)
            break;
        cur = le > hit ? le : hit + 1;
    }
    if (cfg->list_files_with) {
        if (count > 0u) {
            (void)outb->append(filename, strlen(filename));
            (void)outb->append("\n", 1);
            return 1;
        }
        return 0;
    }
    if (cfg->list_files_without) {
        if (count == 0u) {
            (void)outb->append(filename, strlen(filename));
            (void)outb->append("\n", 1);
            return 1;
        }
        return 0;
    }
    if (cfg->count_mode) {
        if (count > 0u) {
            char tmp[64];
            int w;
            if (cfg->show_filename)
                w = snprintf(tmp, sizeof(tmp), "%s:%lu\n", filename, count);
            else
                w = snprintf(tmp, sizeof(tmp), "%lu\n", count);
            if (w > 0)
                (void)outb->append(tmp, (size_t)w);
            return 1;
        }
        return 0;
    }
    return count > 0u ? 1 : 0;
}

typedef struct grep_worker_arg {
    const grep_scan_cfg *cfg;
    grep_file_entry *files;
    grep_result *results;
    size_t *next;
    size_t total;
    int index;
    grep_scan_buf buf;
    char *outbuf;
    size_t outbuf_len;
    const char *paths;
} grep_worker_arg;

static int grep_buf_ensure(grep_scan_buf *b, size_t need) {
    if (need <= b->cap)
        return 0;
    size_t ncap = b->cap == 0u ? (size_t)65536 : b->cap;
    while (ncap < need)
        ncap *= 2u;
    char *next = (char *)malloc(ncap);
    if (next == (char *)0)
        return -1;
    free(b->bytes);
    b->bytes = next;
    b->cap = ncap;
    return 0;
}

static int grep_scan_fd(const grep_scan_cfg *cfg, int mfd, const char *path,
                        long long known_size, grep_result *res,
                        grep_scan_buf *buf, GrowBuf *outb) {
    size_t len = 0;
    size_t out_off = outb->size();
    int matched;
    res->error = 0;
    res->errnum = 0;
    res->out_off = 0u;
    res->len = 0u;
    if (known_size >= 0) {
        size_t want = (size_t)known_size;
        if (want > 0u && grep_buf_ensure(buf, want + 1u) != 0) {
            res->error = 1;
            res->errnum = ENOMEM;
            return -1;
        }
        while (len < want) {
            size_t ask = want - len;
            if (ask > buf->cap - len)
                ask = buf->cap - len;
            ssize_t got = read(mfd, buf->bytes + len, ask);
            if (got < 0) {
                if (errno == EINTR)
                    continue;
                res->error = 1;
                res->errnum = errno;
                return -1;
            }
            if (got == 0)
                break;
            len += (size_t)got;
        }
    } else {
        if (grep_buf_ensure(buf, (size_t)65536) != 0) {
            res->error = 1;
            res->errnum = ENOMEM;
            return -1;
        }
        for (;;) {
            ssize_t got;
            size_t ask;
            if (len == buf->cap && grep_buf_ensure(buf, buf->cap * 2u) != 0) {
                res->error = 1;
                res->errnum = ENOMEM;
                return -1;
            }
            ask = buf->cap - len;
            got = read(mfd, buf->bytes + len, ask);
            if (got < 0) {
                if (errno == EINTR)
                    continue;
                res->error = 1;
                res->errnum = errno;
                return -1;
            }
            if (got == 0)
                break;
            len += (size_t)got;
            if ((size_t)got < ask)
                break;
        }
    }
    matched = grep_scan_literal(cfg, buf->bytes != (char *)0 ? buf->bytes : "",
                                len, path, outb);
    res->out_off = out_off;
    res->len = outb->size() - out_off;
    res->matched = matched;
    return 0;
}

static int grep_scan_file(const grep_scan_cfg *cfg, const char *path,
                          long long known_size, grep_result *res,
                          grep_scan_buf *buf, GrowBuf *outb) {
    int mfd = open(path, O_RDONLY);
    if (mfd < 0) {
        res->error = 1;
        res->errnum = errno;
        res->out_off = 0u;
        res->len = 0u;
        return -1;
    }
    (void)grep_scan_fd(cfg, mfd, path, known_size, res, buf, outb);
    close(mfd);
    return 0;
}

static void *grep_worker_proc(void *p) {
    grep_worker_arg *arg = (grep_worker_arg *)p;
    GrowBuf outb = GrowBuf();
    arg->buf.bytes = (char *)0;
    arg->buf.cap = 0u;
    arg->outbuf = (char *)0;
    arg->outbuf_len = 0u;
    for (;;) {
        size_t i = __atomic_fetch_add(arg->next, 1u, __ATOMIC_RELAXED);
        const char *path;
        int mfd;
        if (i >= arg->total)
            break;
        path = arg->paths + arg->files[i].path_off;
        arg->results[i].worker = arg->index;
        mfd = open(path, O_RDONLY);
        if (mfd < 0) {
            arg->results[i].error = 1;
            arg->results[i].errnum = errno;
            arg->results[i].out_off = 0u;
            arg->results[i].len = 0u;
            continue;
        }
        (void)grep_scan_fd(arg->cfg, mfd, path, arg->files[i].size,
                           &arg->results[i], &arg->buf, &outb);
        close(mfd);
    }
    arg->outbuf = outb.take(&arg->outbuf_len);
    free(arg->buf.bytes);
    arg->buf.bytes = (char *)0;
    arg->buf.cap = 0u;
    return p;
}

static int bgrep_literal_find(const char *line, size_t len, const char *pat,
                              size_t plen, int fold, size_t from,
                              size_t *start, size_t *end) {
    size_t pos;
    if (plen == 0u) {
        *start = from <= len ? from : len;
        *end = *start;
        return 1;
    }
    if (from > len || plen > len)
        return 0;
    if (!fold) {
        size_t last = len - plen;
        char first = 0;
        __builtin_memcpy(&first, pat, 1);
        pos = from;
        while (pos <= last) {
            const char *hit = (const char *)memchr(
                line + pos, (int)(unsigned char)first, last - pos + 1u);
            if (hit == (const char *)0)
                return 0;
            pos = (size_t)(hit - line);
            if (memcmp(line + pos, pat, plen) == 0) {
                *start = pos;
                *end = pos + plen;
                return 1;
            }
            pos++;
        }
        return 0;
    }
    for (pos = from; pos + plen <= len; pos++) {
        size_t j;
        int ok = 1;
        for (j = 0; j < plen; j++) {
            char a = 0;
            char b = 0;
            __builtin_memcpy(&a, line + pos + j, 1);
            __builtin_memcpy(&b, pat + j, 1);
            if (tolower((unsigned char)a) != tolower((unsigned char)b)) {
                ok = 0;
                break;
            }
        }
        if (ok) {
            *start = pos;
            *end = pos + plen;
            return 1;
        }
    }
    return 0;
}

class GrepMatcher {
    StrVec raw;
    GrepSlot slots[BGREP_MAX_PATTERNS];
    int slot_count;
    int fixed;
    int fold;
    int word;
    int line_regexp;

    void reset(void) {
        int i;
        this->slot_count = 0;
        this->fixed = 0;
        this->fold = 0;
        this->word = 0;
        this->line_regexp = 0;
        this->raw.init();
        for (i = 0; i < BGREP_MAX_PATTERNS; i++)
            this->slots[i].init();
    }

    int add_pattern(const char *pat) {
        if (this->slot_count >= BGREP_MAX_PATTERNS)
            return -1;
        if (this->raw.push(pat) != 0)
            return -1;
        this->slot_count++;
        return 0;
    }

    int pattern_count(void) { return this->slot_count; }
    const char *pattern_at(int index) {
        return this->raw.at((size_t)index);
    }
    int folds(void) { return this->fold; }

    int setup(int is_fixed, int case_mode, int word_re, int line_re) {
        int i;
        this->fixed = is_fixed;
        this->word = word_re;
        this->line_regexp = line_re;
        if (case_mode == 1) {
            this->fold = 1;
        } else if (case_mode == 3) {
            this->fold = 0;
            for (i = 0; i < (int)this->raw.size(); i++) {
                if (bgrep_has_upper(this->raw.at(i))) {
                    this->fold = 0;
                    break;
                }
                this->fold = 1;
            }
        } else {
            this->fold = 0;
        }
        for (i = 0; i < (int)this->raw.size(); i++) {
            const char *pat = this->raw.at(i);
            if (!is_fixed && cli_has_regex_meta(pat)) {
                if (this->slots[i].compile(pat, this->fold) != 0)
                    return -1;
            }
        }
        return 0;
    }

    int find_next(const char *line, size_t len, size_t from, size_t *start,
                  size_t *end) {
        int i;
        int found = 0;
        size_t best_start = len + 1u;
        size_t best_end = len + 1u;
        if (from > len)
            return 0;
        for (i = 0; i < this->slot_count; i++) {
            const char *pat = this->raw.at(i);
            size_t plen = strlen(pat);
            if (this->line_regexp) {
                size_t s = 0;
                size_t e = 0;
                if (from > 0u)
                    continue;
                if (this->slots[i].is_re()) {
                    if (!this->slots[i].find(line, 0, &s, &e))
                        continue;
                    if (s != 0u || e != len)
                        continue;
                } else {
                    if (plen != len)
                        continue;
                    if (!bgrep_literal_find(line, len, pat, plen, this->fold, 0, &s,
                                      &e))
                        continue;
                    if (e != len)
                        continue;
                }
                if (s < best_start) {
                    best_start = s;
                    best_end = e;
                    found = 1;
                }
            } else if (this->slots[i].is_re()) {
                size_t f = from;
                size_t s = 0;
                size_t e = 0;
                while (this->slots[i].find(line, f, &s, &e)) {
                    if (!this->word ||
                        bgrep_word_bounds(line, len, s, e)) {
                        if (s < best_start) {
                            best_start = s;
                            best_end = e;
                            found = 1;
                        }
                        break;
                    }
                    if (e > s)
                        f = e;
                    else
                        f = s + 1u;
                    if (f > len)
                        break;
                }
            } else {
                size_t f = from;
                size_t s = 0;
                size_t e = 0;
                while (bgrep_literal_find(line, len, pat, plen, this->fold, f, &s,
                                    &e)) {
                    if (!this->word || bgrep_word_bounds(line, len, s, e)) {
                        if (s < best_start) {
                            best_start = s;
                            best_end = e;
                            found = 1;
                        }
                        break;
                    }
                    if (e > s)
                        f = e;
                    else
                        f = s + 1u;
                    if (f > len)
                        break;
                }
            }
        }
        if (found) {
            *start = best_start;
            *end = best_end;
        }
        return found;
    }

    void drop(void) {
        int i;
        for (i = 0; i < BGREP_MAX_PATTERNS; i++)
            this->slots[i].drop();
        this->raw.drop();
    }
};

typedef struct bgrep_span {
    size_t start;
    size_t len;
} bgrep_span;

class FileData {
    ByteBuf buf;
    bgrep_span *spans;
    size_t count;
    size_t cap;
    int binary;

    FileData(void) {
        this->spans = (bgrep_span *)0;
        this->count = 0;
        this->cap = 0;
        this->binary = 0;
        this->buf.init();
    }

    int add_span(size_t start, size_t len) {
        bgrep_span *grown;
        size_t next;
        if (this->count >= this->cap) {
            next = this->cap == 0 ? (size_t)32 : this->cap * 2u;
            grown = (bgrep_span *)stdlib_realloc(this->spans,
                                                 next * sizeof(bgrep_span));
            if (grown == (bgrep_span *)0)
                return -1;
            this->spans = grown;
            this->cap = next;
        }
        this->spans[this->count].start = start;
        this->spans[this->count].len = len;
        this->count++;
        return 0;
    }

    size_t line_count(void) { return this->count; }
    int is_binary(void) { return this->binary; }
    const char *line(size_t index) {
        return this->buf.mutable_data() + this->spans[index].start;
    }
    size_t line_len(size_t index) { return this->spans[index].len; }

    int split(int text_mode) {
        char *lines = this->buf.mutable_data();
        size_t n = this->buf.size();
        size_t i;
        size_t start = 0;
        size_t scan = n < 65536u ? n : 65536u;
        char ch = 0;
        for (i = 0; i < scan; i++) {
            __builtin_memcpy(&ch, lines + i, 1);
            if (ch == '\0') {
                this->binary = 1;
                break;
            }
        }
        if (this->binary && !text_mode)
            return 1;
        for (i = 0; i < n; i++) {
            __builtin_memcpy(&ch, lines + i, 1);
            if (ch == '\n') {
                size_t len = i - start;
                char prev = 0;
                char nul = '\0';
                if (len > 0u) {
                    __builtin_memcpy(&prev, lines + i - 1u, 1);
                    if (prev == '\r') {
                        len--;
                        __builtin_memcpy(lines + i - 1u, &nul, 1);
                    }
                }
                __builtin_memcpy(lines + i, &nul, 1);
                if (this->add_span(start, len) != 0)
                    return -1;
                start = i + 1u;
            }
        }
        if (start < n) {
            size_t len = n - start;
            char last = 0;
            char nul = '\0';
            __builtin_memcpy(&last, lines + n - 1u, 1);
            if (last == '\r') {
                len--;
                __builtin_memcpy(lines + n - 1u, &nul, 1);
            }
            if (this->add_span(start, len) != 0)
                return -1;
        }
        return 0;
    }

    int load_file(const char *path) {
        if (this->buf.read_file(path) != 0)
            return -1;
        return 0;
    }

    int load_stream(FILE *fp) { return this->buf.read_stream(fp); }

    void drop(void) {
        this->buf.drop();
        if (this->spans != (bgrep_span *)0)
            stdlib_release(this->spans);
        this->spans = (bgrep_span *)0;
        this->count = 0;
        this->cap = 0;
    }
};

class GrepOptions {
    int fixed;
    int case_mode;
    int word;
    int line_regexp;
    int invert;
    int line_number;
    int no_line_number;
    int with_filename;
    int no_filename;
    int count_mode;
    int list_files_with;
    int list_files_without;
    int only_matching;
    int column;
    int vimgrep;
    int text_mode;
    int quiet;
    int hidden;
    int no_ignore;
    int files_mode;
    int type_list_mode;
    int read_stdin;
    unsigned long max_count;
    int max_count_set;
    unsigned long before;
    unsigned long after;
    StrVec paths;
    StrVec patterns;
    StrVec types;
    StrVec types_not;
    StrVec includes;
    StrVec excludes;

    GrepOptions(void) {
        this->fixed = 0;
        this->case_mode = 0;
        this->word = 0;
        this->line_regexp = 0;
        this->invert = 0;
        this->line_number = 0;
        this->no_line_number = 0;
        this->with_filename = 0;
        this->no_filename = 0;
        this->count_mode = 0;
        this->list_files_with = 0;
        this->list_files_without = 0;
        this->only_matching = 0;
        this->column = 0;
        this->vimgrep = 0;
        this->text_mode = 0;
        this->quiet = 0;
        this->hidden = 0;
        this->no_ignore = 0;
        this->files_mode = 0;
        this->type_list_mode = 0;
        this->read_stdin = 0;
        this->max_count = 0;
        this->max_count_set = 0;
        this->before = 0;
        this->after = 0;
        this->paths.init();
        this->patterns.init();
        this->types.init();
        this->types_not.init();
        this->includes.init();
        this->excludes.init();
    }

    int add_pattern_file(const char *path) {
        FILE *fp = fopen(path, "r");
        char pat_line[4096];
        if (fp == (FILE *)0)
            return -1;
        while (fgets(pat_line, (int)sizeof(pat_line), fp) != (char *)0) {
            size_t n = strlen(pat_line);
            while (n > 0u && (pat_line[n - 1u] == '\n' || pat_line[n - 1u] == '\r'))
                n--;
            pat_line[n] = '\0';
            if (this->patterns.push_n(pat_line, n) != 0) {
                fclose(fp);
                return -1;
            }
        }
        fclose(fp);
        return 0;
    }

    void drop(void) {
        this->paths.drop();
        this->patterns.drop();
        this->types.drop();
        this->types_not.drop();
        this->includes.drop();
        this->excludes.drop();
    }
};

static int bgrep_parse_ulong_arg(const char *value, unsigned long *out) {
    unsigned long v = 0;
    if (cli_parse_ulong(value, &v) != 0)
        return -1;
    *out = v;
    return 0;
}

class GrepOutput {
    FILE *out;
    int show_filename;
    int show_line;
    int show_column;
    int context_mode;
    int any_output;
    int file_printed;
    long last_line;

    void init(void) {
        this->out = stdout;
        this->show_filename = 0;
        this->show_line = 0;
        this->show_column = 0;
        this->context_mode = 0;
        this->any_output = 0;
        this->file_printed = 0;
        this->last_line = -1;
    }

    void configure(int filename, int line, int column, int ctx) {
        this->out = stdout;
        this->show_filename = filename;
        this->show_line = line;
        this->show_column = column;
        this->context_mode = ctx;
    }

    void begin_file(void) {
        if (this->context_mode && this->any_output)
            fprintf(this->out, "--\n");
        this->file_printed = 0;
        this->last_line = -1;
    }

    void gap(long line_index) {
        if (this->context_mode && this->file_printed &&
            this->last_line >= 0 && line_index > this->last_line + 1)
            fprintf(this->out, "--\n");
    }

    void prefix(const char *filename, size_t lineno, size_t col,
                int is_context) {
        char mark = is_context ? '-' : ':';
        if (this->show_filename) {
            fprintf(this->out, "%s", filename);
            if (this->show_line || this->show_column)
                fputc(mark, this->out);
            else
                fputc(mark, this->out);
        }
        if (this->show_line) {
            if (this->show_filename)
                fprintf(this->out, "%lu", (unsigned long)lineno);
            else
                fprintf(this->out, "%lu", (unsigned long)lineno);
            if (!is_context && this->show_column)
                fputc(':', this->out);
            else
                fputc(mark, this->out);
        }
        if (this->show_column && !is_context) {
            fprintf(this->out, "%lu:", (unsigned long)col);
        }
    }

    void print_line(const char *filename, size_t lineno, size_t col,
                    const char *line, size_t len, int is_context) {
        this->prefix(filename, lineno, col, is_context);
        if (len > 0u) {
            size_t wrote = fwrite(line, 1, len, this->out);
            if (wrote != len)
                return;
        }
        fputc('\n', this->out);
        this->any_output = 1;
        this->file_printed = 1;
        this->last_line = (long)lineno;
    }

    void print_only(const char *filename, size_t lineno, size_t col,
                    const char *text, size_t len) {
        this->prefix(filename, lineno, col, 0);
        if (len > 0u) {
            size_t wrote = fwrite(text, 1, len, this->out);
            if (wrote != len)
                return;
        }
        fputc('\n', this->out);
        this->any_output = 1;
        this->file_printed = 1;
    }

    void print_named_count(const char *filename, unsigned long count) {
        if (this->show_filename)
            fprintf(this->out, "%s:%lu\n", filename, count);
        else
            fprintf(this->out, "%lu\n", count);
        this->any_output = 1;
    }

    void print_name(const char *filename) {
        fprintf(this->out, "%s\n", filename);
        this->any_output = 1;
    }

    void write_block(const char *data, size_t len) {
        if (len == 0u)
            return;
        if (fwrite(data, 1, len, this->out) == len) {
            this->any_output = 1;
            this->file_printed = 1;
        }
    }

    int shows_filename(void) { return this->show_filename; }
    int shows_line(void) { return this->show_line; }
    int shows_column(void) { return this->show_column; }
};

class GrepRunner {
    GrepOptions *opts;
    GrepMatcher matcher;
    GrepOutput out;
    IgnoreRules rules;
    int stop;
    int any_match;
    int had_error;
    int par_enabled;
    grep_file_entry *par_files;
    size_t par_count;
    size_t par_cap;
    char *par_paths;
    size_t par_paths_len;
    size_t par_paths_cap;

    GrepRunner(void) {
        this->opts = (GrepOptions *)0;
        this->stop = 0;
        this->any_match = 0;
        this->had_error = 0;
        this->par_enabled = 0;
        this->par_files = (grep_file_entry *)0;
        this->par_count = 0;
        this->par_cap = 0;
        this->par_paths = (char *)0;
        this->par_paths_len = 0;
        this->par_paths_cap = 0;
        this->matcher.reset();
        this->out.init();
        this->rules.init();
    }

    int matcher_add(const char *pattern) {
        return this->matcher.add_pattern(pattern);
    }

    const char *par_path(size_t idx) {
        return this->par_paths + this->par_files[idx].path_off;
    }

    void cleanup(void) {
        if (this->par_files != (grep_file_entry *)0)
            stdlib_release(this->par_files);
        if (this->par_paths != (char *)0)
            stdlib_release(this->par_paths);
        this->par_files = (grep_file_entry *)0;
        this->par_paths = (char *)0;
        this->par_count = 0;
        this->par_cap = 0;
        this->par_paths_len = 0;
        this->par_paths_cap = 0;
        this->matcher.drop();
        this->rules.drop();
    }

    int setup(GrepOptions *options) {
        int rc;
        this->opts = options;
        if (options->no_ignore)
            this->rules.disable();
        if (this->matcher.pattern_count() == 0) {
            int i;
            for (i = 0; i < (int)options->patterns.size(); i++) {
                if (this->matcher.add_pattern(options->patterns.at(i)) != 0)
                    return -1;
            }
        }
        rc = this->matcher.setup(options->fixed, options->case_mode,
                                 options->word, options->line_regexp);
        if (rc != 0)
            return -1;
        return 0;
    }

    int glob_included(const char *name, const char *rel, const char *path) {
        int i;
        for (i = 0; i < (int)this->opts->excludes.size(); i++) {
            const char *pat = this->opts->excludes.at(i);
            if (cli_glob_match(pat, name, 0) || cli_glob_match(pat, rel, 0) ||
                cli_glob_match(pat, path, 0))
                return 0;
        }
        if (this->opts->includes.size() == 0u)
            return 1;
        for (i = 0; i < (int)this->opts->includes.size(); i++) {
            const char *pat = this->opts->includes.at(i);
            if (cli_glob_match(pat, name, 0) || cli_glob_match(pat, rel, 0) ||
                cli_glob_match(pat, path, 0))
                return 1;
        }
        return 0;
    }

    int type_filtered(const char *name) {
        int i;
        for (i = 0; i < (int)this->opts->types_not.size(); i++) {
            if (bgrep_type_matches(this->opts->types_not.at(i), name))
                return 1;
        }
        if (this->opts->types.size() == 0u)
            return 0;
        for (i = 0; i < (int)this->opts->types.size(); i++) {
            if (bgrep_type_matches(this->opts->types.at(i), name))
                return 0;
        }
        return 1;
    }

    int selected_line(const char *line, size_t len, size_t *col) {
        size_t s = 0;
        size_t e = 0;
        int m = this->matcher.find_next(line, len, 0, &s, &e);
        if (col != (size_t *)0)
            *col = s + 1u;
        if (this->opts->invert)
            return m ? 0 : 1;
        return m;
    }

    /* Whole-buffer literal scan: only for a single case-sensitive literal
     * without word/line bounds, invert, context or per-match output. */
    int literal_fast_ok(void) {
        if (!this->opts->fixed)
            return 0;
        if (this->matcher.folds())
            return 0;
        if (this->opts->word || this->opts->line_regexp || this->opts->invert)
            return 0;
        if (this->opts->before > 0u || this->opts->after > 0u)
            return 0;
        if (this->opts->only_matching || this->opts->vimgrep)
            return 0;
        if (this->matcher.pattern_count() != 1)
            return 0;
        if (strlen(this->matcher.pattern_at(0)) == 0u)
            return 0;
        return 1;
    }

    void fill_scan_cfg(grep_scan_cfg *cfg) {
        const char *pat = this->matcher.pattern_at(0);
        cfg->count_mode = this->opts->count_mode;
        cfg->list_files_with = this->opts->list_files_with;
        cfg->list_files_without = this->opts->list_files_without;
        cfg->quiet = this->opts->quiet;
        cfg->show_filename = this->out.shows_filename();
        cfg->show_line = this->out.shows_line();
        cfg->show_column = this->out.shows_column();
        cfg->text_mode = this->opts->text_mode;
        cfg->max_count = this->opts->max_count;
        cfg->max_count_set = this->opts->max_count_set;
        cfg->pat = pat;
        cfg->plen = strlen(pat);
        cfg->anchor = cfg->plen > 0u ? bgrep_anchor_index(pat, cfg->plen) : 0u;
        cfg->key = 0;
        if (cfg->plen > 0u)
            __builtin_memcpy(&cfg->key, pat + cfg->anchor, 1);
    }

    void process_raw_literal(const char *bytes, size_t n, const char *filename) {
        grep_scan_cfg cfg;
        GrowBuf outb = GrowBuf();
        int matched;
        this->fill_scan_cfg(&cfg);
        matched = grep_scan_literal(&cfg, bytes, n, filename, &outb);
        if (outb.size() > 0u)
            this->out.write_block(outb.data(), outb.size());
        if (matched) {
            this->any_match = 1;
            if (this->opts->quiet)
                this->stop = 1;
        }
    }

    int par_add(const char *path, long long size) {
        grep_file_entry *grown;
        size_t next;
        size_t plen = strlen(path);
        if (this->par_count >= this->par_cap) {
            next = this->par_cap == 0u ? (size_t)64 : this->par_cap * 2u;
            grown = (grep_file_entry *)stdlib_realloc(
                this->par_files, next * sizeof(grep_file_entry));
            if (grown == (grep_file_entry *)0)
                return -1;
            this->par_files = grown;
            this->par_cap = next;
        }
        if (this->par_paths_len + plen + 1u > this->par_paths_cap) {
            size_t ncap = this->par_paths_cap == 0u ? (size_t)16384
                                                    : this->par_paths_cap * 2u;
            while (ncap < this->par_paths_len + plen + 1u)
                ncap *= 2u;
            char *grown_paths = (char *)stdlib_realloc(this->par_paths, ncap);
            if (grown_paths == (char *)0)
                return -1;
            this->par_paths = grown_paths;
            this->par_paths_cap = ncap;
        }
        memcpy(this->par_paths + this->par_paths_len, path, plen + 1u);
        this->par_files[this->par_count].path_off = this->par_paths_len;
        this->par_files[this->par_count].size = size;
        this->par_paths_len += plen + 1u;
        this->par_count++;
        return 0;
    }

    void emit_one_result(grep_result *r, const char *buf, const char *path) {
        if (r->error) {
            errno = r->errnum;
            cli_perror_path("bgrep", path);
            this->had_error = 1;
            return;
        }
        if (r->len > 0u)
            this->out.write_block(buf + r->out_off, r->len);
        if (r->matched)
            this->any_match = 1;
    }

    void run_parallel(void) {
        size_t n = this->par_count;
        size_t i;
        long ncpu;
        size_t threads;
        size_t t;
        grep_scan_cfg cfg;
        grep_result *results;
        pthread_t tids[8];
        grep_worker_arg args[8];
        size_t work_next = 0u;
        if (n == 0u)
            return;
        this->fill_scan_cfg(&cfg);
        if (n == 1u) {
            grep_result one = {0};
            grep_scan_buf onebuf;
            GrowBuf oneout = GrowBuf();
            onebuf.bytes = (char *)0;
            onebuf.cap = 0u;
            one.error = 0;
            if (grep_scan_file(&cfg, this->par_path(0u),
                               this->par_files[0].size, &one, &onebuf,
                               &oneout) == 0) {
                this->emit_one_result(&one, oneout.data(), this->par_path(0u));
                free(onebuf.bytes);
            } else {
                free(onebuf.bytes);
                errno = one.errnum;
                cli_perror_path("bgrep", this->par_path(0u));
                this->had_error = 1;
            }
            return;
        }
        results = (grep_result *)calloc(n, sizeof(grep_result));
        if (results == (grep_result *)0) {
            for (i = 0u; i < n; i++)
                this->search_file_sized(this->par_path(i),
                                        this->par_files[i].size);
            return;
        }
        ncpu = sysconf(_SC_NPROCESSORS_ONLN);
        threads = ncpu >= 2 ? (size_t)ncpu : 1u;
        if (threads > 8u)
            threads = 8u;
        if (threads > n)
            threads = n;
        if (threads <= 1u) {
            grep_scan_buf seqbuf;
            GrowBuf seqout = GrowBuf();
            seqbuf.bytes = (char *)0;
            seqbuf.cap = 0u;
            for (i = 0u; i < n; i++)
                (void)grep_scan_file(&cfg, this->par_path(i),
                                     this->par_files[i].size, &results[i],
                                     &seqbuf, &seqout);
            free(seqbuf.bytes);
            for (i = 0u; i < n; i++)
                this->emit_one_result(&results[i], seqout.data(),
                                      this->par_path(i));
        } else {
            for (t = 0u; t < threads; t++) {
                args[t].cfg = &cfg;
                args[t].files = this->par_files;
                args[t].paths = this->par_paths;
                args[t].results = results;
                args[t].next = &work_next;
                args[t].total = n;
                args[t].index = (int)t;
                args[t].buf.bytes = (char *)0;
                args[t].buf.cap = 0u;
                args[t].outbuf = (char *)0;
                args[t].outbuf_len = 0u;
            }
            {
                pthread_attr_t attr;
                int have_attr = 0;
                if (pthread_attr_init(&attr) == 0) {
                    (void)pthread_attr_setstacksize(&attr, (size_t)262144);
                    have_attr = 1;
                }
                for (t = 0u; t + 1u < threads; t++)
                    (void)pthread_create(&tids[t],
                                         have_attr ? &attr : (pthread_attr_t *)0,
                                         grep_worker_proc, &args[t]);
                if (have_attr)
                    pthread_attr_destroy(&attr);
            }
            (void)grep_worker_proc(&args[threads - 1u]);
            for (t = 0u; t + 1u < threads; t++)
                (void)pthread_join(tids[t], (void **)0);
            for (i = 0u; i < n; i++) {
                int w = results[i].worker;
                const char *obuf = args[w].outbuf != (char *)0
                                       ? args[w].outbuf : "";
                this->emit_one_result(&results[i], obuf, this->par_path(i));
            }
            for (t = 0u; t < threads; t++) {
                free(args[t].outbuf);
                args[t].outbuf = (char *)0;
            }
        }
        free(results);
    }

    void process_file(FileData *fd, const char *filename) {
        size_t i;
        size_t n = fd->line_count();
        size_t dummy = 0;
        int zero_limit = this->opts->max_count_set &&
                         this->opts->max_count == 0u;
        if (this->opts->list_files_without) {
            int matched = 0;
            for (i = 0; i < n && !matched && !zero_limit; i++) {
                if (this->selected_line(fd->line(i), fd->line_len(i),
                                        &dummy))
                    matched = 1;
            }
            if (!matched) {
                this->out.print_name(filename);
                this->any_match = 1;
            }
            return;
        }
        if (this->opts->list_files_with) {
            int matched = 0;
            for (i = 0; i < n && !matched && !zero_limit; i++) {
                if (this->selected_line(fd->line(i), fd->line_len(i),
                                        &dummy))
                    matched = 1;
            }
            if (matched) {
                this->out.print_name(filename);
                this->any_match = 1;
            }
            return;
        }
        if (this->opts->count_mode) {
            unsigned long count = 0;
            for (i = 0; i < n && !zero_limit; i++) {
                if (this->selected_line(fd->line(i), fd->line_len(i),
                                        &dummy)) {
                    count++;
                    if (this->opts->max_count > 0u &&
                        count >= this->opts->max_count)
                        break;
                }
            }
            if (count > 0u) {
                this->out.print_named_count(filename, count);
                this->any_match = 1;
            }
            return;
        }
        if (this->opts->quiet) {
            for (i = 0; i < n; i++) {
                if (this->selected_line(fd->line(i), fd->line_len(i),
                                        &dummy)) {
                    this->any_match = 1;
                    this->stop = 1;
                    return;
                }
            }
            return;
        }
        if (this->opts->only_matching || this->opts->vimgrep) {
            unsigned long selected = 0;
            for (i = 0; i < n && !zero_limit; i++) {
                const char *line = fd->line(i);
                size_t len = fd->line_len(i);
                size_t from = 0;
                size_t s = 0;
                size_t e = 0;
                int m = this->matcher.find_next(line, len, 0, &s, &e);
                int want = this->opts->invert ? !m : m;
                if (!want)
                    continue;
                selected++;
                this->any_match = 1;
                if (this->opts->invert) {
                    this->out.print_only(filename, i + 1u, 1, line, len);
                } else {
                    while (this->matcher.find_next(line, len, from, &s, &e)) {
                        if (this->opts->vimgrep)
                            this->out.print_line(filename, i + 1u, s + 1u,
                                                 line, len, 0);
                        else
                            this->out.print_only(filename, i + 1u, s + 1u,
                                                 line + s, e - s);
                        if (e <= s)
                            from = s + 1u;
                        else
                            from = e;
                        if (from > len)
                            break;
                    }
                }
                if (this->opts->max_count > 0u &&
                    selected >= this->opts->max_count)
                    break;
            }
            return;
        }
        /* Normal line mode (with optional context). */
        {
            SizeVec selected = SizeVec();
            unsigned long count = 0;
            for (i = 0; i < n && !zero_limit; i++) {
                if (this->selected_line(fd->line(i), fd->line_len(i),
                                        &dummy)) {
                    (void)selected.push(i);
                    this->any_match = 1;
                    count++;
                    if (this->opts->max_count > 0u &&
                        count >= this->opts->max_count)
                        break;
                }
            }
            if (selected.size() == 0u)
                return;
            if (this->opts->before > 0u || this->opts->after > 0u) {
                size_t k = 0;
                size_t mi = 0;
                this->out.begin_file();
                while (k < selected.size()) {
                    size_t mline = selected.at(k);
                    size_t start = mline > this->opts->before
                                       ? mline - this->opts->before
                                       : 0;
                    size_t end = mline + this->opts->after;
                    size_t j;
                    if (end >= n)
                        end = n == 0u ? 0u : n - 1u;
                    k++;
                    while (k < selected.size()) {
                        size_t next = selected.at(k);
                        size_t next_start = next > this->opts->before
                                                ? next - this->opts->before
                                                : 0;
                        size_t next_end;
                        if (next_start > end + 1u)
                            break;
                        next_end = next + this->opts->after;
                        if (next_end >= n)
                            next_end = n - 1u;
                        if (next_end > end)
                            end = next_end;
                        k++;
                    }
                    this->out.gap((long)(start + 1u));
                    for (j = start; j <= end; j++) {
                        int is_match = 0;
                        size_t col = 1;
                        while (mi < selected.size() &&
                               selected.at(mi) < j)
                            mi++;
                        if (mi < selected.size() &&
                            selected.at(mi) == j) {
                            is_match = 1;
                            (void)this->selected_line(fd->line(j),
                                                      fd->line_len(j), &col);
                        }
                        this->out.print_line(filename, j + 1u, col,
                                             fd->line(j), fd->line_len(j),
                                             is_match ? 0 : 1);
                        this->any_match = 1;
                    }
                }
            } else {
                size_t k;
                for (k = 0; k < selected.size(); k++) {
                    size_t j = selected.at(k);
                    size_t col = 1;
                    (void)this->selected_line(fd->line(j), fd->line_len(j),
                                              &col);
                    this->out.print_line(filename, j + 1u, col, fd->line(j),
                                         fd->line_len(j), 0);
                }
            }
        }
    }

    void run_file_data(FileData *fd, const char *filename) {
        int split_rc = fd->split(this->opts->text_mode);
        if (split_rc < 0) {
            this->had_error = 1;
            return;
        }
        if (split_rc > 0)
            return;
        this->process_file(fd, filename);
    }

    void search_file_sized(const char *path, long long known_size) {
        FileData fd = FileData();
        if (this->literal_fast_ok()) {
            grep_scan_cfg cfg;
            grep_scan_buf sb;
            GrowBuf sbo = GrowBuf();
            grep_result one = {0};
            sb.bytes = (char *)0;
            sb.cap = 0u;
            this->fill_scan_cfg(&cfg);
            if (grep_scan_file(&cfg, path, known_size, &one, &sb, &sbo) == 0) {
                if (one.len > 0u)
                    this->out.write_block(sbo.data() + one.out_off, one.len);
                if (one.matched) {
                    this->any_match = 1;
                    if (this->opts->quiet)
                        this->stop = 1;
                }
                free(sb.bytes);
                return;
            }
            free(sb.bytes);
            if (one.error != 0) {
                errno = one.errnum;
                cli_perror_path("bgrep", path);
                this->had_error = 1;
                return;
            }
        }
        if (fd.load_file(path) != 0) {
            cli_perror_path("bgrep", path);
            this->had_error = 1;
            return;
        }
        this->run_file_data(&fd, path);
        fd.drop();
    }

    void search_file(const char *path) { this->search_file_sized(path, -1); }

    void search_stdin(void) {
        FileData fd = FileData();
        if (fd.load_stream(stdin) != 0) {
            this->had_error = 1;
            return;
        }
        if (this->literal_fast_ok())
            this->process_raw_literal(fd.buf.mutable_data(), fd.buf.size(),
                                      "(standard input)");
        else
            this->run_file_data(&fd, "(standard input)");
        fd.drop();
    }

    int file_selected(const char *name, const char *rel, const char *path) {
        if (this->rules.matches(rel, name, 0))
            return 0;
        if (this->type_filtered(name))
            return 0;
        if (!this->glob_included(name, rel, path))
            return 0;
        return 1;
    }

    void walk_dir(const char *root, const char *rel) {
        char dirpath[PATH_MAX];
        DIR *d;
        struct dirent *ent;
        if (this->stop)
            return;
        if (rel[0] == '\0') {
            if (strlen(root) >= sizeof(dirpath))
                return;
            memcpy(dirpath, root, strlen(root) + 1u);
        } else if (cli_join_path(root, rel, dirpath, sizeof(dirpath)) != 0) {
            return;
        }
        d = opendir(dirpath);
        if (d == (DIR *)0) {
            cli_perror_path("bgrep", dirpath);
            this->had_error = 1;
            return;
        }
        while (!this->stop && (ent = readdir(d)) != (struct dirent *)0) {
            const char *name = ent->d_name;
            char child_rel[PATH_MAX];
            char child_path[PATH_MAX];
            struct stat st = {0};
            int kind = 0;
            int have_stat = 0;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
                continue;
            if (!this->opts->hidden && cli_is_hidden_name(name))
                continue;
            if (strcmp(name, ".git") == 0)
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
#if defined(DT_DIR) && defined(DT_REG)
            if (ent->d_type == DT_DIR)
                kind = 1;
            else if (ent->d_type == DT_REG)
                kind = 2;
#endif
            if (kind == 0) {
                if (lstat(child_path, &st) != 0) {
                    cli_perror_path("bgrep", child_path);
                    this->had_error = 1;
                    continue;
                }
                have_stat = 1;
                if (S_ISDIR(st.st_mode))
                    kind = 1;
                else if (S_ISREG(st.st_mode))
                    kind = 2;
            }
            if (kind == 1) {
                if (this->rules.matches(child_rel, name, 1))
                    continue;
                this->walk_dir(root, child_rel);
            } else if (kind == 2) {
                long long fsize = have_stat ? (long long)st.st_size : -1;
                if (!this->file_selected(name, child_rel, child_path))
                    continue;
                if (this->opts->files_mode)
                    this->out.print_name(child_path);
                else if (this->par_enabled) {
                    if (this->par_add(child_path, fsize) != 0)
                        this->had_error = 1;
                } else
                    this->search_file_sized(child_path, fsize);
            }
        }
        closedir(d);
    }

    void run(void) {
        size_t i;
        int show = 0;
        int show_line = 0;
        int show_col = 0;
        int ctx = (this->opts->before > 0u || this->opts->after > 0u) ? 1 : 0;
        if (this->opts->no_filename)
            show = 0;
        else if (this->opts->with_filename)
            show = 1;
        else if (this->opts->read_stdin)
            show = 0;
        else if (this->opts->paths.size() == 1u) {
            struct stat st = {0};
            if (lstat(this->opts->paths.at(0), &st) == 0 &&
                S_ISDIR(st.st_mode))
                show = 1;
        } else
            show = 1;
        if (this->opts->vimgrep)
            show = 1;
        show_line = this->opts->vimgrep || this->opts->column ||
                    (this->opts->line_number && !this->opts->no_line_number);
        show_col = this->opts->vimgrep || this->opts->column;
        this->out.configure(show, show_line, show_col, ctx);
        if (this->opts->type_list_mode) {
            bgrep_type_list(stdout);
            return;
        }
        if (this->opts->read_stdin) {
            this->search_stdin();
            return;
        }
        this->par_enabled = this->literal_fast_ok();
        for (i = 0; i < this->opts->paths.size() && !this->stop; i++) {
            const char *root = this->opts->paths.at(i);
            struct stat st = {0};
            if (stat(root, &st) != 0) {
                cli_perror_path("bgrep", root);
                this->had_error = 1;
                continue;
            }
            if (S_ISDIR(st.st_mode)) {
                if (!this->opts->no_ignore)
                    this->rules.load_root(root);
                this->walk_dir(root, "");
            } else if (S_ISREG(st.st_mode)) {
                const char *base = root;
                const char *slash = strrchr(root, '/');
                if (slash != (const char *)0)
                    base = slash + 1;
                if (!this->glob_included(base, base, root) ||
                    this->type_filtered(base))
                    continue;
                if (this->opts->files_mode)
                    this->out.print_name(root);
                else if (this->par_enabled) {
                    if (this->par_add(root, (long long)st.st_size) != 0)
                        this->had_error = 1;
                } else
                    this->search_file(root);
            } else {
                fprintf(stderr,
                        "bgrep: %s: not a regular file or directory\n", root);
                this->had_error = 1;
            }
        }
        if (this->par_enabled && this->par_count > 0u
            && !this->opts->files_mode)
            this->run_parallel();
    }

    int exit_code(void) {
        if (this->had_error)
            return 2;
        if (this->opts->files_mode)
            return 0;
        return this->any_match ? 0 : 1;
    }
};

int main(int argc, char **argv) {
    GrepOptions opts = GrepOptions();
    GrepRunner runner = GrepRunner();
    int i = 1;
    int parse_error = 0;
    int status = 0;
    int have_pattern_start = 0;

    while (i < argc && !parse_error) {
        const char *arg = cli_argv_get(argv, i);
        if (strcmp(arg, "--") == 0) {
            i++;
            while (i < argc) {
                const char *pos = cli_argv_get(argv, i);
                if (opts.patterns.size() == 0u && !have_pattern_start &&
                    !opts.files_mode && !opts.type_list_mode) {
                    if (opts.patterns.push(pos) != 0)
                        parse_error = 1;
                    have_pattern_start = 1;
                } else if (opts.paths.push(pos) != 0) {
                    parse_error = 1;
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
                strchr("efABCmtTg", arg[1]) != (char *)0) {
                name[0] = '-';
                name[1] = arg[1];
                name[2] = '\0';
                value = arg + 2;
                has_value = 1;
            } else if (eq != (const char *)0) {
                nlen = (size_t)(eq - arg);
                if (nlen >= sizeof(name)) {
                    parse_error = 1;
                    break;
                }
                memcpy(name, arg, nlen);
                name[nlen] = '\0';
                value = eq + 1;
                has_value = 1;
            } else {
                if (strlen(arg) >= sizeof(name)) {
                    parse_error = 1;
                    break;
                }
                memcpy(name, arg, strlen(arg) + 1u);
            }
            if (strcmp(name, "-h") == 0 || strcmp(name, "--help") == 0) {
                bgrep_usage(stdout);
                return 0;
            }
            if (strcmp(name, "-V") == 0 || strcmp(name, "--version") == 0) {
                printf("bgrep %s (C+ port)\n", BGREP_VERSION);
                return 0;
            }
            if (strcmp(name, "--type-list") == 0) {
                opts.type_list_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--files") == 0) {
                opts.files_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--no-heading") == 0) {
                i++;
                continue;
            }
            if (strcmp(name, "-F") == 0 || strcmp(name, "--fixed-strings") == 0) {
                opts.fixed = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-i") == 0 || strcmp(name, "--ignore-case") == 0) {
                opts.case_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-S") == 0 || strcmp(name, "--smart-case") == 0) {
                opts.case_mode = 3;
                i++;
                continue;
            }
            if (strcmp(name, "-s") == 0 || strcmp(name, "--case-sensitive") == 0) {
                opts.case_mode = 2;
                i++;
                continue;
            }
            if (strcmp(name, "-w") == 0 || strcmp(name, "--word-regexp") == 0) {
                opts.word = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-x") == 0 || strcmp(name, "--line-regexp") == 0) {
                opts.line_regexp = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-v") == 0 || strcmp(name, "--invert-match") == 0) {
                opts.invert = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-n") == 0 || strcmp(name, "--line-number") == 0) {
                opts.line_number = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-N") == 0 || strcmp(name, "--no-line-number") == 0) {
                opts.no_line_number = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-H") == 0 || strcmp(name, "--with-filename") == 0) {
                opts.with_filename = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-I") == 0 || strcmp(name, "--no-filename") == 0) {
                opts.no_filename = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-c") == 0 || strcmp(name, "--count") == 0) {
                opts.count_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-l") == 0 || strcmp(name, "--files-with-matches") == 0) {
                opts.list_files_with = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--files-without-match") == 0) {
                opts.list_files_without = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-o") == 0 || strcmp(name, "--only-matching") == 0) {
                opts.only_matching = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--column") == 0) {
                opts.column = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--vimgrep") == 0) {
                opts.vimgrep = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-q") == 0 || strcmp(name, "--quiet") == 0) {
                opts.quiet = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-a") == 0 || strcmp(name, "--text") == 0) {
                opts.text_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--hidden") == 0) {
                opts.hidden = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-u") == 0 || strcmp(name, "--unrestricted") == 0) {
                opts.hidden = 1;
                opts.no_ignore = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--no-ignore") == 0) {
                opts.no_ignore = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-e") == 0 || strcmp(name, "--regexp") == 0 ||
                strcmp(name, "-f") == 0 || strcmp(name, "--file") == 0 ||
                strcmp(name, "-A") == 0 || strcmp(name, "--after-context") == 0 ||
                strcmp(name, "-B") == 0 || strcmp(name, "--before-context") == 0 ||
                strcmp(name, "-C") == 0 || strcmp(name, "--context") == 0 ||
                strcmp(name, "-m") == 0 || strcmp(name, "--max-count") == 0 ||
                strcmp(name, "-t") == 0 || strcmp(name, "--type") == 0 ||
                strcmp(name, "-T") == 0 || strcmp(name, "--type-not") == 0 ||
                strcmp(name, "-g") == 0 || strcmp(name, "--glob") == 0) {
                unsigned long num = 0;
                if (!has_value) {
                    if (i + 1 >= argc) {
                        fprintf(stderr, "bgrep: option '%s' needs a value\n", name);
                        parse_error = 1;
                        break;
                    }
                    value = cli_argv_get(argv, i + 1);
                    i += 2;
                } else {
                    i++;
                }
                if (strcmp(name, "-e") == 0 || strcmp(name, "--regexp") == 0) {
                    if (opts.patterns.push(value) != 0)
                        parse_error = 1;
                    have_pattern_start = 1;
                } else if (strcmp(name, "-f") == 0 || strcmp(name, "--file") == 0) {
                    if (opts.add_pattern_file(value) != 0) {
                        fprintf(stderr, "bgrep: cannot read pattern file '%s'\n", value);
                        parse_error = 1;
                    }
                    have_pattern_start = 1;
                } else if (strcmp(name, "-A") == 0 || strcmp(name, "--after-context") == 0) {
                    if (bgrep_parse_ulong_arg(value, &num) != 0) {
                        parse_error = 1;
                    } else {
                        opts.after = num;
                    }
                } else if (strcmp(name, "-B") == 0 || strcmp(name, "--before-context") == 0) {
                    if (bgrep_parse_ulong_arg(value, &num) != 0) {
                        parse_error = 1;
                    } else {
                        opts.before = num;
                    }
                } else if (strcmp(name, "-C") == 0 || strcmp(name, "--context") == 0) {
                    if (bgrep_parse_ulong_arg(value, &num) != 0) {
                        parse_error = 1;
                    } else {
                        opts.before = num;
                        opts.after = num;
                    }
                } else if (strcmp(name, "-m") == 0 || strcmp(name, "--max-count") == 0) {
                    if (bgrep_parse_ulong_arg(value, &num) != 0) {
                        parse_error = 1;
                    } else {
                        opts.max_count = num;
                        opts.max_count_set = 1;
                    }
                } else if (strcmp(name, "-t") == 0 || strcmp(name, "--type") == 0) {
                    if (!bgrep_type_known(value)) {
                        fprintf(stderr, "bgrep: unknown type '%s'\n", value);
                        parse_error = 1;
                    } else if (opts.types.push(value) != 0) {
                        parse_error = 1;
                    }
                } else if (strcmp(name, "-T") == 0 || strcmp(name, "--type-not") == 0) {
                    if (!bgrep_type_known(value)) {
                        fprintf(stderr, "bgrep: unknown type '%s'\n", value);
                        parse_error = 1;
                    } else if (opts.types_not.push(value) != 0) {
                        parse_error = 1;
                    }
                } else if (strcmp(name, "-g") == 0 || strcmp(name, "--glob") == 0) {
                    if (value[0] == '!') {
                        if (opts.excludes.push(value + 1) != 0)
                            parse_error = 1;
                    } else if (opts.includes.push(value) != 0) {
                        parse_error = 1;
                    }
                }
                continue;
            }
            fprintf(stderr, "bgrep: unrecognized flag '%s'\n", arg);
            parse_error = 1;
            break;
        }
        if (opts.patterns.size() == 0u && !have_pattern_start &&
            !opts.files_mode && !opts.type_list_mode) {
            if (opts.patterns.push(arg) != 0)
                parse_error = 1;
            have_pattern_start = 1;
        } else if (opts.paths.push(arg) != 0) {
            parse_error = 1;
        }
        i++;
    }
    if (parse_error)
        return 2;
    if (opts.type_list_mode)
        return runner.setup(&opts) == 0 ? (runner.run(), 0) : 2;
    if (opts.patterns.size() == 0u && !opts.files_mode) {
        fprintf(stderr, "bgrep: no pattern given\n");
        return 2;
    }
    if (opts.only_matching && opts.invert) {
        fprintf(stderr, "bgrep: --only-matching cannot be used with --invert-match\n");
        return 2;
    }
    if (opts.paths.size() == 0u) {
        struct stat st = {0};
        if (fstat(0, &st) == 0 &&
            (S_ISFIFO(st.st_mode) || S_ISREG(st.st_mode) ||
             S_ISSOCK(st.st_mode))) {
            opts.read_stdin = 1;
        } else {
            if (opts.paths.push(".") != 0)
                return 2;
        }
    }
    if (!opts.files_mode && !opts.type_list_mode) {
        size_t pi;
        for (pi = 0; pi < opts.patterns.size(); pi++) {
            if (runner.matcher_add(opts.patterns.at(pi)) != 0) {
                fprintf(stderr, "bgrep: too many patterns\n");
                return 2;
            }
        }
    }
    {
        int setup_rc = runner.setup(&opts);
        if (setup_rc != 0) {
            fprintf(stderr, "bgrep: invalid regular expression\n");
            return 2;
        }
    }
    runner.run();
    status = runner.exit_code();
    runner.cleanup();
    opts.drop();
    return status;
}
