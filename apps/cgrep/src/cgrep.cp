/* bgrep — a grep/ripgrep-compatible line search tool written in C+.
 *
 * Implements the core of Blood's bgrep (0.1.9): literal fast path via
 * memmem/strstr, POSIX ERE regex fallback, recursive walking with ignore and
 * glob filters, context, counts, and vimgrep output.  Unsupported flags fail
 * with exit 2 instead of being ignored.
 */
#include <cplus/cplus.h>
#include "stdlib/ctl/vector.hp"
#include "stdlib/ctl/string.hp"
#include "stdlib/string.hp"
#include "stdlib/arena.hp"
#include "stdlib/error.hp"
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

class FileType {
    const char *name;
    const char *exts;

    const char *type_name(void) { return this->name; }
    const char *extensions(void) { return this->exts; }

    int is_named(const char *other) {
        if (strcmp(this->name, other) == 0)
            return 1;
        return 0;
    }

    int has_extension(const char *filename) {
        const char *dot = strrchr(filename, '.');
        const char *p;
        if (dot == (const char *)0)
            return 0;
        p = this->exts;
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
};

static FileType g_file_types[] = {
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

class FileTypes {
    void list(FILE *out) {
        int i;
        for (i = 0; g_file_types[i].type_name() != NULL; i++) {
            const char *exts = g_file_types[i].extensions();
            const char *p = exts;
            int first = 1;
            fprintf(out, "%s: ", g_file_types[i].type_name());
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

    int known(const char *name) {
        int i;
        for (i = 0; g_file_types[i].type_name() != NULL; i++) {
            if (g_file_types[i].is_named(name))
                return 1;
        }
        return 0;
    }

    int matches(const char *name, const char *filename) {
        int i;
        for (i = 0; g_file_types[i].type_name() != NULL; i++) {
            if (g_file_types[i].is_named(name))
                return g_file_types[i].has_extension(filename);
        }
        return 0;
    }
};

class GrepUsage {
    void print(FILE *out) {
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
};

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

    void reset(void) {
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

class ScanResult {
    size_t out_off;
    size_t len;
    int matched;
    int error;
    int errnum;
    int worker;

    ScanResult(void) {
        this->out_off = 0u;
        this->len = 0u;
        this->matched = 0;
        this->error = 0;
        this->errnum = 0;
        this->worker = 0;
    }
};

/* Reader buffer used by the scan workers; plain malloc keeps workers off the
 * shared checked-heap metadata table. */
class ScanBuffer {
    char *bytes;
    size_t cap;

    ScanBuffer(void) {
        this->bytes = (char *)0;
        this->cap = 0u;
    }

    void drop(void) {
        free(this->bytes);
        this->bytes = (char *)0;
        this->cap = 0u;
    }
};

class FileEntry {
    size_t path_off;
    long long size;

    FileEntry(void) {
        this->path_off = 0u;
        this->size = 0;
    }

    size_t path_offset(void) { return this->path_off; }
    long long file_size(void) { return this->size; }
    void set_path_offset(size_t offset) { this->path_off = offset; }
    void set_file_size(long long bytes) { this->size = bytes; }
};

class ScanConfig {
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

    ScanConfig(void) {
        this->count_mode = 0;
        this->list_files_with = 0;
        this->list_files_without = 0;
        this->quiet = 0;
        this->show_filename = 0;
        this->show_line = 0;
        this->show_column = 0;
        this->text_mode = 0;
        this->max_count = 0ul;
        this->max_count_set = 0;
        this->pat = "";
        this->plen = 0u;
        this->anchor = 0u;
        this->key = 0;
    }

    /* Relative frequency of bytes in ordinary source/JSON/TSV text; a higher
     * rank means memchr will hit it more often.  The scanner anchors on the
     * rarest byte of the pattern so memchr skips nearly the whole buffer per
     * candidate instead of stopping at every common letter. */
    unsigned char byte_rank(unsigned char c) {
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

    size_t anchor_index(const char *pattern, size_t len) {
        size_t best = 0u;
        size_t best_rank = 255u;
        size_t i;
        for (i = 0u; i < len; i++) {
            unsigned char c = 0;
            unsigned char r;
            __builtin_memcpy(&c, pattern + i, 1);
            r = this->byte_rank(c);
            if (r < best_rank) {
                best_rank = r;
                best = i;
                if (r <= 2u)
                    break;
            }
        }
        return best;
    }

    void set_pattern(const char *pattern) {
        this->pat = pattern;
        this->plen = strlen(pattern);
        this->anchor = this->plen > 0u
                           ? this->anchor_index(pattern, this->plen)
                           : 0u;
        this->key = 0;
        if (this->plen > 0u)
            __builtin_memcpy(&this->key, pattern + this->anchor, 1);
    }

    /* Literal search over an arbitrary buffer, anchored on the rarest pattern
     * byte and confirmed with memcmp.  The anchor offset and key byte are
     * precomputed once per pattern by set_pattern(). */
    const char * CPLUS_NULLABLE find_at(const char *hay, size_t hlen) {
        const char *p = hay;
        const char *limit;
        if (this->plen == 0u || this->plen > hlen)
            return (const char *)0;
        limit = hay + hlen - this->plen;
        while (p <= limit) {
            const char *hit = (const char *)memchr(
                p + this->anchor, (int)(unsigned char)this->key,
                (size_t)((limit - p) + 1u));
            if (hit == (const char *)0)
                return (const char *)0;
            if (memcmp(hit - this->anchor, this->pat, this->plen) == 0)
                return hit - this->anchor;
            p = hit - this->anchor + 1u;
        }
        return (const char *)0;
    }

    size_t fmt_ulong(char *out, unsigned long v) {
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

    void append_prefix(GrowBuf *outbuf, const char *filename, size_t lineno,
                       size_t col) {
        char tmp[32];
        size_t n;
        if (this->show_filename) {
            (void)outbuf->append(filename, strlen(filename));
            (void)outbuf->append(":", 1);
        }
        if (this->show_line) {
            n = this->fmt_ulong(tmp, (unsigned long)lineno);
            (void)outbuf->append(tmp, n);
            (void)outbuf->append(":", 1);
        }
        if (this->show_column) {
            n = this->fmt_ulong(tmp, (unsigned long)col);
            tmp[n] = ':';
            (void)outbuf->append(tmp, n + 1u);
        }
    }

    size_t count_newlines(const char *p, size_t n) {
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

    /* Scan one whole buffer for a literal and append this file's output to
     * outb.  Returns 1 when at least one line matched. */
    int scan_literal(const char *data, size_t n, const char *filename,
                     GrowBuf *outb) {
        const char *end = data + n;
        const char *cur = data;
        size_t newline_scan = 0;
        size_t line_no = 0;
        unsigned long count = 0;
        size_t scan = n < 65536u ? n : 65536u;
        int zero_limit = this->max_count_set && this->max_count == 0u;
        if (!this->text_mode && memchr(data, '\0', scan) != (const char *)0)
            return 0;
        while (cur < end && !zero_limit) {
            const char *hit = this->find_at(cur, (size_t)(end - cur));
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
                    line_no += this->count_newlines(data + at, upto - at);
                    newline_scan = upto;
                }
            }
            lineno = line_no + 1u;
            count++;
            if (this->quiet)
                break;
            if (this->list_files_with || this->list_files_without)
                break;
            if (!this->count_mode) {
                this->append_prefix(outb, filename, lineno,
                                    (size_t)(hit - ls) + 1u);
                (void)outb->append(ls, len);
                (void)outb->append("\n", 1);
            }
            if (this->max_count_set && count >= this->max_count)
                break;
            cur = le > hit ? le : hit + 1;
        }
        if (this->list_files_with) {
            if (count > 0u) {
                (void)outb->append(filename, strlen(filename));
                (void)outb->append("\n", 1);
                return 1;
            }
            return 0;
        }
        if (this->list_files_without) {
            if (count == 0u) {
                (void)outb->append(filename, strlen(filename));
                (void)outb->append("\n", 1);
                return 1;
            }
            return 0;
        }
        if (this->count_mode) {
            if (count > 0u) {
                char tmp[64];
                int w;
                if (this->show_filename)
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

    int ensure_buffer(ScanBuffer *b, size_t need) {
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

    ssize_t read_chunk(int fd, ScanBuffer *b, size_t len, size_t ask) {
        ssize_t got = read(fd, b->bytes + len, ask);
        return got;
    }

    int scan_fd(int mfd, const char *path, long long known_size,
                ScanResult *res, ScanBuffer *readbuf, GrowBuf *outb) {
        size_t len = 0;
        size_t out_off = outb->size();
        int matched;
        res->error = 0;
        res->errnum = 0;
        res->out_off = 0u;
        res->len = 0u;
        if (known_size >= 0) {
            size_t want = (size_t)known_size;
            if (want > 0u && this->ensure_buffer(readbuf, want + 1u) != 0) {
                res->error = 1;
                res->errnum = ENOMEM;
                return -1;
            }
            while (len < want) {
                size_t ask = want - len;
                if (ask > readbuf->cap - len)
                    ask = readbuf->cap - len;
                ssize_t got = this->read_chunk(mfd, readbuf, len, ask);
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
            if (this->ensure_buffer(readbuf, (size_t)65536) != 0) {
                res->error = 1;
                res->errnum = ENOMEM;
                return -1;
            }
            for (;;) {
                ssize_t got;
                size_t ask;
                if (len == readbuf->cap &&
                    this->ensure_buffer(readbuf, readbuf->cap * 2u) != 0) {
                    res->error = 1;
                    res->errnum = ENOMEM;
                    return -1;
                }
                ask = readbuf->cap - len;
                got = this->read_chunk(mfd, readbuf, len, ask);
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
        matched = this->scan_literal(readbuf->bytes != (char *)0 ? readbuf->bytes : "",
                                     len, path, outb);
        res->out_off = out_off;
        res->len = outb->size() - out_off;
        res->matched = matched;
        return 0;
    }

    int scan_file(const char *path, long long known_size, ScanResult *res,
                  ScanBuffer *readbuf, GrowBuf *outb) {
        int mfd = open(path, O_RDONLY);
        if (mfd < 0) {
            res->error = 1;
            res->errnum = errno;
            res->out_off = 0u;
            res->len = 0u;
            return -1;
        }
        (void)this->scan_fd(mfd, path, known_size, res, readbuf, outb);
        close(mfd);
        return 0;
    }
};

class WorkerTask {
    const ScanConfig *cfg;
    vector<FileEntry, arena> *files;
    ScanResult *results;
    size_t *next;
    size_t total;
    int index;
    ScanBuffer buf;
    char *outbuf;
    size_t outbuf_len;
    const char *paths;

    WorkerTask(void) {
        this->cfg = (const ScanConfig *)0;
        this->files = (vector<FileEntry, arena> *)0;
        this->results = (ScanResult *)0;
        this->next = (size_t *)0;
        this->total = 0u;
        this->index = 0;
        this->outbuf = (char *)0;
        this->outbuf_len = 0u;
        this->paths = "";
    }

    void init(const ScanConfig *config, vector<FileEntry, arena> *file_list,
              const char *path_pool, ScanResult *result_list, size_t *next_index,
              size_t count, int worker_index) {
        this->cfg = config;
        this->files = file_list;
        this->paths = path_pool;
        this->results = result_list;
        this->next = next_index;
        this->total = count;
        this->index = worker_index;
        this->buf.bytes = (char *)0;
        this->buf.cap = 0u;
        this->outbuf = (char *)0;
        this->outbuf_len = 0u;
    }

    void run(void) {
        GrowBuf outb = GrowBuf();
        this->outbuf = (char *)0;
        this->outbuf_len = 0u;
        for (;;) {
            size_t i = __atomic_fetch_add(this->next, 1u, __ATOMIC_RELAXED);
            const char *path;
            int mfd;
            FileEntry entry;
            if (i >= this->total)
                break;
            entry = this->files->at(i);
            path = this->paths + entry.path_off;
            this->results[i].worker = this->index;
            mfd = open(path, O_RDONLY);
            if (mfd < 0) {
                this->results[i].error = 1;
                this->results[i].errnum = errno;
                this->results[i].out_off = 0u;
                this->results[i].len = 0u;
                continue;
            }
            (void)this->cfg->scan_fd(mfd, path, entry.size,
                                     &this->results[i], &this->buf, &outb);
            close(mfd);
        }
        this->outbuf = outb.take(&this->outbuf_len);
        this->buf.drop();
    }
};

static void *cgrep_worker_entry(void *p) {
    WorkerTask *task = (WorkerTask *)p;
    task->run();
    return p;
}

class GrepMatcher {
    StrVec raw;
    GrepSlot slots[BGREP_MAX_PATTERNS];
    int slot_count;
    int fixed;
    int fold;
    int word;
    int line_regexp;

    int has_upper(const char *text) {
        const char *p;
        for (p = text; *p != '\0'; p++) {
            if (*p >= 'A' && *p <= 'Z')
                return 1;
        }
        return 0;
    }

    int is_word_byte(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_';
    }

    int word_bounds(const char *line, size_t len, size_t start, size_t end) {
        char before = 0;
        char after = 0;
        if (start > 0u) {
            __builtin_memcpy(&before, line + start - 1u, 1);
            if (this->is_word_byte(before))
                return 0;
        }
        if (end < len) {
            __builtin_memcpy(&after, line + end, 1);
            if (this->is_word_byte(after))
                return 0;
        }
        return 1;
    }

    int literal_find(const char *line, size_t len, const char *pat,
                     size_t plen, int fold, size_t from, size_t *start,
                     size_t *end) {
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
                if (this->has_upper(this->raw.at(i))) {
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
                    if (!this->literal_find(line, len, pat, plen, this->fold, 0, &s,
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
                        this->word_bounds(line, len, s, e)) {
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
                while (this->literal_find(line, len, pat, plen, this->fold, f, &s,
                                    &e)) {
                    if (!this->word || this->word_bounds(line, len, s, e)) {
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

class FileData {
    ByteBuf buf;
    vector<size_t, arena> span_starts;
    vector<size_t, arena> span_lens;
    int binary;

    FileData(void) {
        this->binary = 0;
        this->buf.init();
    }

    int add_span(size_t start, size_t len) {
        if (this->span_starts.push(start) != 0)
            return -1;
        return this->span_lens.push(len);
    }

    size_t line_count(void) { return this->span_starts.length(); }
    int is_binary(void) { return this->binary; }
    const char *line(size_t index) {
        return this->buf.mutable_data() + this->span_starts.at(index);
    }
    size_t line_len(size_t index) {
        return this->span_lens.at(index);
    }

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
        this->span_starts.drop();
        this->span_lens.drop();
        this->binary = 0;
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

    int parse_ulong_arg(const char *value, unsigned long *out) {
        unsigned long v = 0;
        if (cli_parse_ulong(value, &v) != 0)
            return -1;
        *out = v;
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
    FileTypes file_types;
    int stop;
    int any_match;
    int had_error;
    int par_enabled;
    vector<FileEntry, arena> par_files;
    vector<size_t, arena> selected;
    GrowBuf par_paths;

    GrepRunner(void) {
        this->opts = (GrepOptions *)0;
        this->stop = 0;
        this->any_match = 0;
        this->had_error = 0;
        this->par_enabled = 0;
        this->par_paths.reset();
        this->matcher.reset();
        this->out.init();
        this->rules.init();
    }

    int matcher_add(const char *pattern) {
        return this->matcher.add_pattern(pattern);
    }

    const char *par_path(size_t idx) {
        return this->par_paths.data() + this->par_files.at(idx).path_off;
    }

    void cleanup(void) {
        this->par_files.drop();
        this->par_paths.drop();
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
            if (this->file_types.matches(this->opts->types_not.at(i), name))
                return 1;
        }
        if (this->opts->types.size() == 0u)
            return 0;
        for (i = 0; i < (int)this->opts->types.size(); i++) {
            if (this->file_types.matches(this->opts->types.at(i), name))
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

    void fill_scan_cfg(ScanConfig *cfg) {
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
        cfg->set_pattern(pat);
    }

    void process_raw_literal(const char *bytes, size_t n, const char *filename) {
        ScanConfig cfg = ScanConfig();
        GrowBuf outb = GrowBuf();
        int matched;
        this->fill_scan_cfg(&cfg);
        matched = cfg.scan_literal(bytes, n, filename, &outb);
        if (outb.size() > 0u)
            this->out.write_block(outb.data(), outb.size());
        if (matched) {
            this->any_match = 1;
            if (this->opts->quiet)
                this->stop = 1;
        }
    }

    int par_add(const char *path, long long size) {
        size_t plen = strlen(path);
        FileEntry entry = FileEntry();
        entry.set_path_offset(this->par_paths.size());
        entry.set_file_size(size);
        if (this->par_paths.append(path, plen + 1u) != 0)
            return -1;
        return this->par_files.push(entry);
    }

    void emit_one_result(ScanResult *r, const char *buf, const char *path) {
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
        size_t n = this->par_files.length();
        size_t i;
        long ncpu;
        size_t threads;
        size_t t;
        ScanConfig cfg = ScanConfig();
        ScanResult *results;
        pthread_t tids[8];
        WorkerTask args[8];
        size_t work_next = 0u;
        if (n == 0u)
            return;
        this->fill_scan_cfg(&cfg);
        if (n == 1u) {
            ScanResult one = ScanResult();
            ScanBuffer onebuf = ScanBuffer();
            GrowBuf oneout = GrowBuf();
            if (cfg.scan_file(this->par_path(0u),
                              this->par_files.at(0u).size,
                              &one, &onebuf, &oneout) == 0) {
                this->emit_one_result(&one, oneout.data(), this->par_path(0u));
                onebuf.drop();
            } else {
                onebuf.drop();
                errno = one.errnum;
                cli_perror_path("bgrep", this->par_path(0u));
                this->had_error = 1;
            }
            return;
        }
        results = (ScanResult *)calloc(n, sizeof(ScanResult));
        if (results == (ScanResult *)0) {
            for (i = 0u; i < n; i++)
                this->search_file_sized(this->par_path(i),
                                        this->par_files.at(i).size);
            return;
        }
        ncpu = sysconf(_SC_NPROCESSORS_ONLN);
        threads = ncpu >= 2 ? (size_t)ncpu : 1u;
        if (threads > 8u)
            threads = 8u;
        if (threads > n)
            threads = n;
        if (threads <= 1u) {
            ScanBuffer seqbuf = ScanBuffer();
            GrowBuf seqout = GrowBuf();
            for (i = 0u; i < n; i++)
                (void)cfg.scan_file(this->par_path(i),
                                    this->par_files.at(i).size,
                                    &results[i], &seqbuf, &seqout);
            seqbuf.drop();
            for (i = 0u; i < n; i++)
                this->emit_one_result(&results[i], seqout.data(),
                                      this->par_path(i));
        } else {
            for (t = 0u; t < threads; t++)
                args[t].init(&cfg, &this->par_files, this->par_paths.data(),
                             results, &work_next, n, (int)t);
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
                                         cgrep_worker_entry, &args[t]);
                if (have_attr)
                    pthread_attr_destroy(&attr);
            }
            (void)cgrep_worker_entry(&args[threads - 1u]);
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
            this->selected.clear();
            unsigned long count = 0;
            for (i = 0; i < n && !zero_limit; i++) {
                if (this->selected_line(fd->line(i), fd->line_len(i),
                                        &dummy)) {
                    (void)this->selected.push(i);
                    this->any_match = 1;
                    count++;
                    if (this->opts->max_count > 0u &&
                        count >= this->opts->max_count)
                        break;
                }
            }
            if (this->selected.length() == 0u)
                return;
            if (this->opts->before > 0u || this->opts->after > 0u) {
                size_t k = 0;
                size_t mi = 0;
                this->out.begin_file();
                while (k < this->selected.length()) {
                    size_t mline = this->selected.at(k);
                    size_t start = mline > this->opts->before
                                       ? mline - this->opts->before
                                       : 0;
                    size_t end = mline + this->opts->after;
                    size_t j;
                    if (end >= n)
                        end = n == 0u ? 0u : n - 1u;
                    k++;
                    while (k < this->selected.length()) {
                        size_t next = this->selected.at(k);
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
                        while (mi < this->selected.length() &&
                               this->selected.at(mi) < j)
                            mi++;
                        if (mi < this->selected.length() &&
                            this->selected.at(mi) == j) {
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
                for (k = 0; k < this->selected.length(); k++) {
                    size_t j = this->selected.at(k);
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
            ScanConfig cfg = ScanConfig();
            ScanBuffer sb = ScanBuffer();
            GrowBuf sbo = GrowBuf();
            ScanResult one = ScanResult();
            this->fill_scan_cfg(&cfg);
            if (cfg.scan_file(path, known_size, &one, &sb, &sbo) == 0) {
                if (one.len > 0u)
                    this->out.write_block(sbo.data() + one.out_off, one.len);
                if (one.matched) {
                    this->any_match = 1;
                    if (this->opts->quiet)
                        this->stop = 1;
                }
                sb.drop();
                return;
            }
            sb.drop();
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
            this->file_types.list(stdout);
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
        if (this->par_enabled && this->par_files.length() > 0u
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
    GrepUsage usage = GrepUsage();
    FileTypes file_types = FileTypes();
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
                usage.print(stdout);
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
                    if (opts.parse_ulong_arg(value, &num) != 0) {
                        parse_error = 1;
                    } else {
                        opts.after = num;
                    }
                } else if (strcmp(name, "-B") == 0 || strcmp(name, "--before-context") == 0) {
                    if (opts.parse_ulong_arg(value, &num) != 0) {
                        parse_error = 1;
                    } else {
                        opts.before = num;
                    }
                } else if (strcmp(name, "-C") == 0 || strcmp(name, "--context") == 0) {
                    if (opts.parse_ulong_arg(value, &num) != 0) {
                        parse_error = 1;
                    } else {
                        opts.before = num;
                        opts.after = num;
                    }
                } else if (strcmp(name, "-m") == 0 || strcmp(name, "--max-count") == 0) {
                    if (opts.parse_ulong_arg(value, &num) != 0) {
                        parse_error = 1;
                    } else {
                        opts.max_count = num;
                        opts.max_count_set = 1;
                    }
                } else if (strcmp(name, "-t") == 0 || strcmp(name, "--type") == 0) {
                    if (!file_types.known(value)) {
                        fprintf(stderr, "bgrep: unknown type '%s'\n", value);
                        parse_error = 1;
                    } else if (opts.types.push(value) != 0) {
                        parse_error = 1;
                    }
                } else if (strcmp(name, "-T") == 0 || strcmp(name, "--type-not") == 0) {
                    if (!file_types.known(value)) {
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
