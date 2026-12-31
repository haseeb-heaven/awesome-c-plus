/* theos-reader - production desktop reader (Modern C+)
 * Memory-mapped text (plus Markdown/HTML/EPUB import), paged line + wrap
 * index, pagination, search, persisted bookmarks/highlights, library and
 * reading-position restore, persisted settings, and an SDL3 window that saves
 * its position/size. The macOS menu bar lives in theos_menu.m.
 *
 * Modern C+: the state lives in C+ classes with member functions and C++
 * style containers — Document (open text, line/chapter index, layout,
 * search, marks), Settings, Library, Reader (ties them together and owns the
 * reading-position and library bookkeeping), ReaderUi (window state and
 * event handling) and Cli (command-line options). The theos_* functions at
 * the bottom are thin C shims over those classes.
 */
#include <cplus/vector.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <strings.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <zlib.h>
#include "cplus/cplus.h"
#include "stdlib/string.hp"

#include "theos_core.h"
#include "stdlib/gfx_sdl3.hp"
#include "stdlib/input.hp"

#ifdef __APPLE__
#include "theos_menu.h"
#endif

#define THEOS_TOP_BAR 46
#define THEOS_BOTTOM_BAR 26
#define THEOS_MARGIN_X 28
#define THEOS_GUTTER 16
#define THEOS_LIB_MAX 500

/* ---------- stateless helpers ---------- */

static const char *errno_text(int e);

static void copy_str(char *dst, size_t cap, const char *src) {
    if (dst == NULL || cap == 0) return;
    if (src == NULL) src = "";
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void set_error(char *err, size_t cap, const char *msg) {
    copy_str(err, cap, msg);
}

static uint32_t trim_right_len(const char *s, uint32_t len) {
    const char *p = s;
    while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
    return len;
}

static uint32_t trim_left_len(const char *s, uint32_t len) {
    uint32_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) i++;
    return len - i;
}

static void sanitize_field(char *s, size_t cap) {
    size_t i;
    if (s == NULL) return;
    for (i = 0; i < cap && s[i] != '\0'; i++) {
        if (s[i] == '\t' || s[i] == '\n' || s[i] == '\r') s[i] = ' ';
    }
    (void)cap;
}

static const char *path_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static void strip_extension(char *s) {
    char *dot = strrchr(s, '.');
    if (dot != NULL && dot != s && strchr(dot, '/') == NULL) *dot = '\0';
}

static int str_ends_with_ci(const char *s, const char *suffix) {
    size_t ls = strlen(s);
    size_t lf = strlen(suffix);
    if (lf > ls) return 0;
    return strcasecmp(s + ls - lf, suffix) == 0;
}

static int mkdir_p(const char *path) {
    char tmp[1024];
    copy_str(tmp, sizeof(tmp), path);
    size_t len = strlen(tmp);
    if (len == 0 || len >= sizeof(tmp)) return 0;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return 0;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return 0;
    return 1;
}

static int atomic_write_file(const char *path, const char *data, size_t len) {
    char tmp[1200];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (f == NULL) return 0;
    size_t wr = len > 0 ? fwrite(data, 1, len, f) : 0;
    int ok = (fclose(f) == 0) && wr == len;
    if (!ok) {
        unlink(tmp);
        return 0;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

static void state_path(const char *dir, const char *name, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", dir, name);
}

static uint64_t fnv1a64(const char *s) {
    uint64_t h = 1469598103934665603ULL;
    while (*s != '\0') {
        h ^= (unsigned char)*s++;
        h *= 1099511628211ULL;
    }
    return h;
}

static void doc_key_for(const char *path, char out[24]) {
    uint64_t h = fnv1a64(path);
    snprintf(out, 24, "%016llx", (unsigned long long)h);
}

static void make_abs_path(const char *path, char *out, size_t cap) {
    char resolved[1024];
    if (realpath(path, resolved) != NULL) copy_str(out, cap, resolved);
    else copy_str(out, cap, path);
}

static int parse_int(const char *s, int *out) {
    if (s == NULL || s[0] == '\0') return 0;
    CPLUS_NULLABLE char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || (end != NULL && *end != '\0')) return 0;
    *out = (int)v;
    return 1;
}

/* ---------- text builder helpers over the C+ stdlib string ---------- */

static void sb_addn(string *s, const char *p, size_t n) {
    for (size_t i = 0; i < n; i++) s->push_back(p[i]);
}

/* Keep the first `keep` bytes of `s`, dropping the tail.  Rebuilds into a
 * fresh owned string (stdlib string has no in-place truncate). */
static void sb_truncate(string *s, size_t keep) {
    size_t n = s->size();
    if (keep >= n) return;
    string out = string("");
    for (size_t i = 0; i < keep; i++) out.push_back(s->at(i));
    s->copy_from(&out);
    out.drop();
}

static void sb_rtrim_spaces(string *s) {
    size_t l = s->size();
    while (l > 0 && s->at(l - 1) == ' ') l--;
    sb_truncate(s, l);
}

/* ---------- Settings ---------- */

class Settings {
public:
    int font_scale;
    int line_spacing;
    char theme[16];
    int page_mode;
    int wrap;
    int window_x;
    int window_y;
    int window_w;
    int window_h;
    int window_maximized;
    char last_document[1024];
    char state_dir[1024];
    int persist;

    Settings(void) {
        this->state_dir[0] = '\0';
        this->persist = 1;
        this->defaults();
    }

    void defaults(void) {
        this->font_scale = 2;
        this->line_spacing = 140;
        copy_str(this->theme, sizeof(this->theme), "light");
        this->page_mode = 0;
        this->wrap = 1;
        this->window_x = -1;
        this->window_y = -1;
        this->window_w = 1080;
        this->window_h = 720;
        this->window_maximized = 0;
        this->last_document[0] = '\0';
    }

    void load(void) {
        this->defaults();
        char path[1200];
        state_path(this->state_dir, "settings.ini", path, sizeof(path));
        FILE *f = fopen(path, "rb");
        if (f != NULL) {
            char line[1200];
            while (fgets(line, sizeof(line), f) != NULL) {
                size_t l = strlen(line);
                while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
                if (l == 0 || line[0] == '#') continue;
                char *eq = strchr(line, '=');
                if (eq == NULL) continue;
                *eq = '\0';
                const char *k = line;
                const char *v = eq + 1;
                int iv = 0;
                if (strcmp(k, "theme") == 0) {
                    if (strcmp(v, "light") == 0 || strcmp(v, "sepia") == 0 || strcmp(v, "dark") == 0 || strcmp(v, "night") == 0)
                        copy_str(this->theme, sizeof(this->theme), v);
                } else if (strcmp(k, "font_scale") == 0 && parse_int(v, &iv) && iv >= 1 && iv <= 3) this->font_scale = iv;
                else if (strcmp(k, "line_spacing") == 0 && parse_int(v, &iv) && iv >= 100 && iv <= 250) this->line_spacing = iv;
                else if (strcmp(k, "page_mode") == 0 && parse_int(v, &iv)) this->page_mode = iv ? 1 : 0;
                else if (strcmp(k, "wrap") == 0 && parse_int(v, &iv)) this->wrap = iv ? 1 : 0;
                else if (strcmp(k, "window_x") == 0 && parse_int(v, &iv)) this->window_x = iv;
                else if (strcmp(k, "window_y") == 0 && parse_int(v, &iv)) this->window_y = iv;
                else if (strcmp(k, "window_w") == 0 && parse_int(v, &iv) && iv >= 480 && iv <= 8000) this->window_w = iv;
                else if (strcmp(k, "window_h") == 0 && parse_int(v, &iv) && iv >= 320 && iv <= 6000) this->window_h = iv;
                else if (strcmp(k, "window_maximized") == 0 && parse_int(v, &iv)) this->window_maximized = iv ? 1 : 0;
                else if (strcmp(k, "last_document") == 0) copy_str(this->last_document, sizeof(this->last_document), v);
            }
            fclose(f);
        }
    }

    void save(void) {
        if (!this->persist) return;
        char path[1200];
        state_path(this->state_dir, "settings.ini", path, sizeof(path));
        mkdir_p(this->state_dir);
        char buf[4096];
        int n = snprintf(buf, sizeof(buf),
            "theme=%s\nfont_scale=%d\nline_spacing=%d\npage_mode=%d\nwrap=%d\n"
            "window_x=%d\nwindow_y=%d\nwindow_w=%d\nwindow_h=%d\nwindow_maximized=%d\nlast_document=%s\n",
            this->theme, this->font_scale, this->line_spacing, this->page_mode, this->wrap,
            this->window_x, this->window_y, this->window_w, this->window_h,
            this->window_maximized, this->last_document);
        if (n < 0) return;
        if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
        atomic_write_file(path, buf, (size_t)n);
    }

    void print(void) {
        printf("theme=%s\n", this->theme);
        printf("font_scale=%d\n", this->font_scale);
        printf("line_spacing=%d\n", this->line_spacing);
        printf("page_mode=%d\n", this->page_mode);
        printf("wrap=%d\n", this->wrap);
        printf("window_x=%d\n", this->window_x);
        printf("window_y=%d\n", this->window_y);
        printf("window_w=%d\n", this->window_w);
        printf("window_h=%d\n", this->window_h);
        printf("window_maximized=%d\n", this->window_maximized);
        printf("last_document=%s\n", this->last_document);
    }

    CPLUS_NULLABLE const char *get(const char *key) {
        if (key == NULL) return NULL;
        if (strcmp(key, "theme") == 0) return this->theme;
        if (strcmp(key, "last_document") == 0) return this->last_document;
        static char num[32];
        if (strcmp(key, "font_scale") == 0) { snprintf(num, sizeof(num), "%d", this->font_scale); return num; }
        if (strcmp(key, "line_spacing") == 0) { snprintf(num, sizeof(num), "%d", this->line_spacing); return num; }
        if (strcmp(key, "page_mode") == 0) { snprintf(num, sizeof(num), "%d", this->page_mode); return num; }
        if (strcmp(key, "wrap") == 0) { snprintf(num, sizeof(num), "%d", this->wrap); return num; }
        if (strcmp(key, "window_x") == 0) { snprintf(num, sizeof(num), "%d", this->window_x); return num; }
        if (strcmp(key, "window_y") == 0) { snprintf(num, sizeof(num), "%d", this->window_y); return num; }
        if (strcmp(key, "window_w") == 0) { snprintf(num, sizeof(num), "%d", this->window_w); return num; }
        if (strcmp(key, "window_h") == 0) { snprintf(num, sizeof(num), "%d", this->window_h); return num; }
        if (strcmp(key, "window_maximized") == 0) { snprintf(num, sizeof(num), "%d", this->window_maximized); return num; }
        return NULL;
    }

    int set(const char *key, const char *value, char *err, size_t errcap) {
        int iv = 0;
        if (key == NULL || value == NULL) {
            set_error(err, errcap, "missing key or value");
            return 0;
        }
        if (strcmp(key, "theme") == 0) {
            if (strcmp(value, "light") != 0 && strcmp(value, "sepia") != 0 && strcmp(value, "dark") != 0 && strcmp(value, "night") != 0) {
                set_error(err, errcap, "theme must be light, sepia, dark or night");
                return 0;
            }
            copy_str(this->theme, sizeof(this->theme), value);
        } else if (strcmp(key, "font_scale") == 0) {
            if (!parse_int(value, &iv) || iv < 1 || iv > 3) { set_error(err, errcap, "font_scale must be 1..3"); return 0; }
            this->font_scale = iv;
        } else if (strcmp(key, "line_spacing") == 0) {
            if (!parse_int(value, &iv) || iv < 100 || iv > 250) { set_error(err, errcap, "line_spacing must be 100..250"); return 0; }
            this->line_spacing = iv;
        } else if (strcmp(key, "page_mode") == 0) {
            if (!parse_int(value, &iv) || (iv != 0 && iv != 1)) { set_error(err, errcap, "page_mode must be 0 or 1"); return 0; }
            this->page_mode = iv;
        } else if (strcmp(key, "wrap") == 0) {
            if (!parse_int(value, &iv) || (iv != 0 && iv != 1)) { set_error(err, errcap, "wrap must be 0 or 1"); return 0; }
            this->wrap = iv;
        } else if (strcmp(key, "window_x") == 0) {
            if (!parse_int(value, &iv) || iv < -1 || iv > 20000) { set_error(err, errcap, "window_x out of range"); return 0; }
            this->window_x = iv;
        } else if (strcmp(key, "window_y") == 0) {
            if (!parse_int(value, &iv) || iv < -1 || iv > 20000) { set_error(err, errcap, "window_y out of range"); return 0; }
            this->window_y = iv;
        } else if (strcmp(key, "window_w") == 0) {
            if (!parse_int(value, &iv) || iv < 480 || iv > 8000) { set_error(err, errcap, "window_w must be 480..8000"); return 0; }
            this->window_w = iv;
        } else if (strcmp(key, "window_h") == 0) {
            if (!parse_int(value, &iv) || iv < 320 || iv > 6000) { set_error(err, errcap, "window_h must be 320..6000"); return 0; }
            this->window_h = iv;
        } else if (strcmp(key, "window_maximized") == 0) {
            if (!parse_int(value, &iv) || (iv != 0 && iv != 1)) { set_error(err, errcap, "window_maximized must be 0 or 1"); return 0; }
            this->window_maximized = iv;
        } else if (strcmp(key, "last_document") == 0) {
            copy_str(this->last_document, sizeof(this->last_document), value);
        } else {
            set_error(err, errcap, "unknown setting");
            return 0;
        }
        this->save();
        return 1;
    }
};

/* ---------- Library ---------- */

/* library entries, ordered most-recent-first */
class LibEntry {
public:
    char path[1024];
    char title[256];
    char format[16];
    long long bytes;
    uint32_t lines;
    int line;
    int row_off;
    double percent;
    long long last_opened;
    long long seq;
};

class Library {
public:
    LibEntry entries[THEOS_LIB_MAX];
    int count;
    long long seq;
    char state_dir[1024];
    int persist;

    Library(void) {
        this->count = 0;
        this->seq = 0;
        this->state_dir[0] = '\0';
        this->persist = 1;
    }

    void sort_recent(void) {
        for (int i = 1; i < this->count; i++) {
            LibEntry tmp = this->entries[i];
            int j = i - 1;
            while (j >= 0) {
                LibEntry *prev = &this->entries[j];
                int cmp = 0;
                if (prev->seq > tmp.seq) cmp = -1;
                else if (prev->seq < tmp.seq) cmp = 1;
                else cmp = strcmp(prev->path, tmp.path);
                if (cmp <= 0) break;
                this->entries[j + 1] = this->entries[j];
                j--;
            }
            this->entries[j + 1] = tmp;
        }
    }

    int find_index(const char *abs_path) {
        for (int i = 0; i < this->count; i++) {
            if (strcmp(this->entries[i].path, abs_path) == 0) return i;
        }
        return -1;
    }

    void reload(void) {
        this->count = 0;
        this->seq = 0;
        char path[1200];
        state_path(this->state_dir, "library.tsv", path, sizeof(path));
        FILE *f = fopen(path, "rb");
        if (f == NULL) return;
        char line[2400];
        while (fgets(line, sizeof(line), f) != NULL) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (l == 0 || line[0] == '#') continue;
            char *fields[11];
            int nf = 0;
            char *p = line;
            fields[nf++] = p;
            while (nf < 11) {
                char *tab = strchr(p, '\t');
                if (tab == NULL) break;
                *tab = '\0';
                p = tab + 1;
                fields[nf++] = p;
            }
            if (nf < 10) continue;
            if (this->count >= THEOS_LIB_MAX) break;
            LibEntry *e = &this->entries[this->count];
            memset(e, 0, sizeof(*e));
            copy_str(e->path, sizeof(e->path), fields[0]);
            copy_str(e->title, sizeof(e->title), fields[1]);
            copy_str(e->format, sizeof(e->format), fields[2]);
            e->bytes = atoll(fields[3]);
            e->lines = (uint32_t)strtoul(fields[4], NULL, 10);
            e->line = atoi(fields[5]);
            e->row_off = atoi(fields[6]);
            e->percent = atof(fields[7]);
            e->last_opened = atoll(fields[8]);
            e->seq = atoll(fields[9]);
            if (e->seq > this->seq) this->seq = e->seq;
            this->count++;
        }
        fclose(f);
        if (this->count > 1) this->sort_recent();
    }

    void save(void) {
        if (!this->persist) return;
        char path[1200];
        state_path(this->state_dir, "library.tsv", path, sizeof(path));
        mkdir_p(this->state_dir);
        string b = string("");
        for (int i = 0; i < this->count; i++) {
            LibEntry *e = &this->entries[i];
            char row[2200];
            snprintf(row, sizeof(row), "%s\t%s\t%s\t%lld\t%u\t%d\t%d\t%.2f\t%lld\t%lld\n",
                     e->path, e->title, e->format, e->bytes, e->lines, e->line, e->row_off,
                     e->percent, e->last_opened, e->seq);
            b.append(row);
        }
        atomic_write_file(path, b.c_str(), b.size());
        b.drop();
    }

    void print(int recent_only, int limit) {
        int shown = 0;
        for (int i = 0; i < this->count; i++) {
            LibEntry *e = &this->entries[i];
            if (limit > 0 && shown >= limit) break;
            if (recent_only) {
                printf("%s\n", e->path);
            } else {
                int exists = access(e->path, R_OK) == 0;
                printf("%s\t%s\t%.1f\t%lld\t%s", e->path, e->format, e->percent, e->last_opened, e->title);
                if (!exists) printf("\tmissing");
                printf("\n");
            }
            shown++;
        }
    }

    const char *path_at(int i) {
        if (i < 0 || i >= this->count) return "";
        return this->entries[i].path;
    }

    const char *title_at(int i) {
        if (i < 0 || i >= this->count) return "";
        return this->entries[i].title;
    }

    const char *format_at(int i) {
        if (i < 0 || i >= this->count) return "";
        return this->entries[i].format;
    }

    double percent_at(int i) {
        if (i < 0 || i >= this->count) return 0.0;
        return this->entries[i].percent;
    }

    int exists_at(int i) {
        if (i < 0 || i >= this->count) return 0;
        return access(this->entries[i].path, R_OK) == 0;
    }

    int remove_entry(const char *path) {
        char abs_path[1024];
        make_abs_path(path, abs_path, sizeof(abs_path));
        for (int i = 0; i < this->count; i++) {
            if (strcmp(this->entries[i].path, abs_path) == 0 || strcmp(this->entries[i].path, path) == 0) {
                for (int j = i; j + 1 < this->count; j++) this->entries[j] = this->entries[j + 1];
                this->count--;
                this->save();
                return 1;
            }
        }
        return 0;
    }
};

/* ---------- document loaders (stateless helpers) ---------- */

static const char *errno_text(int e) {
    if (e == ENOENT) return "file not found";
    if (e == EACCES || e == EPERM) return "permission denied (file is locked or unreadable)";
    if (e == EISDIR) return "is a directory";
    if (e == ENOTDIR) return "not a regular file";
    if (e == EMFILE || e == ENFILE) return "too many open files";
    return strerror(e);
}

/* Read a whole file into a fresh byte buffer (caller owns it). */
static CPLUS_NULLABLE unsigned char *read_whole_file(const char *path, size_t *out_len, char *err, size_t errcap) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        set_error(err, errcap, errno_text(errno));
        return NULL;
    }
    CPLUS_NULLABLE unsigned char *buf = NULL;
    int fail = 0;
    const char *msg = "";
    if (fseek(f, 0, SEEK_END) != 0) {
        fail = 1;
        msg = "cannot seek file";
    } else {
        long sz = ftell(f);
        if (sz <= 0) {
            fail = 1;
            msg = "file is empty";
        } else if ((size_t)sz > THEOS_MAX_DOC_BYTES) {
            fail = 1;
            msg = "file too large";
        } else if (fseek(f, 0, SEEK_SET) != 0) {
            fail = 1;
            msg = "cannot seek file";
        } else {
            buf = (unsigned char *)malloc((size_t)sz + 1);
            if (buf == NULL) {
                fail = 1;
                msg = "out of memory";
            } else {
                size_t rd = fread(buf, 1, (size_t)sz, f);
                if (rd == 0) {
                    unsigned char *dead = buf;
                    buf = NULL;
                    free(dead);
                    fail = 1;
                    msg = "file is empty";
                } else if (buf != NULL) {
                    buf[rd] = 0;
                    *out_len = rd;
                }
            }
        }
    }
    fclose(f);
    if (fail) set_error(err, errcap, msg);
    return buf;
}

/* returns 1 binary, 2 known non-text container (PDF/ZIP/other), 0 text */
static int sniff_binary(const unsigned char *b, size_t n) {
    if (n >= 5 && memcmp(b, "%PDF-", 5) == 0) return 2;
    if (n >= 4 && b[0] == 'P' && b[1] == 'K' && b[2] == 3 && b[3] == 4) return 2;
    size_t limit = n < 4096 ? n : 4096;
    size_t bad = 0;
    for (size_t i = 0; i < limit; i++) {
        unsigned char c = b[i];
        if (c == 0) return 1;
        if (c < 9 || (c > 13 && c < 32 && c != 27 && c != 12)) bad++;
        if (c == 127) bad++;
    }
    if (limit > 0 && bad * 10 > limit) return 1;
    return 0;
}

static void utf16_to_utf8(const unsigned char *b, size_t n, int little, string *out) {
    size_t units = (n >= 2 ? n - 2 : 0) / 2;
    for (size_t i = 0; i < units; i++) {
        size_t pos = 2 + i * 2;
        uint32_t u = little ? (uint32_t)(b[pos] | (b[pos + 1] << 8)) : (uint32_t)((b[pos] << 8) | b[pos + 1]);
        if (u >= 0xD800u && u <= 0xDBFFu && i + 1 < units) {
            size_t pos2 = pos + 2;
            uint32_t v = little ? (uint32_t)(b[pos2] | (b[pos2 + 1] << 8)) : (uint32_t)((b[pos2] << 8) | b[pos2 + 1]);
            if (v >= 0xDC00u && v <= 0xDFFFu) {
                u = 0x10000u + ((u - 0xD800u) << 10) + (v - 0xDC00u);
                i++;
            }
        }
        if (u < 0x80u) out->push_back((char)u);
        else if (u < 0x800u) {
            out->push_back((char)(0xC0u | (u >> 6)));
            out->push_back((char)(0x80u | (u & 0x3Fu)));
        } else if (u < 0x10000u) {
            out->push_back((char)(0xE0u | (u >> 12)));
            out->push_back((char)(0x80u | ((u >> 6) & 0x3Fu)));
            out->push_back((char)(0x80u | (u & 0x3Fu)));
        } else {
            out->push_back((char)(0xF0u | (u >> 18)));
            out->push_back((char)(0x80u | ((u >> 12) & 0x3Fu)));
            out->push_back((char)(0x80u | ((u >> 6) & 0x3Fu)));
            out->push_back((char)(0x80u | (u & 0x3Fu)));
        }
    }
}

static int needs_normalize(const unsigned char *b, size_t n) {
    for (size_t i = 0; i + 1 < n; i++) {
        if (b[i] == '\r' && b[i + 1] != '\n') return 1;
    }
    if (n > 0 && b[n - 1] == '\r') return 1;
    return 0;
}

static void normalize_newlines(const unsigned char *b, size_t n, string *out) {
    for (size_t i = 0; i < n; i++) {
        if (b[i] == '\r') {
            out->push_back('\n');
            if (i + 1 < n && b[i + 1] == '\n') i++;
        } else {
            out->push_back((char)b[i]);
        }
    }
}

static const char *detect_format_ext(const char *path) {
    if (str_ends_with_ci(path, ".md") || str_ends_with_ci(path, ".markdown") || str_ends_with_ci(path, ".mdown") || str_ends_with_ci(path, ".mkd")) return "markdown";
    if (str_ends_with_ci(path, ".html") || str_ends_with_ci(path, ".htm") || str_ends_with_ci(path, ".xhtml")) return "html";
    if (str_ends_with_ci(path, ".epub")) return "epub";
    return "text";
}

static int unsupported_doc_ext(const char *path) {
    return str_ends_with_ci(path, ".pdf") || str_ends_with_ci(path, ".doc") || str_ends_with_ci(path, ".docx") ||
           str_ends_with_ci(path, ".mobi") || str_ends_with_ci(path, ".azw") || str_ends_with_ci(path, ".azw3") ||
           str_ends_with_ci(path, ".djvu") || str_ends_with_ci(path, ".rtf");
}

/* ---------- HTML -> text ---------- */

static void sb_html_char(string *b, const char *utf8, size_t n, int *pending_space, int *line_start) {
    for (size_t i = 0; i < n; i++) {
        char c = utf8[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            *pending_space = 1;
            continue;
        }
        size_t bl = b->size();
        if (*pending_space && !*line_start && bl > 0 && b->at(bl - 1) != '\n') b->push_back(' ');
        *pending_space = 0;
        *line_start = 0;
        b->push_back(c);
    }
}

static void sb_html_nl(string *b, int blank, int *pending_space, int *line_start) {
    *pending_space = 0;
    if (b->size() == 0) return;
    sb_rtrim_spaces(b);
    size_t bl = b->size();
    if (bl == 0) return;
    if (b->at(bl - 1) != '\n') b->push_back('\n');
    bl = b->size();
    if (blank && (bl < 2 || b->at(bl - 2) != '\n')) b->push_back('\n');
    *line_start = 1;
}

static int html_entity(const char *s, size_t avail, size_t *consumed, char *out, size_t *out_len) {
    /* s points after '&'; find ';' within 12 chars */
    size_t semi = 0;
    while (semi < avail && semi < 12 && s[semi] != ';' && s[semi] != '<' && s[semi] != ' ') semi++;
    if (semi >= avail || semi >= 12 || s[semi] != ';') return 0;
    char name[16];
    memcpy(name, s, semi);
    name[semi] = '\0';
    *consumed = semi + 1;
    uint32_t cp = 0;
    if (strcmp(name, "amp") == 0) cp = '&';
    else if (strcmp(name, "lt") == 0) cp = '<';
    else if (strcmp(name, "gt") == 0) cp = '>';
    else if (strcmp(name, "quot") == 0) cp = '"';
    else if (strcmp(name, "apos") == 0) cp = '\'';
    else if (strcmp(name, "nbsp") == 0) cp = ' ';
    else if (strcmp(name, "mdash") == 0) cp = '-';
    else if (strcmp(name, "ndash") == 0) cp = '-';
    else if (strcmp(name, "hellip") == 0) cp = '.';
    else if (strcmp(name, "rsquo") == 0 || strcmp(name, "lsquo") == 0) cp = '\'';
    else if (strcmp(name, "ldquo") == 0 || strcmp(name, "rdquo") == 0) cp = '"';
    else if (name[0] == '#') {
        if (name[1] == 'x' || name[1] == 'X') cp = (uint32_t)strtoul(name + 2, NULL, 16);
        else cp = (uint32_t)strtoul(name + 1, NULL, 10);
    } else {
        return 0;
    }
    size_t o = 0;
    if (cp < 0x80u) out[o++] = (char)cp;
    else if (cp < 0x800u) {
        out[o++] = (char)(0xC0u | (cp >> 6));
        out[o++] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp < 0x10000u) {
        out[o++] = (char)(0xE0u | (cp >> 12));
        out[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[o++] = (char)(0x80u | (cp & 0x3Fu));
    } else {
        out[o++] = (char)(0xF0u | (cp >> 18));
        out[o++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[o++] = (char)(0x80u | (cp & 0x3Fu));
    }
    *out_len = o;
    return 1;
}

static int html_is_block_tag(const char *name) {
    static const char *blocks[] = {"p", "div", "blockquote", "section", "article", "header", "footer", "pre",
                                   "table", "ul", "ol", "figure", "hr", "main", "nav", "aside", "dt", "dd",
                                   "figcaption", "address", "details", "summary", NULL};
    for (int i = 0; blocks[i] != NULL; i++) {
        if (strcmp(name, blocks[i]) == 0) return 1;
    }
    return 0;
}

/* Convert an HTML document into plain text in `out`; extracts <title>. */
static int html_to_text(const char *src, size_t len, char *title_out, size_t title_cap, string *out, int *has_heading) {
    string *b = out;
    if (b->size() != 0) b->clear();
    int pending_space = 0;
    int line_start = 1;
    size_t i = 0;
    if (title_out != NULL && title_cap > 0) title_out[0] = '\0';
    if (has_heading != NULL) *has_heading = 0;
    /* extract <title> wherever it appears (usually inside <head>) */
    if (title_out != NULL && title_cap > 0) {
        for (size_t k = 0; k + 7 <= len; k++) {
            if (strncasecmp(src + k, "<title", 6) == 0 && (src[k + 6] == '>' || src[k + 6] == ' ')) {
                const char *gt = strchr(src + k, '>');
                if (gt == NULL) break;
                const char *body = gt + 1;
                CPLUS_NULLABLE const char *cl = NULL;
                for (size_t m = (size_t)(body - src); m + 8 <= len; m++) {
                    if (strncasecmp(src + m, "</title", 7) == 0) { cl = src + m; break; }
                }
                if (cl == NULL) break;
                size_t o = 0;
                for (const char *q = body; q < cl && o + 1 < title_cap; q++) {
                    char ch = *q;
                    if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
                    if (ch == ' ' && o > 0 && title_out[o - 1] == ' ') continue;
                    title_out[o++] = ch;
                }
                while (o > 0 && title_out[o - 1] == ' ') o--;
                title_out[o] = '\0';
                break;
            }
        }
    }
    while (i < len) {
        char c = src[i];
        if (c == '<') {
            if (i + 3 < len && src[i + 1] == '!' && src[i + 2] == '-' && src[i + 3] == '-') {
                const char *end = strstr(src + i + 4, "-->");
                if (end == NULL) break;
                i = (size_t)(end - src) + 3;
                continue;
            }
            if (i + 1 < len && (src[i + 1] == '!' || src[i + 1] == '?')) {
                const char *gt = strchr(src + i + 2, '>');
                if (gt == NULL) break;
                i = (size_t)(gt - src) + 1;
                continue;
            }
            size_t j = i + 1;
            int closing = 0;
            if (j < len && src[j] == '/') {
                closing = 1;
                j++;
            }
            char name[24];
            size_t nl = 0;
            while (j < len && ((src[j] >= 'a' && src[j] <= 'z') || (src[j] >= 'A' && src[j] <= 'Z') || (src[j] >= '0' && src[j] <= '9'))) {
                if (nl < sizeof(name) - 1) name[nl++] = (char)tolower((unsigned char)src[j]);
                j++;
            }
            name[nl] = '\0';
            int quote = 0;
            while (j < len) {
                char q = src[j];
                if (quote != 0) {
                    if (q == quote) quote = 0;
                } else if (q == '"' || q == '\'') {
                    quote = q;
                } else if (q == '>') {
                    break;
                }
                j++;
            }
            if (j >= len) break;
            int self_close = (j > i + 1 && src[j - 1] == '/');
            i = j + 1;
            if (nl == 0) continue;
            if (strcmp(name, "script") == 0 || strcmp(name, "style") == 0 || strcmp(name, "head") == 0) {
                char close_tag[32];
                snprintf(close_tag, sizeof(close_tag), "</%s", name);
                if (!closing) {
                    CPLUS_NULLABLE const char *end = NULL;
                    size_t k = i;
                    while (k + strlen(close_tag) <= len) {
                        if (strncasecmp(src + k, close_tag, strlen(close_tag)) == 0) {
                            end = src + k;
                            break;
                        }
                        k++;
                    }
                    if (end == NULL) break;
                    const char *gt = strchr(end, '>');
                    i = gt != NULL ? (size_t)(gt - src) + 1 : len;
                    continue;
                }
                continue;
            }
            if (strcmp(name, "title") == 0) {
                if (!closing && title_out != NULL && title_cap > 0) {
                    CPLUS_NULLABLE const char *end = NULL;
                    for (size_t k = i; k + 7 <= len; k++) {
                        if (strncasecmp(src + k, "</title", 7) == 0) {
                            end = src + k;
                            break;
                        }
                    }
                    if (end != NULL) {
                        size_t tl = (size_t)(end - (src + i));
                        size_t o = 0;
                        for (size_t k = 0; k < tl && o + 1 < title_cap; k++) {
                            char ch = src[i + k];
                            if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
                            title_out[o++] = ch;
                        }
                        title_out[o] = '\0';
                        while (o > 0 && title_out[o - 1] == ' ') title_out[--o] = '\0';
                    }
                }
                continue;
            }
            if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && name[2] == '\0') {
                int lvl = name[1] - '0';
                if (!closing) {
                    sb_html_nl(b, 1, &pending_space, &line_start);
                    for (int k = 0; k < lvl; k++) b->push_back('#');
                    b->push_back(' ');
                    line_start = 0;
                    pending_space = 0;
                    if (has_heading != NULL) *has_heading = 1;
                } else {
                    sb_html_nl(b, 0, &pending_space, &line_start);
                }
                continue;
            }
            if (strcmp(name, "br") == 0) {
                sb_html_nl(b, 0, &pending_space, &line_start);
                continue;
            }
            if (strcmp(name, "li") == 0) {
                if (!closing) {
                    sb_html_nl(b, 0, &pending_space, &line_start);
                    size_t bl = b->size();
                    if (bl > 0 && b->at(bl - 1) == '\n') {
                        b->append("- ");
                        line_start = 0;
                    }
                } else {
                    sb_html_nl(b, 0, &pending_space, &line_start);
                }
                continue;
            }
            if (strcmp(name, "tr") == 0) {
                sb_html_nl(b, 0, &pending_space, &line_start);
                continue;
            }
            if (strcmp(name, "td") == 0 || strcmp(name, "th") == 0) {
                if (closing) {
                    b->push_back(' ');
                    pending_space = 0;
                }
                continue;
            }
            if (html_is_block_tag(name)) {
                sb_html_nl(b, 1, &pending_space, &line_start);
                continue;
            }
            continue;
        }
        if (c == '&') {
            char dec[8];
            size_t consumed = 0;
            size_t dl = 0;
            if (html_entity(src + i + 1, len - i - 1, &consumed, dec, &dl)) {
                sb_html_char(b, dec, dl, &pending_space, &line_start);
                i += 1 + consumed;
                continue;
            }
            sb_html_char(b, "&", 1, &pending_space, &line_start);
            i++;
            continue;
        }
        sb_html_char(b, &c, 1, &pending_space, &line_start);
        i++;
    }
    /* trim trailing whitespace/newlines */
    size_t bl = b->size();
    while (bl > 0 && (b->at(bl - 1) == '\n' || b->at(bl - 1) == ' ' || b->at(bl - 1) == '\r')) bl--;
    sb_truncate(b, bl);
    return 1;
}

/* ---------- EPUB (ZIP container) ---------- */

static uint16_t zip_rd16(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t zip_rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int zip_find_eocd(const unsigned char *z, size_t n, size_t *cd_off, size_t *cd_size, uint32_t *count) {
    if (n < 22) return 0;
    size_t min = n > 65557 ? n - 65557 : 0;
    for (size_t i = n - 22; ; i--) {
        if (z[i] == 0x50 && z[i + 1] == 0x4b && z[i + 2] == 0x05 && z[i + 3] == 0x06) {
            uint32_t cnt = zip_rd16(z + i + 10);
            uint32_t cds = zip_rd32(z + i + 12);
            uint32_t cdo = zip_rd32(z + i + 16);
            if (cdo == 0xFFFFFFFFu || cds == 0xFFFFFFFFu) return -1; /* ZIP64 not supported */
            if ((size_t)cdo + (size_t)cds <= n) {
                *cd_off = cdo;
                *cd_size = cds;
                *count = cnt;
                return 1;
            }
        }
        if (i == min) break;
    }
    return 0;
}

static int zip_inflate_raw(const unsigned char *in, size_t in_len, size_t out_size, unsigned char **out, size_t *out_len) {
    size_t cap = out_size + 16;
    if (cap < 1024) cap = 1024;
    unsigned char *buf = (unsigned char *)malloc(cap);
    if (buf == NULL) return 0;
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        free(buf);
        return 0;
    }
    zs.next_in = (Bytef *)in;
    zs.avail_in = (uInt)in_len;
    size_t total = 0;
    int rc = Z_OK;
    while (rc == Z_OK) {
        if (total == cap) {
            cap *= 2;
            unsigned char *nb = (unsigned char *)realloc(buf, cap);
            if (nb == NULL) {
                inflateEnd(&zs);
                free(buf);
                return 0;
            }
            buf = nb;
        }
        zs.next_out = buf + total;
        zs.avail_out = (uInt)(cap - total);
        rc = inflate(&zs, Z_NO_FLUSH);
        total = cap - zs.avail_out;
        if (rc == Z_BUF_ERROR && zs.avail_out == 0) rc = Z_OK;
        if (zs.avail_in == 0 && rc == Z_OK) break;
    }
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) {
        /* some streams finish with Z_OK + no input left */
        if (!(rc == Z_OK && total > 0)) {
            free(buf);
            return 0;
        }
    }
    buf[total < cap ? total : cap - 1] = 0;
    *out = buf;
    *out_len = total;
    return 1;
}

static CPLUS_NULLABLE unsigned char *zip_extract(const unsigned char *z, size_t n, const char *want, size_t *out_len) {
    size_t cd_off = 0, cd_size = 0;
    uint32_t count = 0;
    if (zip_find_eocd(z, n, &cd_off, &cd_size, &count) != 1) return NULL;
    size_t pos = cd_off;
    size_t end = cd_off + cd_size;
    for (uint32_t i = 0; i < count && pos + 46 <= end; i++) {
        if (!(z[pos] == 0x50 && z[pos + 1] == 0x4b && z[pos + 2] == 0x01 && z[pos + 3] == 0x02)) break;
        uint16_t method = zip_rd16(z + pos + 10);
        uint32_t comp_size = zip_rd32(z + pos + 20);
        uint32_t uncomp_size = zip_rd32(z + pos + 24);
        uint16_t name_len = zip_rd16(z + pos + 28);
        uint16_t extra_len = zip_rd16(z + pos + 30);
        uint16_t comment_len = zip_rd16(z + pos + 32);
        uint32_t local_off = zip_rd32(z + pos + 42);
        if (pos + 46 + name_len > end) break;
        const char *name = (const char *)(z + pos + 46);
        if (name_len == strlen(want) && memcmp(name, want, name_len) == 0) {
            if ((size_t)local_off + 30 > n) return NULL;
            if (!(z[local_off] == 0x50 && z[local_off + 1] == 0x4b && z[local_off + 2] == 0x03 && z[local_off + 3] == 0x04)) return NULL;
            uint16_t lname = zip_rd16(z + local_off + 26);
            uint16_t lextra = zip_rd16(z + local_off + 28);
            size_t data_off = (size_t)local_off + 30 + lname + lextra;
            if (data_off + comp_size > n) return NULL;
            if (uncomp_size > THEOS_MAX_DOC_BYTES) return NULL;
            if (method == 0) {
                unsigned char *buf = (unsigned char *)malloc(comp_size + 1);
                if (buf == NULL) return NULL;
                memcpy(buf, z + data_off, comp_size);
                buf[comp_size] = 0;
                *out_len = comp_size;
                return buf;
            }
            if (method == 8) {
                CPLUS_NULLABLE unsigned char *buf = NULL;
                size_t bl = 0;
                if (!zip_inflate_raw(z + data_off, comp_size, uncomp_size, &buf, &bl)) return NULL;
                *out_len = bl;
                return buf;
            }
            return NULL;
        }
        pos += 46 + name_len + extra_len + comment_len;
    }
    return NULL;
}

#define EPUB_MAX_ITEMS 2048

static int epub_attr(const char *tag, size_t tag_len, const char *attr, char *out, size_t cap) {
    char pat[40];
    snprintf(pat, sizeof(pat), "%s=", attr);
    size_t pl = strlen(pat);
    for (size_t i = 0; i + pl < tag_len; i++) {
        if ((i == 0 || tag[i - 1] == ' ' || tag[i - 1] == '\t' || tag[i - 1] == '\n' || tag[i - 1] == '\r') &&
            strncmp(tag + i, pat, pl) == 0) {
            size_t j = i + pl;
            while (j < tag_len && (tag[j] == ' ' || tag[j] == '\t')) j++;
            if (j >= tag_len) return 0;
            char q = tag[j];
            if (q != '"' && q != '\'') return 0;
            j++;
            size_t o = 0;
            while (j < tag_len && tag[j] != q && o + 1 < cap) out[o++] = tag[j++];
            out[o] = '\0';
            return 1;
        }
    }
    return 0;
}

static void epub_resolve(const char *opf_path, const char *href, char *out, size_t cap) {
    char base[512];
    copy_str(base, sizeof(base), opf_path);
    char *slash = strrchr(base, '/');
    if (slash != NULL) *(slash + 1) = '\0';
    else base[0] = '\0';
    char combined[1024];
    if (href[0] == '/') {
        copy_str(combined, sizeof(combined), href + 1);
    } else {
        snprintf(combined, sizeof(combined), "%s%s", base, href);
    }
    char *parts[64];
    int np = 0;
    char work[1024];
    copy_str(work, sizeof(work), combined);
    char *p = work;
    while (*p != '\0') {
        char *seg = p;
        while (*p != '\0' && *p != '/') p++;
        if (*p == '/') *p++ = '\0';
        if (seg[0] == '\0' || strcmp(seg, ".") == 0) continue;
        if (strcmp(seg, "..") == 0) {
            if (np > 0) np--;
            continue;
        }
        if (np < 64) parts[np++] = seg;
    }
    out[0] = '\0';
    size_t o = 0;
    for (int i = 0; i < np; i++) {
        size_t sl = strlen(parts[i]);
        if (o + sl + 2 >= cap) break;
        if (o > 0) out[o++] = '/';
        memcpy(out + o, parts[i], sl);
        o += sl;
        out[o] = '\0';
    }
}

static CPLUS_NULLABLE char *find_sub(const char *hay, size_t hay_len, const char *needle, size_t needle_len) {
    if (needle_len == 0 || needle_len > hay_len) return NULL;
    for (size_t i = 0; i + needle_len <= hay_len; i++) {
        if (memcmp(hay + i, needle, needle_len) == 0) return (char *)(hay + i);
    }
    return NULL;
}

/* ---------- wrap + heading helpers ---------- */

static int wrap_chunk(const char *p, uint32_t len, int cols, uint32_t start, uint32_t *chunk_len, uint32_t *next_start) {
    if (cols <= 0) {
        if (start > 0) return 0;
        *chunk_len = len;
        *next_start = len;
        return 1;
    }
    if (start >= len) return 0;
    uint32_t remain = len - start;
    if ((int)remain <= cols) {
        uint32_t cl = remain;
        while (cl > 0 && (p[start + cl - 1] == ' ' || p[start + cl - 1] == '\t')) cl--;
        *chunk_len = cl;
        *next_start = len;
        return 1;
    }
    uint32_t take = (uint32_t)cols;
    uint32_t brk = 0;
    for (uint32_t i = take; i > 0; i--) {
        if (p[start + i - 1] == ' ' || p[start + i - 1] == '\t') { brk = i; break; }
    }
    uint32_t end;
    uint32_t next;
    if (brk > 0) {
        end = start + brk;
        next = start + brk;
        while (next < len && (p[next] == ' ' || p[next] == '\t')) next++;
    } else {
        end = start + take;
        next = start + take;
    }
    while (end > start && (p[end - 1] == ' ' || p[end - 1] == '\t')) end--;
    *chunk_len = end - start;
    *next_start = next;
    return 1;
}

static uint32_t count_rows_line(const char *p, uint32_t len, int cols) {
    if (cols <= 0) return 1;
    uint32_t rows = 0;
    uint32_t start = 0;
    uint32_t cl = 0, ns = 0;
    while (wrap_chunk(p, len, cols, start, &cl, &ns)) {
        rows++;
        if (ns <= start) break;
        start = ns;
        if (rows > 1000000u) break;
    }
    return rows > 0 ? rows : 1;
}

static int theos_is_heading(const char *line, uint32_t len, uint32_t *prefix_len, int *level) {
    const char *l = line;
    if (len >= 2 && l[0] == '#') {
        uint32_t n = 0;
        while (n < len && l[n] == '#') n++;
        if (n >= 1 && n <= 6 && n < len && l[n] == ' ') {
            *prefix_len = n;
            *level = (int)n;
            return 1;
        }
    }
    if (len >= 9 && strncasecmp(l, "Chapter ", 8) == 0) {
        char c = l[8];
        if (c >= '0' && c <= '9') {
            *prefix_len = 0;
            *level = 1;
            return 1;
        }
    }
    return 0;
}

/* ---------- Document: one open document (text + index + layout + marks) ---------- */

class Document {
public:
    const char *data;
    size_t size;
    int fd;
    int owns_data;
    string owned;
    std::vector<int> line_off;
    std::vector<int> line_len;
    std::vector<int> chap_line;
    std::vector<int> chap_off;
    std::vector<int> chap_len;
    std::vector<int> chap_level;
    TheosRow rows[256];
    int row_count;
    std::vector<int> matches;
    int match_index;
    std::vector<int> row_cum;
    int wrap_cols;
    uint32_t total_rows;
    std::vector<int> bookmarks;
    std::vector<int> hl_line;
    std::vector<int> hl_color;
    int cur_line;
    int cur_row_off;
    int highlight_line;
    char query[256];
    char path[1024];
    char title[256];
    char format[16];
    char doc_key[24];
    char error[256];
    char state_dir[1024];
    int persist;
    char epub_ids[EPUB_MAX_ITEMS][64];
    char epub_hrefs[EPUB_MAX_ITEMS][512];
    int epub_nitems;

    Document(void) {
        this->owned = string("");
        this->data = NULL;
        this->size = 0;
        this->fd = -1;
        this->owns_data = 0;
        this->row_count = 0;
        this->match_index = 0;
        this->wrap_cols = 0;
        this->total_rows = 0;
        this->cur_line = 0;
        this->cur_row_off = 0;
        this->highlight_line = -1;
        this->query[0] = '\0';
        this->path[0] = '\0';
        this->title[0] = '\0';
        this->format[0] = '\0';
        this->doc_key[0] = '\0';
        this->error[0] = '\0';
        this->state_dir[0] = '\0';
        this->persist = 1;
        this->epub_nitems = 0;
    }

    uint32_t line_count(void) { return (uint32_t)this->line_off.size(); }
    uint32_t chapter_count(void) { return (uint32_t)this->chap_line.size(); }

    int line_off_value(size_t i) { size_t k = i; return this->line_off[k]; }
    int line_len_value(size_t i) { size_t k = i; return this->line_len[k]; }
    int chap_line_value(size_t i) { size_t k = i; return this->chap_line[k]; }
    int chap_off_value(size_t i) { size_t k = i; return this->chap_off[k]; }
    int chap_len_value(size_t i) { size_t k = i; return this->chap_len[k]; }
    int chap_level_value(size_t i) { size_t k = i; return this->chap_level[k]; }

    /* ---------- open / close ---------- */

    void release_data(void) {
        if (this->data != NULL) {
            if (this->owns_data) this->owned.clear();
            else if (this->data != MAP_FAILED) munmap((void *)this->data, this->size);
        }
        if (this->fd >= 0) close(this->fd);
        this->data = NULL;
        this->size = 0;
        this->fd = -1;
        this->owns_data = 0;
    }

    void close_state(void) {
        this->release_data();
        this->line_off.clear();
        this->line_len.clear();
        this->chap_line.clear();
        this->chap_off.clear();
        this->chap_len.clear();
        this->chap_level.clear();
        this->row_cum.clear();
        this->matches.clear();
        this->bookmarks.clear();
        this->hl_line.clear();
        this->hl_color.clear();
        this->row_count = 0;
        this->match_index = 0;
        this->wrap_cols = 0;
        this->total_rows = 0;
        this->cur_line = 0;
        this->cur_row_off = 0;
        this->highlight_line = -1;
        this->path[0] = '\0';
        this->title[0] = '\0';
        this->format[0] = '\0';
        this->doc_key[0] = '\0';
        this->query[0] = '\0';
        this->epub_nitems = 0;
    }

    /* ---------- index ---------- */

    void add_chapter(uint32_t line, uint32_t off, uint32_t len, int level) {
        this->chap_line.push_back((int)line);
        this->chap_off.push_back((int)off);
        this->chap_len.push_back((int)len);
        this->chap_level.push_back(level < 1 ? 1 : (level > 6 ? 6 : level));
    }

    int build_index(void) {
        const char *data = this->data;
        size_t size = this->size;
        size_t line_start = 0;
        uint32_t line_no = 0;
        this->line_off.clear();
        this->line_len.clear();
        this->chap_line.clear();
        this->chap_off.clear();
        this->chap_len.clear();
        this->chap_level.clear();
        for (size_t i = 0; i <= size; i++) {
            if (i == size || data[i] == '\n') {
                uint32_t len = (uint32_t)(i - line_start);
                uint32_t trim = trim_right_len(data + line_start, len);
                this->line_off.push_back((int)line_start);
                this->line_len.push_back((int)len);
                uint32_t prefix_len = 0;
                int level = 1;
                uint32_t left = trim_left_len(data + line_start, trim);
                if (left > 0 && theos_is_heading(data + line_start + (trim - left), left, &prefix_len, &level)) {
                    uint32_t off = (uint32_t)(line_start + (trim - left) + prefix_len);
                    uint32_t tlen = left - prefix_len;
                    while (tlen > 0 && data[off] == ' ') { off++; tlen--; }
                    if (tlen > 0) this->add_chapter(line_no, off, tlen, level);
                }
                line_no++;
                line_start = i + 1;
            }
        }
        if (size > 0 && data[size - 1] == '\n' && this->line_off.size() > 0) {
            this->line_off.erase(this->line_off.size() - 1);
            this->line_len.erase(this->line_len.size() - 1);
        }
        return 1;
    }

    /* ---------- loaders ---------- */

    int load_epub(const char *path) {
        size_t zs = 0;
        unsigned char *zip = read_whole_file(path, &zs, this->error, sizeof(this->error));
        if (zip == NULL) return 0;
        size_t cd_off = 0, cd_size = 0;
        uint32_t count = 0;
        int eo = zip_find_eocd(zip, zs, &cd_off, &cd_size, &count);
        if (eo == 0) { set_error(this->error, sizeof(this->error), "invalid or corrupt EPUB archive (not a ZIP file)"); free(zip); return 0; }
        if (eo < 0) { set_error(this->error, sizeof(this->error), "ZIP64 EPUB archives are not supported"); free(zip); return 0; }
        size_t enc_len = 0;
        unsigned char *enc = zip_extract(zip, zs, "META-INF/encryption.xml", &enc_len);
        if (enc != NULL) {
            int encrypted = find_sub((const char *)enc, enc_len, "EncryptionMethod", 16) != NULL;
            free(enc);
            if (encrypted) {
                set_error(this->error, sizeof(this->error), "EPUB is encrypted (DRM-protected) and cannot be opened");
                free(zip);
                return 0;
            }
        }
        size_t cont_len = 0;
        unsigned char *cont = zip_extract(zip, zs, "META-INF/container.xml", &cont_len);
        if (cont == NULL) { set_error(this->error, sizeof(this->error), "invalid or corrupt EPUB archive (missing META-INF/container.xml)"); free(zip); return 0; }
        char opf_path[512];
        opf_path[0] = '\0';
        char *fp = find_sub((const char *)cont, cont_len, "full-path=\"", 11);
        if (fp != NULL) {
            fp += 11;
            size_t o = 0;
            while (fp[o] != '\0' && fp[o] != '"' && o + 1 < sizeof(opf_path)) { opf_path[o] = fp[o]; o++; }
            opf_path[o] = '\0';
        }
        free(cont);
        if (opf_path[0] == '\0') { set_error(this->error, sizeof(this->error), "invalid or corrupt EPUB archive (no package document)"); free(zip); return 0; }
        size_t opf_len = 0;
        unsigned char *opf = zip_extract(zip, zs, opf_path, &opf_len);
        if (opf == NULL) { set_error(this->error, sizeof(this->error), "invalid or corrupt EPUB archive (missing package document)"); free(zip); return 0; }
        const char *opfp = (const char *)opf;
        /* book title from <dc:title> if present */
        char *dt = find_sub(opfp, opf_len, "<dc:title", 9);
        if (dt == NULL) dt = find_sub(opfp, opf_len, "<title", 6);
        if (dt != NULL) {
            char *gt = find_sub(dt, opf_len - (size_t)(dt - opfp), ">", 1);
            if (gt != NULL) {
                char *close = find_sub(gt + 1, opf_len - (size_t)(gt + 1 - opfp), "</dc:title", 10);
                if (close == NULL) close = find_sub(gt + 1, opf_len - (size_t)(gt + 1 - opfp), "</title", 7);
                if (close != NULL) {
                    size_t tl = (size_t)(close - (gt + 1));
                    size_t o = 0;
                    for (size_t k = 0; k < tl && o + 1 < sizeof(this->query); k++) {
                        char ch = gt[1 + k];
                        if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
                        this->query[o++] = ch;
                    }
                    this->query[o] = '\0';
                    while (o > 0 && this->query[o - 1] == ' ') this->query[--o] = '\0';
                }
            }
        }
        this->epub_nitems = 0;
        /* manifest items */
        size_t scan = 0;
        while (scan < opf_len) {
            char *it = find_sub(opfp + scan, opf_len - scan, "<item", 5);
            if (it == NULL) break;
            size_t off = (size_t)(it - opfp);
            char *gt = find_sub(opfp + off, opf_len - off, ">", 1);
            if (gt == NULL) break;
            size_t tl = (size_t)(gt - it);
            char id[64], href[512], media[128];
            id[0] = '\0'; href[0] = '\0'; media[0] = '\0';
            if (epub_attr(it, tl, "id", id, sizeof(id)) && epub_attr(it, tl, "href", href, sizeof(href)) &&
                epub_attr(it, tl, "media-type", media, sizeof(media))) {
                if (strstr(media, "html") != NULL && this->epub_nitems < EPUB_MAX_ITEMS) {
                    copy_str(this->epub_ids[this->epub_nitems], sizeof(this->epub_ids[0]), id);
                    copy_str(this->epub_hrefs[this->epub_nitems], sizeof(this->epub_hrefs[0]), href);
                    this->epub_nitems++;
                }
            }
            scan = off + 5;
        }
        /* spine order */
        char *sp = find_sub(opfp, opf_len, "<spine", 6);
        char *sp_end = sp != NULL ? find_sub(sp, opf_len - (size_t)(sp - opfp), "</spine>", 8) : NULL;
        string full = string("");
        int chapters_ok = 0;
        if (sp != NULL) {
            size_t spos = 0;
            size_t sspan = (size_t)((sp_end != NULL ? sp_end : opfp + opf_len) - sp);
            while (spos < sspan) {
                char *ref = find_sub(sp + spos, sspan - spos, "<itemref", 8);
                if (ref == NULL) break;
                size_t off = (size_t)(ref - sp);
                char *gt = find_sub(sp + off, sspan - off, ">", 1);
                if (gt == NULL) break;
                size_t tl = (size_t)(gt - ref);
                char idref[64];
                if (epub_attr(ref, tl, "idref", idref, sizeof(idref))) {
                    CPLUS_NULLABLE const char *href = NULL;
                    for (int k = 0; k < this->epub_nitems; k++) {
                        if (strcmp(this->epub_ids[k], idref) == 0) { href = this->epub_hrefs[k]; break; }
                    }
                    if (href != NULL) {
                        char full_path[1024];
                        epub_resolve(opf_path, href, full_path, sizeof(full_path));
                        size_t html_len = 0;
                        unsigned char *html = zip_extract(zip, zs, full_path, &html_len);
                        if (html != NULL) {
                            char title[256];
                            int has_heading = 0;
                            string text = string("");
                            html_to_text((const char *)html, html_len, title, sizeof(title), &text, &has_heading);
                            free(html);
                            if (text.size() > 0) {
                                if (full.size() > 0) full.append("\n\n");
                                if (!has_heading) {
                                    char head[300];
                                    if (title[0] == '\0') {
                                        char base[256];
                                        copy_str(base, sizeof(base), href);
                                        char *bs = strrchr(base, '/');
                                        if (bs != NULL) memmove(base, bs + 1, strlen(bs + 1) + 1);
                                        strip_extension(base);
                                        copy_str(title, sizeof(title), base);
                                    }
                                    snprintf(head, sizeof(head), "# %s\n\n", title);
                                    full.append(head);
                                }
                                sb_addn(&full, text.c_str(), text.size());
                                chapters_ok++;
                            }
                            text.drop();
                        }
                    }
                }
                spos = off + 8;
            }
        }
        free(opf);
        free(zip);
        if (full.size() == 0 || chapters_ok == 0) {
            full.drop();
            set_error(this->error, sizeof(this->error), "invalid or corrupt EPUB archive (no readable chapters)");
            return 0;
        }
        this->owned.copy_from(&full);
        full.drop();
        this->owns_data = 1;
        this->data = this->owned.c_str();
        this->size = this->owned.size();
        this->fd = -1;
        return 1;
    }

    int load_html(const char *path) {
        size_t sz = 0;
        unsigned char *raw = read_whole_file(path, &sz, this->error, sizeof(this->error));
        if (raw == NULL) return 0;
        char title[256];
        int has_heading = 0;
        string text = string("");
        html_to_text((const char *)raw, sz, title, sizeof(title), &text, &has_heading);
        free(raw);
        if (text.size() == 0) {
            text.drop();
            set_error(this->error, sizeof(this->error), "HTML document has no readable text");
            return 0;
        }
        this->owned.copy_from(&text);
        text.drop();
        this->owns_data = 1;
        this->data = this->owned.c_str();
        this->size = this->owned.size();
        this->fd = -1;
        if (title[0] != '\0') {
            /* prefer the HTML <title> as the document title */
            snprintf(this->query, sizeof(this->query), "%s", title);
        }
        (void)has_heading;
        return 1;
    }

    int load_plain(const char *path) {
        int fd = open(path, O_RDONLY);
        if (fd < 0) {
            set_error(this->error, sizeof(this->error), errno_text(errno));
            return 0;
        }
        struct stat st;
        if (fstat(fd, &st) != 0) {
            set_error(this->error, sizeof(this->error), errno_text(errno));
            close(fd);
            return 0;
        }
        if (st.st_size <= 0) {
            set_error(this->error, sizeof(this->error), "file is empty");
            close(fd);
            return 0;
        }
        if ((size_t)st.st_size > THEOS_MAX_DOC_BYTES) {
            set_error(this->error, sizeof(this->error), "file too large");
            close(fd);
            return 0;
        }
        void *map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map == MAP_FAILED) {
            set_error(this->error, sizeof(this->error), errno_text(errno));
            close(fd);
            return 0;
        }
        const unsigned char *b = (const unsigned char *)map;
        size_t n = (size_t)st.st_size;
        /* UTF-16 BOM */
        if (n >= 2 && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] == 0xFE && b[1] == 0xFF))) {
            string utf8 = string("");
            utf16_to_utf8(b, n, b[0] == 0xFF, &utf8);
            munmap(map, n);
            close(fd);
            this->owned.copy_from(&utf8);
            utf8.drop();
            this->owns_data = 1;
            this->data = this->owned.c_str();
            this->size = this->owned.size();
            this->fd = -1;
            return 1;
        }
        int kind = sniff_binary(b, n);
        if (kind == 2) {
            munmap(map, n);
            close(fd);
            set_error(this->error, sizeof(this->error), "unsupported format (binary or container file; supported: text, Markdown, HTML, EPUB)");
            return 0;
        }
        if (kind == 1) {
            munmap(map, n);
            close(fd);
            set_error(this->error, sizeof(this->error), "binary or unsupported file (not readable text)");
            return 0;
        }
        /* UTF-8 BOM: strip into owned copy */
        if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) {
            string copy = string("");
            sb_addn(&copy, (const char *)(b + 3), n - 3);
            munmap(map, n);
            close(fd);
            this->owned.copy_from(&copy);
            copy.drop();
            this->owns_data = 1;
            this->data = this->owned.c_str();
            this->size = this->owned.size();
            this->fd = -1;
            return 1;
        }
        if (needs_normalize(b, n)) {
            string norm = string("");
            normalize_newlines(b, n, &norm);
            munmap(map, n);
            close(fd);
            this->owned.copy_from(&norm);
            norm.drop();
            this->owns_data = 1;
            this->data = this->owned.c_str();
            this->size = this->owned.size();
            this->fd = -1;
            return 1;
        }
        this->owns_data = 0;
        this->data = (const char *)map;
        this->size = n;
        this->fd = fd;
        return 1;
    }

    int load(const char *path) {
        this->close_state();
        this->error[0] = '\0';
        if (path == NULL || path[0] == '\0') {
            set_error(this->error, sizeof(this->error), "no document path");
            return 0;
        }
        struct stat st;
        if (stat(path, &st) != 0) {
            set_error(this->error, sizeof(this->error), errno_text(errno));
            return 0;
        }
        if (S_ISDIR(st.st_mode)) {
            set_error(this->error, sizeof(this->error), "is a directory");
            return 0;
        }
        if (st.st_size <= 0) {
            set_error(this->error, sizeof(this->error), "file is empty");
            return 0;
        }
        if ((size_t)st.st_size > THEOS_MAX_DOC_BYTES) {
            set_error(this->error, sizeof(this->error), "file too large");
            return 0;
        }
        if (unsupported_doc_ext(path)) {
            set_error(this->error, sizeof(this->error), "unsupported document format (supported: text, Markdown, HTML, EPUB)");
            return 0;
        }
        const char *fmt = detect_format_ext(path);
        int ok;
        if (strcmp(fmt, "epub") == 0) ok = this->load_epub(path);
        else if (strcmp(fmt, "html") == 0) ok = this->load_html(path);
        else ok = this->load_plain(path);
        if (!ok) {
            this->release_data();
            return 0;
        }
        copy_str(this->format, sizeof(this->format), fmt);
        if (!this->build_index()) {
            this->release_data();
            set_error(this->error, sizeof(this->error), "out of memory while indexing document");
            return 0;
        }
        make_abs_path(path, this->path, sizeof(this->path));
        doc_key_for(this->path, this->doc_key);
        /* title: HTML/EPUB <title>, else first heading near the top, else the file name */
        this->title[0] = '\0';
        if (this->query[0] != '\0') {
            copy_str(this->title, sizeof(this->title), this->query);
        } else if (this->chap_line.size() > 0 && this->chap_line[0] <= 20) {
            uint32_t tl = (uint32_t)this->chap_len[0];
            if (tl > sizeof(this->title) - 1) tl = sizeof(this->title) - 1;
            memcpy(this->title, this->data + this->chap_off[0], tl);
            this->title[tl] = '\0';
        } else {
            copy_str(this->title, sizeof(this->title), path_basename(path));
            strip_extension(this->title);
        }
        sanitize_field(this->title, sizeof(this->title));
        if (this->title[0] == '\0') copy_str(this->title, sizeof(this->title), "Untitled");
        this->wrap_cols = 0;
        this->total_rows = (uint32_t)this->line_off.size();
        this->cur_line = 0;
        this->cur_row_off = 0;
        this->highlight_line = -1;
        this->matches.clear();
        this->match_index = 0;
        this->query[0] = '\0';
        this->marks_load();
        return 1;
    }

    /* ---------- chapters ---------- */

    int chapter_line(int i) {
        if (i < 0 || (uint32_t)i >= this->chap_line.size()) return 0;
        return this->chap_line[i];
    }

    void chapter_info(int i, const char **title, uint32_t *len) {
        if (i < 0 || (uint32_t)i >= this->chap_line.size()) {
            if (title != NULL) *title = "";
            if (len != NULL) *len = 0;
            return;
        }
        if (title != NULL) *title = this->data + this->chap_off[i];
        if (len != NULL) *len = (uint32_t)this->chap_len[i];
    }

    int chapter_level(int i) {
        if (i < 0 || (uint32_t)i >= this->chap_line.size()) return 1;
        return this->chap_level[i];
    }

    int chapter_of_line(int line) {
        uint32_t nc = (uint32_t)this->chap_line.size();
        if (nc == 0) return -1;
        uint32_t lo = 0, hi = nc;
        while (lo + 1 < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (this->chap_line[mid] <= line) lo = mid;
            else hi = mid;
        }
        if (this->chap_line[0] > line) return -1;
        return (int)lo;
    }

    /* ---------- wrap index, layout, pagination ---------- */

    int rebuild_row_index(void) {
        this->row_cum.clear();
        uint64_t total = 0;
        size_t nl = this->line_off.size();
        for (size_t i = 0; i < nl; i++) {
            uint32_t loff = (uint32_t)this->line_off[i];
            uint32_t llen = trim_right_len(this->data + loff, (uint32_t)this->line_len[i]);
            uint32_t r = 1;
            if (this->wrap_cols > 0) r = count_rows_line(this->data + loff, llen, this->wrap_cols);
            total += r;
            if (total > 2147483646u) total = 2147483646u;
            this->row_cum.push_back((int)total);
        }
        if (total > 2147483646u) total = 2147483646u;
        this->total_rows = (uint32_t)total;
        return 1;
    }

    int set_wrap(int cols) {
        if (cols < 0) cols = 0;
        if (cols == this->wrap_cols && this->row_cum.size() > 0) return 1;
        this->wrap_cols = cols;
        return this->rebuild_row_index();
    }

    int line_row_index(int line, int row_off) {
        size_t nl = this->line_off.size();
        if (nl == 0) return 0;
        if (line < 0) line = 0;
        if ((uint32_t)line >= nl) line = (int)nl - 1;
        uint32_t before = 0;
        if (line > 0 && this->row_cum.size() > 0) {
            int prev_line = line - 1;
            before = (uint32_t)this->row_cum[prev_line];
        }
        if (row_off < 0) row_off = 0;
        uint32_t rows_here = 1;
        if (this->row_cum.size() > 0) rows_here = (uint32_t)this->row_cum[line] - before;
        if ((uint32_t)row_off >= rows_here) row_off = (int)rows_here - 1;
        return (int)(before + (uint32_t)row_off);
    }

    int row_to_line(int row, int *row_off) {
        size_t nl = this->line_off.size();
        if (nl == 0 || row < 0) {
            if (row_off != NULL) *row_off = 0;
            return 0;
        }
        if ((uint32_t)row >= this->total_rows) row = (int)this->total_rows - 1;
        if (this->row_cum.size() == 0) {
            if (row_off != NULL) *row_off = 0;
            return row < 0 ? 0 : row;
        }
        uint32_t lo = 0, hi = (uint32_t)nl;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (this->row_cum[mid] <= row) lo = mid + 1;
            else hi = mid;
        }
        uint32_t line = lo < nl ? lo : (uint32_t)nl - 1;
        uint32_t before = 0;
        if (line > 0) {
            int prev_line = (int)line - 1;
            before = (uint32_t)this->row_cum[prev_line];
        }
        if (row_off != NULL) *row_off = row - (int)before;
        return (int)line;
    }

    int emit_row(int row_index, uint32_t li, uint32_t row_off, TheosRow *out) {
        if (li >= this->line_off.size()) return 0;
        uint32_t loff = (uint32_t)this->line_off[li];
        uint32_t llen = (uint32_t)this->line_len[li];
        uint32_t len = trim_right_len(this->data + loff, llen);
        uint32_t cl = 0, ns = 0;
        uint32_t start = 0;
        for (uint32_t k = 0; k < row_off; k++) {
            if (!wrap_chunk(this->data + loff, len, this->wrap_cols, start, &cl, &ns)) break;
            if (ns <= start) break;
            start = ns;
        }
        if (!wrap_chunk(this->data + loff, len, this->wrap_cols, start, &cl, &ns)) cl = 0;
        out->ptr = this->data + loff + start;
        out->len = cl;
        out->col = start;
        out->line = (int)li;
        out->row = row_index;
        uint32_t prefix = 0;
        int level = 1;
        uint32_t left = trim_left_len(out->ptr, cl);
        if (cl > 0 && out->ptr[0] == '#') out->style = 2;
        else if (left > 0 && theos_is_heading(out->ptr + (cl - left), left, &prefix, &level)) out->style = 2;
        else if (cl == 0) out->style = 1;
        else if (this->highlight_line == (int)li) out->style = 3;
        else out->style = 0;
        return 1;
    }

    int fill_rows(int first_row, int max_rows) {
        if (max_rows > 256) max_rows = 256;
        if (max_rows < 0) max_rows = 0;
        int n = 0;
        if (this->line_off.size() == 0 || this->total_rows == 0) {
            this->row_count = 0;
            return 0;
        }
        if (first_row < 0) first_row = 0;
        if ((uint32_t)first_row >= this->total_rows) {
            this->row_count = 0;
            return 0;
        }
        int row_off = 0;
        int line = this->row_to_line(first_row, &row_off);
        int cur_row = first_row;
        while (n < max_rows && (uint32_t)cur_row < this->total_rows && (uint32_t)line < this->line_off.size()) {
            if (!this->emit_row(cur_row, (uint32_t)line, (uint32_t)row_off, &this->rows[n])) break;
            n++;
            cur_row++;
            row_off++;
            uint32_t before = 0;
            if (line > 0 && this->row_cum.size() > 0) {
                int prev_line = line - 1;
                before = (uint32_t)this->row_cum[prev_line];
            }
            uint32_t rows_here = this->row_cum.size() > 0 ? (uint32_t)this->row_cum[line] - before : 1;
            if ((uint32_t)row_off >= rows_here) {
                line++;
                row_off = 0;
            }
        }
        this->row_count = n;
        return n;
    }

    const TheosRow *rows_ptr(void) { return this->rows; }
    int row_count_now(void) { return this->row_count; }

    int page_count(int rows_per_page) {
        if (rows_per_page <= 0) rows_per_page = 1;
        if (this->total_rows == 0) return 0;
        return (int)(((uint64_t)this->total_rows + (uint64_t)rows_per_page - 1) / (uint64_t)rows_per_page);
    }

    int page_start_row(int page, int rows_per_page) {
        if (rows_per_page <= 0) rows_per_page = 1;
        if (page < 0) page = 0;
        int start = page * rows_per_page;
        if ((uint32_t)start >= this->total_rows) start = (int)this->total_rows - 1;
        if (start < 0) start = 0;
        return start;
    }

    int page_of_row(int row, int rows_per_page) {
        if (rows_per_page <= 0) rows_per_page = 1;
        if (row < 0) row = 0;
        return row / rows_per_page;
    }

    /* ---------- search ---------- */

    int line_of_offset(size_t off) {
        uint32_t lo = 0;
        uint32_t hi = (uint32_t)this->line_off.size();
        while (lo + 1 < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if ((uint32_t)this->line_off[mid] <= off) lo = mid;
            else hi = mid;
        }
        return (int)lo;
    }

    int search_all(CPLUS_NULLABLE const char *term) {
        const char *q = term;
        this->matches.clear();
        if (q == NULL || q[0] == '\0') return 0;
        size_t tl = strlen(q);
        snprintf(this->query, sizeof(this->query), "%s", q);
        int last_line = -1;
        unsigned char first = (unsigned char)tolower((unsigned char)q[0]);
        for (size_t i = 0; i + tl <= this->size; i++) {
            if ((unsigned char)tolower((unsigned char)this->data[i]) != first) continue;
            if (strncasecmp(this->data + i, q, tl) != 0) continue;
            int ln = this->line_of_offset(i);
            if (ln != last_line) {
                if ((int)this->matches.size() < THEOS_MAX_MATCHES) this->matches.push_back(ln);
                last_line = ln;
                if ((int)this->matches.size() >= THEOS_MAX_MATCHES) break;
            }
        }
        return (int)this->matches.size();
    }

    int search(const char *term, int from_line, int max_results) {
        (void)max_results;
        int total = this->search_all(term);
        if (total == 0) {
            this->highlight_line = -1;
            this->match_index = 0;
            return 0;
        }
        int pick = 0;
        if (from_line >= 0) {
            int found = 0;
            for (size_t i = 0; i < this->matches.size(); i++) {
                if (this->matches[i] > from_line) {
                    pick = (int)i;
                    found = 1;
                    break;
                }
            }
            if (!found) pick = 0;
        }
        this->match_index = pick;
        this->highlight_line = this->matches[pick];
        return total;
    }

    int search_step(int delta) {
        int cnt = (int)this->matches.size();
        if (cnt <= 0) return 0;
        int i = this->match_index + delta;
        while (i < 0) i += cnt;
        while (i >= cnt) i -= cnt;
        this->match_index = i;
        this->highlight_line = this->matches[i];
        return this->highlight_line;
    }

    int match_total(void) { return (int)this->matches.size(); }

    int match_line(int i) {
        if (i < 0 || i >= (int)this->matches.size()) return -1;
        return this->matches[i];
    }

    int highlight_line_value(void) { return this->highlight_line; }

    void clear_highlight(void) {
        this->highlight_line = -1;
        this->matches.clear();
        this->match_index = 0;
        this->query[0] = '\0';
    }

    /* ---------- marks store ---------- */

    void marks_sort_and_dedupe(void) {
        size_t nb = this->bookmarks.size();
        for (size_t i = 1; i < nb; i++) {
            int v = this->bookmarks[i];
            long j = (long)i - 1;
            while (j >= 0) {
                size_t jj = (size_t)j;
                if (this->bookmarks[jj] <= v) break;
                this->bookmarks.set((size_t)(j + 1), this->bookmarks[jj]);
                j--;
            }
            this->bookmarks.set((size_t)(j + 1), v);
        }
        size_t w = 0;
        for (size_t i = 0; i < nb; i++) {
            int v = this->bookmarks[i];
            int dup = 0;
            if (w > 0) {
                size_t wm = w - 1;
                if (v == this->bookmarks[wm]) dup = 1;
            }
            if (!dup) {
                this->bookmarks.set(w, v);
                w++;
            }
        }
        while (this->bookmarks.size() > w) this->bookmarks.erase(this->bookmarks.size() - 1);
        size_t nh = this->hl_line.size();
        for (size_t i = 1; i < nh; i++) {
            int vl = this->hl_line[i];
            int vc = this->hl_color[i];
            long j = (long)i - 1;
            while (j >= 0) {
                size_t jj = (size_t)j;
                if (this->hl_line[jj] <= vl) break;
                this->hl_line.set((size_t)(j + 1), this->hl_line[jj]);
                this->hl_color.set((size_t)(j + 1), this->hl_color[jj]);
                j--;
            }
            this->hl_line.set((size_t)(j + 1), vl);
            this->hl_color.set((size_t)(j + 1), vc);
        }
        w = 0;
        for (size_t i = 0; i < nh; i++) {
            int vl = this->hl_line[i];
            int vc = this->hl_color[i];
            int dup = 0;
            if (w > 0) {
                size_t wm = w - 1;
                if (vl == this->hl_line[wm]) dup = 1;
            }
            if (!dup) {
                this->hl_line.set(w, vl);
                this->hl_color.set(w, vc);
                w++;
            }
        }
        while (this->hl_line.size() > w) this->hl_line.erase(this->hl_line.size() - 1);
        while (this->hl_color.size() > w) this->hl_color.erase(this->hl_color.size() - 1);
    }

    void marks_save(void) {
        if (!this->persist || this->doc_key[0] == '\0') return;
        char dir[1200];
        snprintf(dir, sizeof(dir), "%s/marks", this->state_dir);
        mkdir_p(dir);
        char path[1200];
        snprintf(path, sizeof(path), "%s/marks/%s.tsv", this->state_dir, this->doc_key);
        string b = string("");
        char row[1200];
        snprintf(row, sizeof(row), "# path=%s\n", this->path);
        b.append(row);
        for (size_t i = 0; i < this->bookmarks.size(); i++) {
            snprintf(row, sizeof(row), "B\t%d\n", this->bookmarks[i]);
            b.append(row);
        }
        for (size_t i = 0; i < this->hl_line.size(); i++) {
            snprintf(row, sizeof(row), "H\t%d\t%d\n", this->hl_line[i], this->hl_color[i]);
            b.append(row);
        }
        atomic_write_file(path, b.c_str(), b.size());
        b.drop();
    }

    void marks_load(void) {
        this->bookmarks.clear();
        this->hl_line.clear();
        this->hl_color.clear();
        if (this->doc_key[0] == '\0') return;
        char path[1200];
        snprintf(path, sizeof(path), "%s/marks/%s.tsv", this->state_dir, this->doc_key);
        FILE *f = fopen(path, "rb");
        if (f == NULL) return;
        char line[512];
        while (fgets(line, sizeof(line), f) != NULL) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (l < 2 || line[0] == '#') continue;
            if (line[0] == 'B' && line[1] == '\t') {
                int ln = atoi(line + 2);
                if (ln >= 0 && (uint32_t)ln < this->line_off.size() && this->bookmark_add(ln) < 0) {
                    /* ignore */
                }
            } else if (line[0] == 'H' && line[1] == '\t') {
                char *tab = strchr(line + 2, '\t');
                int ln = atoi(line + 2);
                int color = tab != NULL ? atoi(tab + 1) : 0;
                if (color < 0 || color > 3) color = 0;
                if (ln >= 0 && (uint32_t)ln < this->line_off.size()) this->highlight_add(ln, color);
            }
        }
        fclose(f);
    }

    /* ---------- bookmarks & highlights ---------- */

    int bookmark_at(int line) {
        for (size_t i = 0; i < this->bookmarks.size(); i++) {
            if (this->bookmarks[i] == line) return 1;
        }
        return 0;
    }

    int bookmark_add(int line) {
        if (line < 0 || (uint32_t)line >= this->line_off.size()) return 0;
        if (this->bookmark_at(line)) return 0;
        this->bookmarks.push_back(line);
        this->marks_sort_and_dedupe();
        this->marks_save();
        return 1;
    }

    int bookmark_remove(int line) {
        for (size_t i = 0; i < this->bookmarks.size(); i++) {
            if (this->bookmarks[i] == line) {
                this->bookmarks.erase(i);
                this->marks_save();
                return 1;
            }
        }
        return 0;
    }

    int bookmark_toggle(int line) {
        if (this->bookmark_at(line)) {
            this->bookmark_remove(line);
            return 0;
        }
        this->bookmark_add(line);
        return 1;
    }

    int bookmark_count(void) { return (int)this->bookmarks.size(); }

    int bookmark_at_index(int i) {
        if (i < 0 || i >= (int)this->bookmarks.size()) return -1;
        return this->bookmarks[i];
    }

    int bookmark_next(int line) {
        for (size_t i = 0; i < this->bookmarks.size(); i++) {
            if (this->bookmarks[i] > line) return this->bookmarks[i];
        }
        return -1;
    }

    int bookmark_prev(int line) {
        int best = -1;
        for (size_t i = 0; i < this->bookmarks.size(); i++) {
            if (this->bookmarks[i] < line) best = this->bookmarks[i];
        }
        return best;
    }

    int highlight_color(int line) {
        for (size_t i = 0; i < this->hl_line.size(); i++) {
            if (this->hl_line[i] == line) return this->hl_color[i];
        }
        return -1;
    }

    int highlight_add(int line, int color) {
        if (line < 0 || (uint32_t)line >= this->line_off.size()) return 0;
        if (color < 0 || color > 3) color = 0;
        for (size_t i = 0; i < this->hl_line.size(); i++) {
            if (this->hl_line[i] == line) {
                this->hl_color.set(i, color);
                this->marks_save();
                return 1;
            }
        }
        this->hl_line.push_back(line);
        this->hl_color.push_back(color);
        this->marks_sort_and_dedupe();
        this->marks_save();
        return 1;
    }

    int highlight_remove(int line) {
        for (size_t i = 0; i < this->hl_line.size(); i++) {
            if (this->hl_line[i] == line) {
                this->hl_line.erase(i);
                this->hl_color.erase(i);
                this->marks_save();
                return 1;
            }
        }
        return 0;
    }

    int highlight_toggle(int line, int color) {
        if (this->highlight_color(line) >= 0) {
            this->highlight_remove(line);
            return 0;
        }
        this->highlight_add(line, color);
        return 1;
    }

    int highlight_count(void) { return (int)this->hl_line.size(); }

    void highlight_info(int i, int *line, int *color) {
        if (line != NULL) *line = -1;
        if (color != NULL) *color = 0;
        if (i < 0 || i >= (int)this->hl_line.size()) return;
        if (line != NULL) *line = this->hl_line[i];
        if (color != NULL) *color = this->hl_color[i];
    }

    void marks_clear(void) {
        this->bookmarks.clear();
        this->hl_line.clear();
        this->hl_color.clear();
        this->marks_save();
    }

    /* ---------- reading position ---------- */

    void set_position(int line, int row_off) {
        if (this->line_off.size() == 0) {
            this->cur_line = 0;
            this->cur_row_off = 0;
            return;
        }
        if (line < 0) line = 0;
        if ((uint32_t)line >= this->line_off.size()) line = (int)this->line_off.size() - 1;
        if (row_off < 0) row_off = 0;
        this->cur_line = line;
        this->cur_row_off = row_off;
    }

    double position_percent(void) {
        if (this->line_off.size() == 0) return 0.0;
        if (this->total_rows > 1 && this->row_cum.size() > 0) {
            int row = this->line_row_index(this->cur_line, this->cur_row_off);
            double p = 100.0 * (double)row / (double)(this->total_rows - 1);
            if (p < 0.0) p = 0.0;
            if (p > 100.0) p = 100.0;
            return p;
        }
        if (this->line_off.size() <= 1) return 0.0;
        double p = 100.0 * (double)this->cur_line / (double)(this->line_off.size() - 1);
        if (p < 0.0) p = 0.0;
        if (p > 100.0) p = 100.0;
        return p;
    }
};

/* ---------- Reader: owns the document, settings and library ---------- */

class Reader {
public:
    Document doc;
    Settings settings;
    Library library;
    int opened;
    int persist;
    int check_pass;
    int check_total;
    std::vector<float> samples;
    char state_dir[1024];

    Reader(void) {
        this->doc = Document();
        this->settings = Settings();
        this->library = Library();
        this->opened = 0;
        this->persist = 1;
        this->check_pass = 0;
        this->check_total = 0;
        this->state_dir[0] = '\0';
    }

    void state_init(void) {
        if (this->state_dir[0] == '\0') {
            const char *env = getenv("THEOS_STATE_DIR");
            if (env != NULL && env[0] != '\0') {
                copy_str(this->state_dir, sizeof(this->state_dir), env);
            } else {
                const char *home = getenv("HOME");
                if (home == NULL) home = "/tmp";
                snprintf(this->state_dir, sizeof(this->state_dir), "%s/.config/theos-reader", home);
            }
        }
        mkdir_p(this->state_dir);
        copy_str(this->doc.state_dir, sizeof(this->doc.state_dir), this->state_dir);
        copy_str(this->settings.state_dir, sizeof(this->settings.state_dir), this->state_dir);
        copy_str(this->library.state_dir, sizeof(this->library.state_dir), this->state_dir);
        this->doc.persist = this->persist;
        this->settings.persist = this->persist;
        this->library.persist = this->persist;
        this->settings.load();
    }

    void library_touch_current(void) {
        if (!this->persist || !this->opened) return;
        if (this->library.count == 0) this->library.reload();
        int idx = this->library.find_index(this->doc.path);
        if (idx < 0) {
            if (this->library.count >= THEOS_LIB_MAX) this->library.count = THEOS_LIB_MAX - 1;
            LibEntry *ne = &this->library.entries[this->library.count];
            memset(ne, 0, sizeof(*ne));
            copy_str(ne->path, sizeof(ne->path), this->doc.path);
            this->library.count++;
            idx = this->library.count - 1;
        }
        LibEntry *e = &this->library.entries[idx];
        copy_str(e->title, sizeof(e->title), this->doc.title);
        copy_str(e->format, sizeof(e->format), this->doc.format);
        e->bytes = (long long)this->doc.size;
        e->lines = (uint32_t)this->doc.line_off.size();
        e->line = this->doc.cur_line;
        e->row_off = this->doc.cur_row_off;
        e->percent = this->doc.position_percent();
        e->last_opened = (long long)time(NULL);
        this->library.seq++;
        e->seq = this->library.seq;
        /* keep list sorted most-recent-first */
        if (this->library.count > 1) this->library.sort_recent();
        this->library.save();
    }

    void library_update_position(void) {
        if (!this->persist || !this->opened) return;
        int idx = this->library.find_index(this->doc.path);
        if (idx < 0) {
            this->library_touch_current();
            return;
        }
        LibEntry *e = &this->library.entries[idx];
        e->line = this->doc.cur_line;
        e->row_off = this->doc.cur_row_off;
        e->percent = this->doc.position_percent();
        this->library.save();
    }

    int open_ex(const char *path, int restore_position) {
        this->close();
        if (!this->doc.load(path)) return 0;
        if (restore_position && this->persist) {
            if (this->library.count == 0) this->library.reload();
            int idx = this->library.find_index(this->doc.path);
            if (idx >= 0) {
                int ln = this->library.entries[idx].line;
                if (ln < 0) ln = 0;
                if ((uint32_t)ln >= this->doc.line_off.size())
                    ln = this->doc.line_off.size() > 0 ? (int)this->doc.line_off.size() - 1 : 0;
                this->doc.cur_line = ln;
                this->doc.cur_row_off = this->library.entries[idx].row_off < 0 ? 0 : this->library.entries[idx].row_off;
            }
        }
        if (this->persist && this->library.count == 0) this->library.reload();
        this->opened = 1;
        if (this->persist) {
            this->library_touch_current();
            copy_str(this->settings.last_document, sizeof(this->settings.last_document), this->doc.path);
            this->settings.save();
        }
        return 1;
    }

    void close(void) {
        if (!this->opened) return;
        this->position_save();
        this->doc.close_state();
        this->opened = 0;
    }

    int library_add(const char *path, char *err, size_t errcap) {
        if (!this->open_ex(path, 0)) {
            set_error(err, errcap, this->doc.error[0] != '\0' ? this->doc.error : "cannot open document");
            return 0;
        }
        this->close();
        return 1;
    }

    int open_library_document(int index) {
        if (index < 0 || index >= this->library.count) return 0;
        char path[1024];
        copy_str(path, sizeof(path), this->library.entries[index].path);
        return this->open_ex(path, 1);
    }

    int import_path(const char *path, char *err, size_t errcap) {
        struct stat st;
        if (stat(path, &st) != 0) {
            set_error(err, errcap, errno_text(errno));
            return 0;
        }
        if (S_ISDIR(st.st_mode)) {
            DIR *d = opendir(path);
            if (d == NULL) {
                set_error(err, errcap, errno_text(errno));
                return 0;
            }
            int count = 0;
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (de->d_name[0] == '.') continue;
                char full[1600];
                snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
                struct stat fst;
                if (stat(full, &fst) != 0 || !S_ISREG(fst.st_mode)) continue;
                if (str_ends_with_ci(full, ".txt") || str_ends_with_ci(full, ".md") || str_ends_with_ci(full, ".markdown") ||
                    str_ends_with_ci(full, ".html") || str_ends_with_ci(full, ".htm") || str_ends_with_ci(full, ".epub")) {
                    if (this->open_ex(full, 0)) {
                        printf("imported\t%s\t%s\t%u\t%s\n", this->doc.title, this->doc.format, (unsigned)this->doc.line_off.size(), this->doc.path);
                        this->close();
                        count++;
                    } else {
                        fprintf(stderr, "theos-reader: skipped %s: %s\n", full,
                                this->doc.error[0] != '\0' ? this->doc.error : "skip");
                    }
                }
            }
            closedir(d);
            if (count == 0) {
                set_error(err, errcap, "no supported documents found in directory");
                return 0;
            }
            return 1;
        }
        if (!this->open_ex(path, 0)) {
            set_error(err, errcap, this->doc.error[0] != '\0' ? this->doc.error : "cannot open document");
            return 0;
        }
        printf("imported\t%s\t%s\t%u\t%s\n", this->doc.title, this->doc.format, (unsigned)this->doc.line_off.size(), this->doc.path);
        this->close();
        return 1;
    }

    void position_save(void) {
        if (!this->opened) return;
        this->library_update_position();
    }

    int goto_line(int line1) {
        if (this->doc.line_off.size() == 0) return 0;
        int line = line1 - 1;
        if (line < 0) line = 0;
        if ((uint32_t)line >= this->doc.line_off.size()) line = (int)this->doc.line_off.size() - 1;
        this->doc.cur_line = line;
        this->doc.cur_row_off = 0;
        this->library_update_position();
        return line + 1;
    }

    int goto_percent(double pct) {
        if (this->doc.line_off.size() == 0) return 0;
        if (pct < 0.0) pct = 0.0;
        if (pct > 100.0) pct = 100.0;
        int line = (int)((double)(this->doc.line_off.size() - 1) * (pct / 100.0) + 0.5);
        this->doc.cur_line = line;
        this->doc.cur_row_off = 0;
        this->library_update_position();
        return line + 1;
    }

    /* ---------- bench ---------- */

    int bench_scroll(int frames) {
        if (!this->opened) {
            fprintf(stderr, "theos: no file loaded\n");
            return 1;
        }
        if (frames < 1000) frames = 1000;
        const int batch = 100;
        int nsamples = frames / batch;
        this->samples.clear();
        for (int i = 0; i < nsamples; i++) this->samples.push_back(0.0f);
        int viewport_rows = 42;
        uint32_t span = this->doc.total_rows > (uint32_t)(viewport_rows + 1)
                            ? this->doc.total_rows - (uint32_t)(viewport_rows + 1)
                            : 1;
        struct timespec t0;
        struct timespec t1;
        int rows_total = 0;
        int junk = 0;
        int first = 0;
        for (int s = 0; s < nsamples; s++) {
            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (int b = 0; b < batch; b++) {
                int n = this->doc.fill_rows(first, viewport_rows);
                const TheosRow *rows = this->doc.rows_ptr();
                for (int r = 0; r < n; r++) {
                    rows_total++;
                    junk += (int)rows[r].len + rows[r].style;
                }
                first += 37;
                while (first >= (int)span) first -= (int)span;
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double us = (double)(t1.tv_sec - t0.tv_sec) * 1e6 + (double)(t1.tv_nsec - t0.tv_nsec) / 1000.0;
            this->samples.set((size_t)s, (float)(us / (double)batch));
        }
        double sum = 0;
        for (int i = 0; i < nsamples; i++) {
            size_t si = (size_t)i;
            sum += (double)this->samples[si];
        }
        double avg = sum / (double)nsamples;
        for (int i = 1; i < nsamples; i++) {
            size_t si = (size_t)i;
            float v = this->samples[si];
            int j = i - 1;
            while (j >= 0) {
                size_t sj = (size_t)j;
                if (!(this->samples[sj] > v)) break;
                this->samples.set((size_t)(j + 1), this->samples[sj]);
                j--;
            }
            this->samples.set((size_t)(j + 1), v);
        }
        size_t i50 = (size_t)(nsamples / 2);
        size_t i95 = (size_t)((int)(nsamples * 0.95));
        size_t ilast = (size_t)(nsamples - 1);
        double p50 = (double)this->samples[i50];
        double p95 = (double)this->samples[i95];
        double mx = (double)this->samples[ilast];
        int total_frames = nsamples * batch;
        printf("frames=%d rows_per_frame=%d avg_us=%.3f p50_us=%.3f p95_us=%.3f max_us=%.3f rows_per_sec=%.1f\n",
               total_frames, viewport_rows, avg, p50, p95, mx, (double)rows_total / (sum * batch) * 1e6);
        return 0 + (junk & 0);
    }

    /* ---------- selftest ---------- */

    void st_check(int cond, const char *msg) {
        this->check_total++;
        if (cond) this->check_pass++;
        else printf("FAIL: %s\n", msg);
    }

    int selftest(const char *path) {
        this->check_pass = 0;
        this->check_total = 0;
        int ok = this->open_ex(path, 0);
        this->st_check(ok && this->doc.line_off.size() > 0 && this->doc.size > 0 && this->doc.data != NULL, "open");
        if (!ok) {
            printf("SELFTEST FAIL 0/1\n");
            return 1;
        }
        this->st_check(this->doc.chap_line.size() >= 3, "chapters >= 3");
        int found = this->doc.search_all("fuzzy");
        this->st_check(found > 0, "search hits");
        int n = this->doc.fill_rows(0, 20);
        this->st_check(n == 20 && this->doc.rows[0].line == 0 && this->doc.rows[0].ptr >= this->doc.data &&
                       this->doc.rows[0].ptr < this->doc.data + this->doc.size, "layout 20 rows");
        int mono = 1;
        uint32_t prev = 0;
        for (size_t i = 0; i < this->doc.line_off.size(); i++) {
            uint32_t off = (uint32_t)this->doc.line_off_value(i);
            uint32_t len = (uint32_t)this->doc.line_len_value(i);
            if (off < prev || (size_t)off + len > this->doc.size) {
                mono = 0;
                break;
            }
            prev = off;
        }
        this->st_check(mono, "line index monotonic");
        if (this->doc.line_off.size() > 1034) {
            uint32_t a = (uint32_t)this->doc.line_off_value(1023);
            uint32_t b = (uint32_t)this->doc.line_off_value(1024);
            this->st_check(a < b, "page boundary lookup");
        } else {
            this->st_check(1, "page boundary lookup (small)");
        }
        this->doc.fill_rows(0, 30);
        int count_before = this->doc.row_count;
        this->doc.fill_rows(0, 30);
        this->st_check(count_before == 30 && this->doc.row_count == 30, "row buffer reuse");
        /* wrapping + pagination */
        this->doc.set_wrap(40);
        this->st_check(this->doc.total_rows >= this->doc.line_off.size(), "wrap rows >= lines");
        int wrap_ok = 1;
        for (int i = 0; i < 10; i++) {
            int ro = 0;
            int rli = this->doc.row_to_line(i * 7, &ro);
            int back = this->doc.line_row_index(rli, ro);
            if (back != i * 7) { wrap_ok = 0; break; }
        }
        this->st_check(wrap_ok, "row/line roundtrip");
        int pc = this->doc.page_count(42);
        this->st_check(pc >= 1 && this->doc.page_start_row(1, 42) == 42 && this->doc.page_of_row(84, 42) == 2, "pagination math");
        this->doc.set_wrap(0);
        this->st_check(this->doc.total_rows == this->doc.line_off.size(), "no-wrap rows == lines");
        /* search stepping */
        this->doc.search("fuzzy", 0, 0);
        int m1 = this->doc.highlight_line_value();
        this->doc.search_step(1);
        int m2 = this->doc.highlight_line_value();
        this->st_check(m1 >= 0 && m2 >= 0 && m1 != m2, "search next");
        this->doc.search_step(-1);
        this->st_check(this->doc.highlight_line_value() == m1, "search prev");
        this->doc.clear_highlight();
        /* marks in memory (persistence disabled for selftest) */
        int was = this->doc.persist;
        this->doc.persist = 0;
        int bm_ok = this->doc.bookmark_add(3) == 1 && this->doc.bookmark_at(3) && this->doc.bookmark_count() == 1;
        this->doc.bookmark_remove(3);
        bm_ok = bm_ok && !this->doc.bookmark_at(3);
        this->st_check(bm_ok, "bookmark add/remove");
        int hl_ok = this->doc.highlight_add(5, 2) == 1 && this->doc.highlight_color(5) == 2;
        this->doc.highlight_remove(5);
        hl_ok = hl_ok && this->doc.highlight_color(5) == -1;
        this->st_check(hl_ok, "highlight add/remove");
        this->doc.persist = was;
        /* chapter ordering and levels */
        int ch_ok = this->doc.chap_line.size() > 0;
        int prev_chap = 0;
        for (size_t i = 0; i < this->doc.chap_line.size(); i++) {
            int cur = this->doc.chap_line_value(i);
            if (i > 0 && cur <= prev_chap) ch_ok = 0;
            prev_chap = cur;
        }
        this->st_check(ch_ok, "chapters strictly increasing");
        /* title and format */
        this->st_check(this->doc.title[0] != '\0' && this->doc.format[0] != '\0', "title and format set");
        /* goto/position */
        this->goto_line(10);
        this->st_check(this->doc.cur_line == 9, "goto line");
        this->goto_percent(50.0);
        this->st_check(this->doc.position_percent() >= 40.0 && this->doc.position_percent() <= 60.0, "goto percent");
        /* error paths: missing + binary */
        char tmp_path[256];
        snprintf(tmp_path, sizeof(tmp_path), "/tmp/theos-selftest-%d.bin", (int)getpid());
        FILE *bf = fopen(tmp_path, "wb");
        if (bf != NULL) {
            unsigned char blob[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0, 0, 0, 0, 0, 0, 0, 0};
            size_t fw_ok = fwrite(blob, 1, sizeof(blob), bf);
            (void)fw_ok;
            fclose(bf);
        }
        int miss = this->open_ex("/nonexistent/theos-missing.txt", 0);
        this->st_check(miss == 0 && this->doc.error[0] != '\0', "missing file error");
        int bin = this->open_ex(tmp_path, 0);
        this->st_check(bin == 0 && this->doc.error[0] != '\0', "binary file error");
        unlink(tmp_path);
        if (ok) this->close();
        printf("theos-reader selftest: %d/%d checks\n", this->check_pass, this->check_total);
        if (this->check_pass == this->check_total) {
            printf("SELFTEST PASS %d/%d\n", this->check_pass, this->check_total);
            return 0;
        }
        printf("SELFTEST FAIL %d/%d\n", this->check_pass, this->check_total);
        return 1;
    }
};

static Reader g_reader;

/* ---------- thin C API shims over the C+ classes ---------- */

int theos_open(const char *path) { return g_reader.open_ex(path, 0); }
int theos_open_ex(const char *path, int restore_position) { return g_reader.open_ex(path, restore_position); }
void theos_close(void) { g_reader.close(); }
const char *theos_error(void) { return g_reader.doc.error; }
const char *theos_path(void) { return g_reader.doc.path; }
const char *theos_title(void) { return g_reader.doc.title; }
const char *theos_format(void) { return g_reader.doc.format; }
size_t theos_file_size(void) { return g_reader.doc.size; }
int theos_total_lines(void) { return (int)g_reader.doc.line_off.size(); }
int theos_total_chapters(void) { return (int)g_reader.doc.chap_line.size(); }
int theos_chapter_line(int i) { return g_reader.doc.chapter_line(i); }
void theos_chapter_info(int i, const char **title, uint32_t *len) { g_reader.doc.chapter_info(i, title, len); }
int theos_chapter_level(int i) { return g_reader.doc.chapter_level(i); }
int theos_chapter_of_line(int line) { return g_reader.doc.chapter_of_line(line); }
int theos_set_wrap(int cols) { return g_reader.doc.set_wrap(cols); }
uint32_t theos_total_rows(void) { return g_reader.doc.total_rows; }
int theos_line_row_index(int line, int row_off) { return g_reader.doc.line_row_index(line, row_off); }
int theos_row_to_line(int row, int *row_off) { return g_reader.doc.row_to_line(row, row_off); }
int theos_fill_rows(int first_row, int max_rows) { return g_reader.doc.fill_rows(first_row, max_rows); }
const TheosRow *theos_rows(void) { return g_reader.doc.rows_ptr(); }
int theos_row_count(void) { return g_reader.doc.row_count_now(); }
int theos_page_count(int rows_per_page) { return g_reader.doc.page_count(rows_per_page); }
int theos_page_start_row(int page, int rows_per_page) { return g_reader.doc.page_start_row(page, rows_per_page); }
int theos_page_of_row(int row, int rows_per_page) { return g_reader.doc.page_of_row(row, rows_per_page); }
int theos_search(const char *term, int from_line, int max_results) { return g_reader.doc.search(term, from_line, max_results); }
int theos_search_step(int delta) { return g_reader.doc.search_step(delta); }
int theos_match_total(void) { return g_reader.doc.match_total(); }
int theos_match_line(int i) { return g_reader.doc.match_line(i); }
int theos_highlight_line(void) { return g_reader.doc.highlight_line_value(); }
void theos_clear_highlight(void) { g_reader.doc.clear_highlight(); }
int theos_bookmark_add(int line) { return g_reader.doc.bookmark_add(line); }
int theos_bookmark_remove(int line) { return g_reader.doc.bookmark_remove(line); }
int theos_bookmark_toggle(int line) { return g_reader.doc.bookmark_toggle(line); }
int theos_bookmark_at(int line) { return g_reader.doc.bookmark_at(line); }
int theos_bookmark_count(void) { return g_reader.doc.bookmark_count(); }
int theos_bookmark_at_index(int i) { return g_reader.doc.bookmark_at_index(i); }
int theos_bookmark_next(int line) { return g_reader.doc.bookmark_next(line); }
int theos_bookmark_prev(int line) { return g_reader.doc.bookmark_prev(line); }
int theos_highlight_add(int line, int color) { return g_reader.doc.highlight_add(line, color); }
int theos_highlight_remove(int line) { return g_reader.doc.highlight_remove(line); }
int theos_highlight_toggle(int line, int color) { return g_reader.doc.highlight_toggle(line, color); }
int theos_highlight_color(int line) { return g_reader.doc.highlight_color(line); }
int theos_highlight_count(void) { return g_reader.doc.highlight_count(); }
void theos_highlight_info(int i, int *line, int *color) { g_reader.doc.highlight_info(i, line, color); }
void theos_marks_clear(void) { g_reader.doc.marks_clear(); }
void theos_set_position(int line, int row_off) { g_reader.doc.set_position(line, row_off); }
int theos_position_line(void) { return g_reader.doc.cur_line; }
int theos_position_row_off(void) { return g_reader.doc.cur_row_off; }
double theos_position_percent(void) { return g_reader.doc.position_percent(); }
int theos_goto_line(int line1) { return g_reader.goto_line(line1); }
int theos_goto_percent(double pct) { return g_reader.goto_percent(pct); }
void theos_position_save(void) { g_reader.position_save(); }
void theos_state_init(void) { g_reader.state_init(); }
const char *theos_state_dir(void) { return g_reader.state_dir; }
void theos_settings_load(void) { g_reader.settings.load(); }
void theos_settings_save(void) { g_reader.settings.save(); }
void theos_settings_defaults(void) { g_reader.settings.defaults(); }
void theos_settings_print(void) { g_reader.settings.print(); }
CPLUS_NULLABLE const char *theos_setting_get(const char *key) { return g_reader.settings.get(key); }
int theos_setting_set(const char *key, const char *value, char *err, size_t errcap) {
    return g_reader.settings.set(key, value, err, errcap);
}
int theos_library_count(void) { return g_reader.library.count; }
const char *theos_library_path(int i) { return g_reader.library.path_at(i); }
const char *theos_library_title(int i) { return g_reader.library.title_at(i); }
const char *theos_library_format(int i) { return g_reader.library.format_at(i); }
double theos_library_percent(int i) { return g_reader.library.percent_at(i); }
int theos_library_exists(int i) { return g_reader.library.exists_at(i); }
int theos_library_add(const char *path, char *err, size_t errcap) { return g_reader.library_add(path, err, errcap); }
int theos_library_remove(const char *path) { return g_reader.library.remove_entry(path); }
void theos_library_print(int recent_only, int limit) { g_reader.library.print(recent_only, limit); }
void theos_library_reload(void) { g_reader.library.reload(); }
int theos_open_library_document(int index) { return g_reader.open_library_document(index); }
int theos_import_path(const char *path, char *err, size_t errcap) { return g_reader.import_path(path, err, errcap); }
/* ====================================================================== */
/* GUI                                                                    */
/* ====================================================================== */

enum {
    TC_BG = 0, TC_FG, TC_MUTED, TC_HEADING, TC_ACCENT, TC_BAR_BG, TC_BAR_FG,
    TC_PANEL, TC_PANEL_FG, TC_SEL, TC_SEL_FG, TC_HL_Y, TC_HL_G, TC_HL_B, TC_HL_P,
    TC_BOOK, TC_BORDER
};

static const int THEME[4][17][3] = {
    /* light */
    {{246, 244, 238}, {34, 34, 40}, {110, 110, 120}, {150, 44, 38}, {30, 90, 170}, {34, 38, 48}, {232, 234, 240},
     {255, 255, 255}, {30, 30, 40}, {219, 228, 245}, {20, 20, 26}, {255, 240, 160}, {196, 240, 186}, {186, 218, 255},
     {255, 206, 230}, {205, 120, 30}, {210, 210, 218}},
    /* sepia */
    {{246, 238, 220}, {58, 46, 32}, {140, 120, 95}, {140, 72, 30}, {120, 84, 42}, {92, 70, 46}, {246, 238, 220},
     {253, 247, 232}, {58, 46, 32}, {232, 220, 192}, {40, 30, 20}, {250, 226, 150}, {190, 226, 176}, {186, 214, 244},
     {248, 200, 220}, {175, 95, 25}, {214, 198, 166}},
    /* dark */
    {{28, 30, 36}, {220, 222, 228}, {132, 136, 148}, {240, 170, 110}, {120, 180, 255}, {15, 17, 22}, {230, 232, 238},
     {40, 44, 52}, {220, 222, 228}, {58, 72, 100}, {235, 238, 245}, {86, 78, 34}, {46, 84, 56}, {48, 72, 104},
     {96, 52, 72}, {240, 170, 90}, {52, 56, 66}},
    /* night */
    {{10, 12, 18}, {156, 162, 176}, {88, 94, 110}, {142, 150, 198}, {132, 146, 255}, {4, 5, 8}, {170, 176, 192},
     {20, 24, 34}, {160, 166, 180}, {34, 42, 66}, {200, 204, 220}, {56, 52, 24}, {30, 54, 38}, {30, 46, 68},
     {62, 34, 46}, {180, 140, 90}, {28, 32, 44}}
};

static const char *THEME_NAMES[4] = {"light", "sepia", "dark", "night"};

#define CMD_OPEN_LIBRARY 1
#define CMD_FIND 2
#define CMD_FIND_NEXT 3
#define CMD_FIND_PREV 4
#define CMD_TOGGLE_PAGED 5
#define CMD_TOC 6
#define CMD_ZOOM_IN 7
#define CMD_ZOOM_OUT 8
#define CMD_ZOOM_RESET 9
#define CMD_THEME 10
#define CMD_FULLSCREEN 11
#define CMD_BOOKMARK 12
#define CMD_HIGHLIGHT 13
#define CMD_BM_NEXT 14
#define CMD_BM_PREV 15
#define CMD_MARKS 16
#define CMD_HELP 17
#define CMD_FIND_PREV_KEY 18

static volatile int g_menu_cmd = 0;

void theos_menu_dispatch(int cmd) {
    g_menu_cmd = cmd;
}

#ifdef __APPLE__
int theos_menu_take(void) {
    int c = g_menu_cmd;
    g_menu_cmd = 0;
    return c;
}
#else
static int theos_menu_take(void) {
    int c = g_menu_cmd;
    g_menu_cmd = 0;
    return c;
}
#endif

/* ---------- drawing helpers (no UI state) ---------- */

static void ui_text(cplus_gfx_window *g, int x, int y, const char *txt, int scale, const int *rgb) {
    if (g->renderer == NULL || txt == NULL) return;
    if (scale < 1) scale = 1;
    SDL_SetRenderDrawColor(g->renderer, (Uint8)rgb[0], (Uint8)rgb[1], (Uint8)rgb[2], 255);
    if (scale != 1) SDL_SetRenderScale(g->renderer, (float)scale, (float)scale);
    SDL_RenderDebugText(g->renderer, (float)x / (float)scale, (float)y / (float)scale, txt);
    if (scale != 1) SDL_SetRenderScale(g->renderer, 1.0f, 1.0f);
}


static void ui_rect(cplus_gfx_window *g, int x, int y, int w, int h, const int *rgb) {
    if (g->renderer == NULL) return;
    SDL_SetRenderDrawColor(g->renderer, (Uint8)rgb[0], (Uint8)rgb[1], (Uint8)rgb[2], 255);
    SDL_FRect r;
    r.x = (float)x;
    r.y = (float)y;
    r.w = (float)w;
    r.h = (float)h;
    SDL_RenderFillRect(g->renderer, &r);
}


static int text_cols(const char *s, int max_cols, char *out, size_t cap) {
    size_t l = strlen(s);
    if (max_cols >= 0 && l > (size_t)max_cols) l = (size_t)max_cols;
    if (l >= cap) l = cap - 1;
    memcpy(out, s, l);
    out[l] = '\0';
    return (int)l;
}


static int utf8_fold_char(const unsigned char *s, size_t avail, size_t *adv) {
    if (avail == 0) { *adv = 0; return 0; }
    if (s[0] < 0x80) { *adv = 1; return (int)s[0]; }
    size_t n = 1;
    uint32_t cp = 0;
    if ((s[0] & 0xE0) == 0xC0) { n = 2; cp = (uint32_t)(s[0] & 0x1F); }
    else if ((s[0] & 0xF0) == 0xE0) { n = 3; cp = (uint32_t)(s[0] & 0x0F); }
    else if ((s[0] & 0xF8) == 0xF0) { n = 4; cp = (uint32_t)(s[0] & 0x07); }
    else { *adv = 1; return '?'; }
    if (n > avail) { *adv = avail; return '?'; }
    for (size_t i = 1; i < n; i++) cp = (cp << 6) | (uint32_t)(s[i] & 0x3F);
    *adv = n;
    switch (cp) {
        case 0x2014: case 0x2013: case 0x2012: case 0x2010: case 0x2011: case 0x2212: return '-';
        case 0x2018: case 0x2019: return '\'';
        case 0x201C: case 0x201D: return '"';
        case 0x2026: return '.';
        case 0x2022: case 0x00B7: return '*';
        case 0x00A0: return ' ';
        case 0x00E9: return 'e';
        default: return '?';
    }
}


static int ascii_fold(const char *s, uint32_t byte_len, int max_cols, char *out, size_t cap) {
    size_t i = 0, o = 0;
    const unsigned char *u = (const unsigned char *)s;
    while (i < byte_len && (max_cols < 0 || (int)o < max_cols) && o + 1 < cap) {
        size_t adv = 0;
        int c = utf8_fold_char(u + i, byte_len - i, &adv);
        if (adv == 0) break;
        out[o++] = (char)c;
        i += adv;
    }
    out[o] = '\0';
    return (int)o;
}

/* row helpers */

static int ui_marks_total(void) {
    return theos_bookmark_count() + theos_highlight_count();
}

/* ---------- ReaderUi: window state + UI methods ---------- */

class ReaderUi {
public:

    cplus_gfx_window g;
    int win_w;
    int win_h;
    int first_row;
    int rows_pp;
    int line_h;
    int cell_w;
    int cols;
    int font_scale;
    int line_spacing;
    int theme;
    int page_mode;
    int wrap_on;
    int toc_open;
    int toc_sel;
    int lib_open;
    int lib_sel;
    int lib_scroll;
    int marks_open;
    int marks_sel;
    int help_open;
    int search_open;
    int search_dirty;
    int search_moved;
    Uint64 search_deadline;
    char query[256];
    char status[200];
    Uint64 status_until;
    int dirty_pos;
    Uint64 last_pos_save;
    int last_scan;

    ReaderUi(void) {
        memset(&this->g, 0, sizeof(this->g));
        this->win_w = 0;
        this->win_h = 0;
        this->first_row = 0;
        this->rows_pp = 0;
        this->line_h = 0;
        this->cell_w = 0;
        this->cols = 0;
        this->font_scale = 0;
        this->line_spacing = 0;
        this->theme = 0;
        this->page_mode = 0;
        this->wrap_on = 0;
        this->toc_open = 0;
        this->toc_sel = 0;
        this->lib_open = 0;
        this->lib_sel = 0;
        this->lib_scroll = 0;
        this->marks_open = 0;
        this->marks_sel = 0;
        this->help_open = 0;
        this->search_open = 0;
        this->search_dirty = 0;
        this->search_moved = 0;
        this->search_deadline = 0;
        this->query[0] = '\0';
        this->status[0] = '\0';
        this->status_until = 0;
        this->dirty_pos = 0;
        this->last_pos_save = 0;
        this->last_scan = 0;
    }

const int *theme_color(int idx) {
    int t = this->theme;
    if (t < 0 || t > 3) t = 0;
    return THEME[t][idx];
}


void ui_status(const char *msg) {
    copy_str(this->status, sizeof(this->status), msg);
    this->status_until = SDL_GetTicks() + 2600;
}


int top_line_of(int *row_off) {
    return theos_row_to_line(this->first_row, row_off);
}


void clamp_first_row() {
    uint32_t total = theos_total_rows();
    if (total == 0) {
        this->first_row = 0;
        return;
    }
    if (this->page_mode) {
        int pages = theos_page_count(this->rows_pp);
        if (pages < 1) pages = 1;
        int page = theos_page_of_row(this->first_row, this->rows_pp);
        if (page >= pages) page = pages - 1;
        this->first_row = page * this->rows_pp;
        if ((uint32_t)this->first_row >= total) {
            int last_page = pages - 1;
            if (last_page < 0) last_page = 0;
            this->first_row = last_page * this->rows_pp;
        }
    } else {
        int max_first = (int)total - this->rows_pp;
        if (max_first < 0) max_first = 0;
        if (this->first_row > max_first) this->first_row = max_first;
        if (this->first_row < 0) this->first_row = 0;
    }
}


void jump_to_line(int line) {
    if (line < 0) line = 0;
    int row = theos_line_row_index(line, 0);
    if (this->page_mode) {
        int page = theos_page_of_row(row, this->rows_pp);
        this->first_row = page * this->rows_pp;
    } else {
        this->first_row = row - (this->page_mode ? 0 : 2);
        if (this->first_row < 0) this->first_row = 0;
    }
    this->clamp_first_row();
}


void apply_layout() {
    int new_lh = (8 * this->font_scale * this->line_spacing + 50) / 100;
    if (new_lh < 8 * this->font_scale + 2) new_lh = 8 * this->font_scale + 2;
    this->line_h = new_lh;
    this->cell_w = 8 * this->font_scale;
    int avail_w = this->win_w - THEOS_MARGIN_X - THEOS_GUTTER - 8;
    int new_cols = avail_w / this->cell_w;
    if (new_cols < 24) new_cols = 24;
    this->cols = new_cols;
    int avail_h = this->win_h - THEOS_TOP_BAR - THEOS_BOTTOM_BAR - 14;
    int new_rows = avail_h / this->line_h;
    if (new_rows < 4) new_rows = 4;
    if (new_rows > 120) new_rows = 120;
    this->rows_pp = new_rows;
    theos_set_wrap(this->wrap_on ? this->cols : 0);
    this->clamp_first_row();
}


void refresh_query() {
    if (this->query[0] == '\0') {
        theos_clear_highlight();
        return;
    }
    int ro = 0;
    int top_line = this->top_line_of(&ro);
    theos_search(this->query, top_line - 1, 0);
    this->search_moved = 1;
}


void gui_open_path(const char *path) {
    if (!theos_open_ex(path, 1)) {
        char msg[260];
        snprintf(msg, sizeof(msg), "Cannot open: %s", theos_error());
        this->ui_status(msg);
        return;
    }
    this->theme = 0;
    for (int i = 0; i < 4; i++) {
        if (strcmp(g_reader.settings.theme, THEME_NAMES[i]) == 0) this->theme = i;
    }
    this->font_scale = g_reader.settings.font_scale;
    this->line_spacing = g_reader.settings.line_spacing;
    this->page_mode = g_reader.settings.page_mode;
    this->wrap_on = g_reader.settings.wrap;
    this->search_open = 0;
    this->query[0] = '\0';
    this->toc_open = 0;
    this->lib_open = 0;
    this->marks_open = 0;
    this->help_open = 0;
    theos_clear_highlight();
    int ro = 0;
    int line = theos_position_line();
    int row_off = theos_position_row_off();
    this->apply_layout();
    this->first_row = theos_line_row_index(line, row_off);
    this->clamp_first_row();
    char msg[260];
    snprintf(msg, sizeof(msg), "Opened %s", theos_title());
    this->ui_status(msg);
}


void toggle_page_mode() {
    this->page_mode = !this->page_mode;
    g_reader.settings.page_mode = this->page_mode;
    theos_settings_save();
    int ro = 0;
    int line = this->top_line_of(&ro);
    this->apply_layout();
    if (this->page_mode) {
        int row = theos_line_row_index(line, ro);
        this->first_row = theos_page_of_row(row, this->rows_pp) * this->rows_pp;
    } else {
        this->first_row = theos_line_row_index(line, ro);
    }
    this->clamp_first_row();
    this->ui_status(this->page_mode ? "Paged mode on (Left/Right turn pages)" : "Continuous scroll mode");
}


void cycle_theme() {
    this->theme = (this->theme + 1) % 4;
    copy_str(g_reader.settings.theme, sizeof(g_reader.settings.theme), THEME_NAMES[this->theme]);
    theos_settings_save();
    char msg[80];
    snprintf(msg, sizeof(msg), "Theme: %s", THEME_NAMES[this->theme]);
    this->ui_status(msg);
}


void change_zoom(int delta) {
    if (delta == 0) {
        this->font_scale = 2;
        this->line_spacing = 140;
    } else {
        int ns = this->font_scale + delta;
        if (ns < 1) ns = 1;
        if (ns > 3) ns = 3;
        this->font_scale = ns;
    }
    g_reader.settings.font_scale = this->font_scale;
    g_reader.settings.line_spacing = this->line_spacing;
    theos_settings_save();
    int ro = 0;
    int line = this->top_line_of(&ro);
    this->apply_layout();
    this->first_row = theos_line_row_index(line, ro);
    this->clamp_first_row();
    char msg[80];
    snprintf(msg, sizeof(msg), "Text size %d  spacing %d%%", this->font_scale, this->line_spacing);
    this->ui_status(msg);
}


void change_spacing(int delta) {
    int ns = this->line_spacing + delta;
    if (ns < 100) ns = 100;
    if (ns > 250) ns = 250;
    this->line_spacing = ns;
    g_reader.settings.line_spacing = ns;
    theos_settings_save();
    int ro = 0;
    int line = this->top_line_of(&ro);
    this->apply_layout();
    this->first_row = theos_line_row_index(line, ro);
    this->clamp_first_row();
    char msg[80];
    snprintf(msg, sizeof(msg), "Line spacing %d%%", this->line_spacing);
    this->ui_status(msg);
}


void page_turn(int delta) {
    if (this->page_mode) {
        int pages = theos_page_count(this->rows_pp);
        int page = theos_page_of_row(this->first_row, this->rows_pp) + delta;
        if (page < 0) page = 0;
        if (page >= pages) page = pages - 1;
        this->first_row = page * this->rows_pp;
    } else {
        this->first_row += delta * (this->rows_pp - 2);
    }
    this->clamp_first_row();
    this->dirty_pos = 1;
}


void scroll_rows(int delta) {
    if (this->page_mode) {
        int pages = theos_page_count(this->rows_pp);
        int cur = theos_page_of_row(this->first_row, this->rows_pp);
        int page = cur + delta;
        if (page < 0) page = 0;
        if (page >= pages) page = pages - 1;
        this->first_row = page * this->rows_pp;
    } else {
        this->first_row += delta;
    }
    this->clamp_first_row();
    this->dirty_pos = 1;
}


void goto_chapter(int delta) {
    int ro = 0;
    int line = this->top_line_of(&ro);
    int nc = theos_total_chapters();
    if (nc == 0) return;
    int cur = theos_chapter_of_line(line);
    int target;
    if (delta > 0) {
        if (cur < 0) target = 0;
        else if (cur + 1 < nc) target = cur + 1;
        else target = cur;
    } else {
        if (cur < 0) target = 0;
        else if (theos_chapter_line(cur) == line && cur > 0) target = cur - 1;
        else target = cur;
    }
    this->jump_to_line(theos_chapter_line(target));
    char msg[200];
    const char *ct = "";
    uint32_t cl = 0;
    theos_chapter_info(target, &ct, &cl);
    int cp = cl > 80 ? 80 : (int)cl;
    snprintf(msg, sizeof(msg), "Chapter %d/%d: %.*s", target + 1, nc, cp, ct);
    this->ui_status(msg);
}


void toggle_bookmark() {
    int ro = 0;
    int line = this->top_line_of(&ro);
    int added = theos_bookmark_toggle(line);
    char msg[120];
    snprintf(msg, sizeof(msg), "%s bookmark at line %d (%d total)", added ? "Added" : "Removed", line + 1, theos_bookmark_count());
    this->ui_status(msg);
}


void toggle_highlight(int cycle) {
    int ro = 0;
    int line = this->top_line_of(&ro);
    int cur = theos_highlight_color(line);
    if (cycle) {
        int nc = cur < 0 ? 0 : (cur + 1) % 4;
        if (cur == 3) {
            theos_highlight_remove(line);
            this->ui_status("Highlight removed");
        } else {
            theos_highlight_add(line, nc);
            char msg[80];
            snprintf(msg, sizeof(msg), "Highlight color %d", nc + 1);
            this->ui_status(msg);
        }
        return;
    }
    int on = theos_highlight_toggle(line, 0);
    char msg[120];
    snprintf(msg, sizeof(msg), "%s highlight at line %d", on ? "Added" : "Removed", line + 1);
    this->ui_status(msg);
}


void jump_bookmark(int dir) {
    int ro = 0;
    int line = this->top_line_of(&ro);
    if (theos_bookmark_count() == 0) {
        this->ui_status("No bookmarks in this document");
        return;
    }
    int target = dir > 0 ? theos_bookmark_next(line) : theos_bookmark_prev(line);
    if (target < 0) target = dir > 0 ? theos_bookmark_at_index(0) : theos_bookmark_at_index(theos_bookmark_count() - 1);
    if (target >= 0) {
        this->jump_to_line(target);
        char msg[80];
        snprintf(msg, sizeof(msg), "Bookmark line %d", target + 1);
        this->ui_status(msg);
    }
}


void jump_highlight_line() {
    int hl = theos_highlight_line();
    if (hl >= 0) {
        this->jump_to_line(hl);
    }
}


void ui_command(int cmd) {
    switch (cmd) {
        case CMD_OPEN_LIBRARY:
            theos_library_reload();
            this->lib_open = 1;
            this->lib_sel = 0;
            this->lib_scroll = 0;
            this->search_open = 0;
            this->toc_open = 0;
            this->marks_open = 0;
            this->help_open = 0;
            break;
        case CMD_FIND:
            this->search_open = 1;
            this->query[0] = '\0';
            this->search_dirty = 0;
            this->search_moved = 0;
            this->toc_open = 0;
            this->lib_open = 0;
            this->marks_open = 0;
            this->help_open = 0;
            break;
        case CMD_FIND_NEXT:
            if (this->query[0] != '\0') {
                if (this->search_moved) { this->search_moved = 0; this->jump_highlight_line(); }
                else { theos_search_step(1); this->jump_highlight_line(); }
            } else {
                this->ui_command(CMD_FIND);
            }
            break;
        case CMD_FIND_PREV:
            if (this->query[0] != '\0') {
                theos_search_step(-1);
                this->jump_highlight_line();
            }
            break;
        case CMD_TOGGLE_PAGED:
            this->toggle_page_mode();
            break;
        case CMD_TOC:
            this->toc_open = !this->toc_open;
            if (this->toc_open) {
                this->toc_sel = theos_chapter_of_line(this->top_line_of(&(int){0}));
                if (this->toc_sel < 0) this->toc_sel = 0;
                this->search_open = 0;
                this->lib_open = 0;
                this->marks_open = 0;
                this->help_open = 0;
            }
            break;
        case CMD_ZOOM_IN:
            this->change_zoom(1);
            break;
        case CMD_ZOOM_OUT:
            this->change_zoom(-1);
            break;
        case CMD_ZOOM_RESET:
            this->change_zoom(0);
            break;
        case CMD_THEME:
            this->cycle_theme();
            break;
        case CMD_FULLSCREEN: {
            SDL_Window *w = this->g.window;
            if (w != NULL) {
                Uint32 flags = SDL_GetWindowFlags(w);
                SDL_SetWindowFullscreen(w, (flags & SDL_WINDOW_FULLSCREEN) ? 0 : SDL_WINDOW_FULLSCREEN);
            }
            break;
        }
        case CMD_BOOKMARK:
            this->toggle_bookmark();
            break;
        case CMD_HIGHLIGHT:
            this->toggle_highlight(0);
            break;
        case CMD_BM_NEXT:
            this->jump_bookmark(1);
            break;
        case CMD_BM_PREV:
            this->jump_bookmark(-1);
            break;
        case CMD_MARKS:
            this->marks_open = !this->marks_open;
            this->marks_sel = 0;
            if (this->marks_open) {
                this->toc_open = 0;
                this->lib_open = 0;
                this->search_open = 0;
                this->help_open = 0;
            }
            break;
        case CMD_HELP:
            this->help_open = !this->help_open;
            if (this->help_open) {
                this->toc_open = 0;
                this->lib_open = 0;
                this->marks_open = 0;
                this->search_open = 0;
            }
            break;
        default:
            break;
    }
}


void ui_open_marks_entry(int idx) {
    int nbm = theos_bookmark_count();
    int line = -1;
    if (idx < nbm) line = theos_bookmark_at_index(idx);
    else {
        int hi = idx - nbm;
        int c = 0;
        theos_highlight_info(hi, &line, &c);
    }
    if (line >= 0) {
        this->jump_to_line(line);
        this->marks_open = 0;
    }
}

/* renders + handles events; returns 0 to quit */

void draw_ui() {
    cplus_gfx_window *g = &this->g;
    uint32_t total = theos_total_rows();
    const int *bg = this->theme_color(TC_BG);
    cplus_gfx_clear(g, (unsigned char)bg[0], (unsigned char)bg[1], (unsigned char)bg[2]);
    /* top bar */
    ui_rect(g, 0, 0, this->win_w, THEOS_TOP_BAR, this->theme_color(TC_BAR_BG));
    char line[1200];
    int total_lines = theos_total_lines();
    const int *bar_fg = this->theme_color(TC_BAR_FG);
    char titlebuf[200];
    ascii_fold(theos_title(), (uint32_t)strlen(theos_title()), 58, titlebuf, sizeof(titlebuf));
    snprintf(line, sizeof(line), "%s  [%s]", titlebuf, theos_format());
    ui_text(g, 14, 8, line, 1, bar_fg);
    int page = theos_page_of_row(this->first_row, this->rows_pp) + 1;
    int pages = theos_page_count(this->rows_pp);
    if (pages < 1) pages = 1;
    double pct = total > 0 ? 100.0 * (double)this->first_row / (double)(total > 1 ? total - 1 : 1) : 100.0;
    if (pct > 100.0) pct = 100.0;
    if (this->page_mode) snprintf(line, sizeof(line), "%d lines  Page %d/%d  %d%%  *%d  H%d", total_lines, page, pages, (int)pct, theos_bookmark_count(), theos_highlight_count());
    else {
        int tro = 0;
        int tline = total_lines > 0 ? theos_row_to_line(this->first_row, &tro) + 1 : 0;
        snprintf(line, sizeof(line), "%d / %d lines  %d%%  *%d  H%d", tline, total_lines, (int)pct, theos_bookmark_count(), theos_highlight_count());
    }
    int lw = (int)strlen(line) * 8;
    if (lw > this->win_w - 180) {
        /* compact status to keep the title readable */
        if (this->page_mode) snprintf(line, sizeof(line), "p.%d/%d %d%% *%d H%d", page, pages, (int)pct, theos_bookmark_count(), theos_highlight_count());
    }
    lw = (int)strlen(line) * 8;
    ui_text(g, this->win_w - lw - 14, 8, line, 1, bar_fg);
    if (this->page_mode) {
        /* page progress strip */
        int bar_y = THEOS_TOP_BAR - 4;
        int bar_w = this->win_w;
        ui_rect(g, 0, bar_y, bar_w, 4, this->theme_color(TC_BORDER));
        int fw = (int)((long long)bar_w * (long long)page / (long long)pages);
        ui_rect(g, 0, bar_y, fw, 4, this->theme_color(TC_ACCENT));
    }
    /* rows */
    int y0 = THEOS_TOP_BAR + 8 + (this->search_open ? 36 : 0);
    int n = theos_fill_rows(this->first_row, this->rows_pp);
    int max_visible = (this->win_h - THEOS_BOTTOM_BAR - y0 + 2) / this->line_h;
    if (max_visible < 1) max_visible = 1;
    if (n > max_visible) n = max_visible;
    int hl = theos_highlight_line();
    for (int i = 0; i < n; i++) {
        const TheosRow *r = &theos_rows()[i];
        int y = y0 + i * this->line_h;
        int hlc = theos_highlight_color(r->line);
        CPLUS_NULLABLE const int *row_bg = NULL;
        if (r->line == hl) row_bg = this->theme_color(TC_SEL);
        else if (hlc >= 0) row_bg = this->theme_color(TC_HL_Y + (hlc & 3));
        if (row_bg != NULL) ui_rect(g, 0, y - 2, this->win_w, this->line_h, row_bg);
        if (theos_bookmark_at(r->line) && r->col == 0) {
            ui_text(g, 6, y, "*", this->font_scale, this->theme_color(TC_BOOK));
        }
        if (hlc >= 0 && r->col == 0) {
            ui_text(g, 6 + 8 * this->font_scale, y, "H", this->font_scale, this->theme_color(TC_ACCENT));
        }
        ascii_fold(r->ptr, r->len, this->cols, line, sizeof(line));
        const int *fg;
        if (r->style == 2) fg = this->theme_color(TC_HEADING);
        else if (r->style == 3) fg = this->theme_color(TC_ACCENT);
        else if (r->style == 1) fg = this->theme_color(TC_MUTED);
        else fg = this->theme_color(TC_FG);
        ui_text(g, THEOS_MARGIN_X, y, line, this->font_scale, fg);
    }
    if (total == 0 || n == 0) {
        ui_text(g, THEOS_MARGIN_X, y0 + 20, "(empty document)", this->font_scale, this->theme_color(TC_MUTED));
    }
    /* search bar */
    if (this->search_open) {
        int sy = THEOS_TOP_BAR + 2;
        ui_rect(g, 0, sy, this->win_w, 34, this->theme_color(TC_PANEL));
        ui_rect(g, 0, sy + 33, this->win_w, 1, this->theme_color(TC_BORDER));
        snprintf(line, sizeof(line), "Find: %s_", this->query);
        ui_text(g, 14, sy + 10, line, 1, this->theme_color(TC_PANEL_FG));
        char m[120];
        if (this->query[0] != '\0' && theos_match_total() > 0) {
            int cur = 0;
            for (int i = 0; i < theos_match_total(); i++) if (theos_match_line(i) == hl) cur = i + 1;
            snprintf(m, sizeof(m), "match %d / %d  (Enter next, Shift+Enter prev, Esc close)", cur, theos_match_total());
        } else if (this->query[0] != '\0') {
            snprintf(m, sizeof(m), "no matches");
        } else {
            snprintf(m, sizeof(m), "type to search");
        }
        int mw = (int)strlen(m) * 8;
        ui_text(g, this->win_w - mw - 14, sy + 10, m, 1, this->theme_color(TC_MUTED));
    }
    /* toc panel */
    if (this->toc_open) {
        int pw = 360;
        int px = this->win_w - pw - 12;
        int py = THEOS_TOP_BAR + 10;
        int ph = this->win_h - py - THEOS_BOTTOM_BAR - 10;
        ui_rect(g, px, py, pw, ph, this->theme_color(TC_PANEL));
        ui_rect(g, px, py, 1, ph, this->theme_color(TC_BORDER));
        ui_text(g, px + 12, py + 8, "Contents  (Up/Down, Return, Esc)", 1, this->theme_color(TC_PANEL_FG));
        int nc = theos_total_chapters();
        int visible = (ph - 40) / 18;
        if (visible < 1) visible = 1;
        int start = this->toc_sel - visible / 2;
        if (start < 0) start = 0;
        if (start > nc - visible) start = nc - visible;
        if (start < 0) start = 0;
        for (int i = 0; i < visible && start + i < nc; i++) {
            int ci = start + i;
            int y = py + 30 + i * 18;
            if (ci == this->toc_sel) ui_rect(g, px + 6, y - 2, pw - 12, 17, this->theme_color(TC_SEL));
            const char *ct = "";
            uint32_t cl = 0;
            theos_chapter_info(ci, &ct, &cl);
            int lvl = theos_chapter_level(ci);
            if (lvl < 1) lvl = 1;
            if (lvl > 4) lvl = 4;
            char item[200];
            int maxc = (pw - 40) / 8 - (lvl - 1) * 2;
            if (maxc < 8) maxc = 8;
            ascii_fold(ct, cl, maxc, item, sizeof(item));
            ui_text(g, px + 12 + (lvl - 1) * 14, y, item, 1, this->theme_color(ci == this->toc_sel ? TC_SEL_FG : TC_PANEL_FG));
        }
        if (nc == 0) ui_text(g, px + 12, py + 34, "No chapters in this document", 1, this->theme_color(TC_MUTED));
    }
    /* library panel */
    if (this->lib_open) {
        int pw = 760;
        if (pw > this->win_w - 40) pw = this->win_w - 40;
        int ph = 500;
        if (ph > this->win_h - 60) ph = this->win_h - 60;
        int px = (this->win_w - pw) / 2;
        int py = (this->win_h - ph) / 2;
        ui_rect(g, px - 2, py - 2, pw + 4, ph + 4, this->theme_color(TC_BORDER));
        ui_rect(g, px, py, pw, ph, this->theme_color(TC_PANEL));
        int nl = theos_library_count();
        char header[160];
        snprintf(header, sizeof(header), "Library  (%d documents)  Up/Down, Return open, Esc close", nl);
        ui_text(g, px + 14, py + 10, header, 1, this->theme_color(TC_PANEL_FG));
        int visible = (ph - 46) / 44;
        if (visible < 1) visible = 1;
        if (this->lib_sel < this->lib_scroll) this->lib_scroll = this->lib_sel;
        if (this->lib_sel >= this->lib_scroll + visible) this->lib_scroll = this->lib_sel - visible + 1;
        if (this->lib_scroll > nl - visible) this->lib_scroll = nl - visible;
        if (this->lib_scroll < 0) this->lib_scroll = 0;
        for (int i = 0; i < visible && this->lib_scroll + i < nl; i++) {
            int idx = this->lib_scroll + i;
            int y = py + 36 + i * 44;
            int sel = (idx == this->lib_sel);
            if (sel) ui_rect(g, px + 8, y - 4, pw - 16, 40, this->theme_color(TC_SEL));
            char tbuf[200];
            ascii_fold(theos_library_title(idx), (uint32_t)strlen(theos_library_title(idx)), 70, tbuf, sizeof(tbuf));
            const int *tfg = this->theme_color(sel ? TC_SEL_FG : TC_PANEL_FG);
            ui_text(g, px + 16, y, tbuf, 1, tfg);
            char sub[600];
            snprintf(sub, sizeof(sub), "%s  %.0f%%%s", theos_library_format(idx), theos_library_percent(idx),
                     theos_library_exists(idx) ? "" : "  [missing]");
            ui_text(g, px + 16, y + 15, sub, 1, this->theme_color(sel ? TC_SEL_FG : TC_MUTED));
            char pbuf[600];
            ascii_fold(theos_library_path(idx), (uint32_t)strlen(theos_library_path(idx)), (pw - 40) / 8, pbuf, sizeof(pbuf));
            ui_text(g, px + 16, y + 28, pbuf, 1, this->theme_color(sel ? TC_SEL_FG : TC_MUTED));
        }
        if (nl == 0) ui_text(g, px + 16, py + 46, "No documents yet. Open a file with theos-reader <file>.", 1, this->theme_color(TC_MUTED));
    }
    /* marks panel */
    if (this->marks_open) {
        int pw = 360;
        int px = this->win_w - pw - 12;
        int py = THEOS_TOP_BAR + 10;
        int ph = this->win_h - py - THEOS_BOTTOM_BAR - 10;
        ui_rect(g, px, py, pw, ph, this->theme_color(TC_PANEL));
        ui_rect(g, px, py, 1, ph, this->theme_color(TC_BORDER));
        int nbm = theos_bookmark_count();
        int nhl = theos_highlight_count();
        char header[120];
        snprintf(header, sizeof(header), "Bookmarks %d  Highlights %d  (Return, Esc)", nbm, nhl);
        ui_text(g, px + 12, py + 8, header, 1, this->theme_color(TC_PANEL_FG));
        int totalm = nbm + nhl;
        int visible = (ph - 40) / 20;
        if (visible < 1) visible = 1;
        int start = this->marks_sel - visible / 2;
        if (start < 0) start = 0;
        if (start > totalm - visible) start = totalm - visible;
        if (start < 0) start = 0;
        for (int i = 0; i < visible && start + i < totalm; i++) {
            int idx = start + i;
            int y = py + 30 + i * 20;
            if (idx == this->marks_sel) ui_rect(g, px + 6, y - 2, pw - 12, 18, this->theme_color(TC_SEL));
            int ln = -1;
            int color = -1;
            char label[220];
            if (idx < nbm) {
                ln = theos_bookmark_at_index(idx);
                snprintf(label, sizeof(label), "* Bookmark  line %d", ln + 1);
            } else {
                theos_highlight_info(idx - nbm, &ln, &color);
                snprintf(label, sizeof(label), "H Highlight %d  line %d", color + 1, ln + 1);
            }
            ui_text(g, px + 12, y, label, 1, this->theme_color(idx == this->marks_sel ? TC_SEL_FG : TC_PANEL_FG));
        }
        if (totalm == 0) ui_text(g, px + 12, py + 34, "No bookmarks or highlights yet (b / h)", 1, this->theme_color(TC_MUTED));
    }
    /* help overlay */
    if (this->help_open) {
        int pw = 700;
        if (pw > this->win_w - 40) pw = this->win_w - 40;
        int ph = 470;
        if (ph > this->win_h - 40) ph = this->win_h - 40;
        int px = (this->win_w - pw) / 2;
        int py = (this->win_h - ph) / 2;
        ui_rect(g, px - 2, py - 2, pw + 4, ph + 4, this->theme_color(TC_BORDER));
        ui_rect(g, px, py, pw, ph, this->theme_color(TC_PANEL));
        const char *lines[] = {
            "Keyboard shortcuts",
            "",
            "Space / PgDn / j / Down     next page / line",
            "Shift+Space / PgUp / k / Up previous page / line",
            "g / Home  top          G / End  bottom",
            "n / p                        next / previous chapter",
            "t (Cmd+T)                    contents",
            "o (Cmd+O)                    library",
            "/ or Cmd+F                   find in document",
            "Enter / Shift+Enter          next / previous match",
            "b (Cmd+B)                    toggle bookmark",
            "[ / ]                        previous / next bookmark",
            "B (Shift+Cmd+B)              bookmarks & highlights",
            "h / H                        toggle / cycle highlight",
            "+ / - / Cmd+0                text size / reset",
            ", / .                        line spacing",
            "P (Cmd+P)                    paged reading mode",
            "c (Shift+Cmd+T)              cycle theme",
            "F11 / Ctrl+Cmd+F             full screen",
            "Esc                          close panel / quit",
            "Cmd+Q                        quit    Cmd+W  close window"
        };
        int nl = (int)(sizeof(lines) / sizeof(lines[0]));
        for (int i = 0; i < nl && 14 + i * 17 < ph - 8; i++) {
            ui_text(g, px + 16, py + 12 + i * 17, lines[i], 1, this->theme_color(i == 0 ? TC_HEADING : TC_PANEL_FG));
        }
    }
    /* status / shortcut bar */
    ui_rect(g, 0, this->win_h - THEOS_BOTTOM_BAR, this->win_w, THEOS_BOTTOM_BAR, this->theme_color(TC_BAR_BG));
    if (this->status[0] != '\0' && SDL_GetTicks() < this->status_until) {
        ui_text(g, 10, this->win_h - THEOS_BOTTOM_BAR + 8, this->status, 1, this->theme_color(TC_BAR_FG));
    } else {
        ui_text(g, 10, this->win_h - THEOS_BOTTOM_BAR + 8,
                "Space/PgDn next  / find  t contents  b bookmark  h highlight  o library  P paged  +/- size  c theme  F1 help",
                1, this->theme_color(TC_BAR_FG));
    }
    cplus_gfx_present(g);
}


int ui_lib_activate() {
    if (this->lib_sel < 0 || this->lib_sel >= theos_library_count()) return 0;
    char path[1024];
    copy_str(path, sizeof(path), theos_library_path(this->lib_sel));
    int ok = theos_open_library_document(this->lib_sel);
    if (!ok) {
        char msg[260];
        snprintf(msg, sizeof(msg), "Cannot open: %s", theos_error());
        this->ui_status(msg);
        theos_library_reload();
        return 0;
    }
    char opened[1024];
    copy_str(opened, sizeof(opened), path);
    this->lib_open = 0;
    this->search_open = 0;
    this->query[0] = '\0';
    this->toc_open = 0;
    this->marks_open = 0;
    this->help_open = 0;
    theos_clear_highlight();
    this->first_row = 0;
    this->apply_layout();
    int ro = 0;
    (void)ro;
    this->first_row = theos_line_row_index(theos_position_line(), theos_position_row_off());
    this->clamp_first_row();
    char msg[260];
    snprintf(msg, sizeof(msg), "Opened %s", theos_title());
    this->ui_status(msg);
    return 1;
}


void handle_key(SDL_Keycode key, Uint16 mod, int *running) {
    int cmd_mod = ((mod & SDL_KMOD_GUI) != 0) || ((mod & SDL_KMOD_CTRL) != 0);
    int shift = (mod & SDL_KMOD_SHIFT) != 0;
    if (this->search_open) {
        if (key == SDLK_ESCAPE) {
            this->search_open = 0;
            this->query[0] = '\0';
            theos_clear_highlight();
            return;
        }
        if (key == SDLK_BACKSPACE) {
            size_t l = strlen(this->query);
            if (l > 0) {
                this->query[l - 1] = '\0';
                this->search_dirty = 1;
                this->search_deadline = SDL_GetTicks() + 120;
            }
            return;
        }
        if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (this->query[0] != '\0') {
                if (this->search_dirty) {
                    this->refresh_query();
                    this->search_dirty = 0;
                    this->search_moved = 0;
                    this->jump_highlight_line();
                } else if (this->search_moved) {
                    this->search_moved = 0;
                    this->jump_highlight_line();
                } else {
                    theos_search_step(shift ? -1 : 1);
                    this->jump_highlight_line();
                }
            }
            return;
        }
        if (cmd_mod && key == SDLK_F) {
            this->query[0] = '\0';
            this->search_dirty = 0;
            theos_clear_highlight();
            return;
        }
        return;
    }
    if (cmd_mod) {
        if (key == SDLK_F) this->ui_command(shift ? CMD_FIND_PREV : CMD_FIND);
        else if (key == SDLK_G) this->ui_command(shift ? CMD_FIND_PREV : CMD_FIND_NEXT);
        else if (key == SDLK_P) this->ui_command(CMD_TOGGLE_PAGED);
        else if (key == SDLK_T) this->ui_command(shift ? CMD_THEME : CMD_TOC);
        else if (key == SDLK_O) this->ui_command(CMD_OPEN_LIBRARY);
        else if (key == SDLK_B) this->ui_command(shift ? CMD_MARKS : CMD_BOOKMARK);
        else if (key == SDLK_H) this->ui_command(CMD_HIGHLIGHT);
        else if (key == SDLK_EQUALS || key == SDLK_PLUS || key == SDLK_KP_PLUS) this->ui_command(CMD_ZOOM_IN);
        else if (key == SDLK_MINUS || key == SDLK_KP_MINUS) this->ui_command(CMD_ZOOM_OUT);
        else if (key == SDLK_0 || key == SDLK_KP_0) this->ui_command(CMD_ZOOM_RESET);
        else if (key == SDLK_RIGHTBRACKET) this->ui_command(CMD_BM_NEXT);
        else if (key == SDLK_LEFTBRACKET) this->ui_command(CMD_BM_PREV);
        else if (key == SDLK_SLASH) this->ui_command(CMD_HELP);
        else if (key == SDLK_F && (mod & SDL_KMOD_CTRL)) this->ui_command(CMD_FULLSCREEN);
        else if (key == SDLK_W) *running = 0;
        else if (key == SDLK_Q) *running = 0;
        return;
    }
    if (key == SDLK_F11 || (key == SDLK_F && (mod & SDL_KMOD_CTRL))) {
        this->ui_command(CMD_FULLSCREEN);
        return;
    }
    if (this->toc_open) {
        int nc = theos_total_chapters();
        if (key == SDLK_ESCAPE || key == SDLK_T) this->toc_open = 0;
        else if (key == SDLK_DOWN) { if (this->toc_sel + 1 < nc) this->toc_sel++; }
        else if (key == SDLK_UP) { if (this->toc_sel > 0) this->toc_sel--; }
        else if (key == SDLK_PAGEDOWN) { this->toc_sel += 10; if (this->toc_sel >= nc) this->toc_sel = nc > 0 ? nc - 1 : 0; }
        else if (key == SDLK_PAGEUP) { this->toc_sel -= 10; if (this->toc_sel < 0) this->toc_sel = 0; }
        else if (key == SDLK_HOME) this->toc_sel = 0;
        else if (key == SDLK_END) this->toc_sel = nc > 0 ? nc - 1 : 0;
        else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (nc > 0) this->jump_to_line(theos_chapter_line(this->toc_sel));
            this->toc_open = 0;
            this->dirty_pos = 1;
        }
        return;
    }
    if (this->lib_open) {
        int nl = theos_library_count();
        if (key == SDLK_ESCAPE || key == SDLK_O) this->lib_open = 0;
        else if (key == SDLK_DOWN) { if (this->lib_sel + 1 < nl) this->lib_sel++; }
        else if (key == SDLK_UP) { if (this->lib_sel > 0) this->lib_sel--; }
        else if (key == SDLK_HOME) this->lib_sel = 0;
        else if (key == SDLK_END) this->lib_sel = nl > 0 ? nl - 1 : 0;
        else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) { if (this->ui_lib_activate()) this->dirty_pos = 1; }
        return;
    }
    if (this->marks_open) {
        int totalm = ui_marks_total();
        if (key == SDLK_ESCAPE || (key == SDLK_B && shift)) this->marks_open = 0;
        else if (key == SDLK_DOWN) { if (this->marks_sel + 1 < totalm) this->marks_sel++; }
        else if (key == SDLK_UP) { if (this->marks_sel > 0) this->marks_sel--; }
        else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) { if (totalm > 0) this->ui_open_marks_entry(this->marks_sel); this->dirty_pos = 1; }
        return;
    }
    if (this->help_open) {
        if (key == SDLK_ESCAPE || key == SDLK_F1) this->help_open = 0;
        return;
    }
    switch (key) {
        case SDLK_ESCAPE: *running = 0; break;
        case SDLK_PAGEDOWN: this->page_turn(1); break;
        case SDLK_PAGEUP: this->page_turn(-1); break;
        case SDLK_SPACE:
            if (shift) this->page_turn(-1);
            else this->page_turn(1);
            break;
        case SDLK_DOWN: this->scroll_rows(1); break;
        case SDLK_UP: this->scroll_rows(-1); break;
        case SDLK_J: this->scroll_rows(1); break;
        case SDLK_K: this->scroll_rows(-1); break;
        case SDLK_HOME: this->first_row = 0; this->dirty_pos = 1; break;
        case SDLK_G:
            if (shift) {
                this->first_row = (int)theos_total_rows() - this->rows_pp;
                this->clamp_first_row();
            } else {
                this->first_row = 0;
            }
            this->dirty_pos = 1;
            break;
        case SDLK_END:
            this->first_row = (int)theos_total_rows() - this->rows_pp;
            this->clamp_first_row();
            this->dirty_pos = 1;
            break;
        case SDLK_RIGHT:
            if (this->page_mode) this->page_turn(1);
            break;
        case SDLK_LEFT:
            if (this->page_mode) this->page_turn(-1);
            break;
        case SDLK_N: this->goto_chapter(1); this->dirty_pos = 1; break;
        case SDLK_P: this->goto_chapter(-1); this->dirty_pos = 1; break;
        case SDLK_T: this->ui_command(CMD_TOC); break;
        case SDLK_SLASH: this->ui_command(CMD_FIND); break;
        case SDLK_O: this->ui_command(CMD_OPEN_LIBRARY); break;
        case SDLK_B: this->ui_command(shift ? CMD_MARKS : CMD_BOOKMARK); break;
        case SDLK_H: this->toggle_highlight(shift ? 1 : 0); break;
        case SDLK_LEFTBRACKET: this->ui_command(CMD_BM_PREV); this->dirty_pos = 1; break;
        case SDLK_RIGHTBRACKET: this->ui_command(CMD_BM_NEXT); this->dirty_pos = 1; break;
        case SDLK_EQUALS:
        case SDLK_PLUS:
        case SDLK_KP_PLUS: this->change_zoom(1); break;
        case SDLK_MINUS:
        case SDLK_KP_MINUS: this->change_zoom(-1); break;
        case SDLK_COMMA: this->change_spacing(-10); break;
        case SDLK_PERIOD: this->change_spacing(10); break;
        case SDLK_C: this->cycle_theme(); break;
        case SDLK_F1: this->ui_command(CMD_HELP); break;
        default:
            /* P uppercase toggles paged mode when shift is held */
            if (key == SDLK_P && shift) this->ui_command(CMD_TOGGLE_PAGED);
            break;
    }
}


void handle_mouse_down(float mx, float my) {
    int x = (int)mx;
    int y = (int)my;
    if (this->help_open) {
        this->help_open = 0;
        return;
    }
    if (this->toc_open) {
        int pw = 360;
        int px = this->win_w - pw - 12;
        int py = THEOS_TOP_BAR + 10;
        int ph = this->win_h - py - THEOS_BOTTOM_BAR - 10;
        if (x < px || x > px + pw || y < py || y > py + ph) {
            this->toc_open = 0;
            return;
        }
        int nc = theos_total_chapters();
        int visible = (ph - 40) / 18;
        if (visible < 1) visible = 1;
        int start = this->toc_sel - visible / 2;
        if (start < 0) start = 0;
        if (start > nc - visible) start = nc - visible;
        if (start < 0) start = 0;
        int row = (y - (py + 30) + 2) / 18;
        if (row >= 0 && row < visible && start + row < nc) {
            this->toc_sel = start + row;
            this->jump_to_line(theos_chapter_line(this->toc_sel));
            this->toc_open = 0;
            this->dirty_pos = 1;
        }
        return;
    }
    if (this->lib_open) {
        int pw = 760;
        if (pw > this->win_w - 40) pw = this->win_w - 40;
        int ph = 500;
        if (ph > this->win_h - 60) ph = this->win_h - 60;
        int px = (this->win_w - pw) / 2;
        int py = (this->win_h - ph) / 2;
        if (x < px || x > px + pw || y < py || y > py + ph) {
            this->lib_open = 0;
            return;
        }
        int visible = (ph - 46) / 44;
        if (visible < 1) visible = 1;
        int row = (y - (py + 36) + 4) / 44;
        if (row >= 0 && row < visible && this->lib_scroll + row < theos_library_count()) {
            this->lib_sel = this->lib_scroll + row;
            this->ui_lib_activate();
        }
        return;
    }
    if (this->marks_open) {
        int pw = 360;
        int px = this->win_w - pw - 12;
        int py = THEOS_TOP_BAR + 10;
        int ph = this->win_h - py - THEOS_BOTTOM_BAR - 10;
        if (x < px || x > px + pw || y < py || y > py + ph) {
            this->marks_open = 0;
            return;
        }
        int totalm = ui_marks_total();
        int visible = (ph - 40) / 20;
        if (visible < 1) visible = 1;
        int start = this->marks_sel - visible / 2;
        if (start < 0) start = 0;
        if (start > totalm - visible) start = totalm - visible;
        if (start < 0) start = 0;
        int row = (y - (py + 30) + 2) / 20;
        if (row >= 0 && row < visible && start + row < totalm) {
            this->marks_sel = start + row;
            this->ui_open_marks_entry(this->marks_sel);
            this->dirty_pos = 1;
        }
        return;
    }
}



void apply_demo_actions(const char *spec) {
    if (spec == NULL || spec[0] == '\0') return;
    char buf[1024];
    copy_str(buf, sizeof(buf), spec);
    char *p = buf;
    while (p != NULL && *p != '\0') {
        char *next = strchr(p, ';');
        if (next != NULL) *next = '\0';
        if (strcmp(p, "toc") == 0) this->ui_command(CMD_TOC);
        else if (strcmp(p, "library") == 0) this->ui_command(CMD_OPEN_LIBRARY);
        else if (strcmp(p, "marks") == 0) this->ui_command(CMD_MARKS);
        else if (strcmp(p, "help") == 0) this->ui_command(CMD_HELP);
        else if (strcmp(p, "paged") == 0) { if (!this->page_mode) this->toggle_page_mode(); }
        else if (strcmp(p, "bookmark") == 0) this->toggle_bookmark();
        else if (strcmp(p, "highlight") == 0) this->toggle_highlight(0);
        else if (strncmp(p, "find:", 5) == 0) {
            this->ui_command(CMD_FIND);
            copy_str(this->query, sizeof(this->query), p + 5);
            this->search_dirty = 0;
            this->refresh_query();
        } else if (strncmp(p, "theme:", 6) == 0) {
            for (int i = 0; i < 4; i++) {
                if (strcmp(p + 6, THEME_NAMES[i]) == 0) {
                    this->theme = i;
                    copy_str(g_reader.settings.theme, sizeof(g_reader.settings.theme), THEME_NAMES[i]);
                }
            }
            theos_settings_save();
        } else if (strncmp(p, "font:", 5) == 0) {
            int n = atoi(p + 5);
            if (n >= 1 && n <= 3) { this->font_scale = n; g_reader.settings.font_scale = n; theos_settings_save(); this->apply_layout(); }
        } else if (strncmp(p, "spacing:", 8) == 0) {
            int n = atoi(p + 8);
            if (n >= 100 && n <= 250) { this->line_spacing = n; g_reader.settings.line_spacing = n; theos_settings_save(); this->apply_layout(); }
        } else if (strncmp(p, "goto:", 5) == 0) {
            this->jump_to_line(atoi(p + 5) - 1);
        } else if (strncmp(p, "select:", 7) == 0) {
            int n = atoi(p + 7);
            if (this->toc_open) this->toc_sel = n;
            if (this->lib_open) this->lib_sel = n;
            if (this->marks_open) this->marks_sel = n;
        } else if (strcmp(p, "next") == 0) {
            this->page_turn(1);
        } else if (strcmp(p, "jumpmatch") == 0 || strcmp(p, "enter") == 0) {
            if (this->query[0] != '\0') {
                if (this->search_moved) { this->search_moved = 0; this->jump_highlight_line(); }
                else { theos_search_step(1); this->jump_highlight_line(); }
            }
        } else if (strcmp(p, "paged") == 0 || strcmp(p, "pages:on") == 0) {
            if (!this->page_mode) this->toggle_page_mode();
        } else if (strcmp(p, "pages:off") == 0) {
            if (this->page_mode) this->toggle_page_mode();
        }
        if (next == NULL) break;
        p = next + 1;
    }
}
};

static CPLUS_NULLABLE const char *g_gui_shot_path = NULL;
static CPLUS_NULLABLE const char *g_gui_actions = NULL;

int theos_run_gui(const char *path) {
    theos_state_init();
    ReaderUi ui;
    ui.font_scale = g_reader.settings.font_scale;
    ui.line_spacing = g_reader.settings.line_spacing;
    ui.page_mode = g_reader.settings.page_mode;
    ui.wrap_on = g_reader.settings.wrap;
    ui.theme = 0;
    for (int i = 0; i < 4; i++) {
        if (strcmp(g_reader.settings.theme, THEME_NAMES[i]) == 0) ui.theme = i;
    }
    if (!theos_open_ex(path, 1)) {
        fprintf(stderr, "theos-reader: cannot open %s: %s\n", path, theos_error());
        return 2;
    }
    int win_w = g_reader.settings.window_w;
    int win_h = g_reader.settings.window_h;
    if (win_w < 480) win_w = 480;
    if (win_h < 320) win_h = 320;
    if (!cplus_gfx_open(&ui.g, "theos-reader", win_w, win_h)) {
        fprintf(stderr, "theos-reader: cannot open window (SDL3 video unavailable)\n");
        theos_close();
        return 1;
    }
    SDL_Window *win = ui.g.window;
    SDL_SetWindowMinimumSize(win, 520, 360);
    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    if (g_reader.settings.window_x >= 0 && g_reader.settings.window_y >= 0) {
        SDL_Rect bounds;
        bounds.x = 0; bounds.y = 0; bounds.w = 1440; bounds.h = 900;
        SDL_DisplayID did = SDL_GetDisplayForWindow(win);
        if (did != 0) SDL_GetDisplayUsableBounds(did, &bounds);
        int px = g_reader.settings.window_x;
        int py = g_reader.settings.window_y;
        if (px < bounds.x - 80) px = bounds.x + 20;
        if (py < bounds.y - 40) py = bounds.y + 20;
        if (px > bounds.x + bounds.w - 160) px = bounds.x + bounds.w - 160;
        if (py > bounds.y + bounds.h - 120) py = bounds.y + bounds.h - 120;
        SDL_SetWindowPosition(win, px, py);
    }
    if (g_reader.settings.window_maximized) SDL_MaximizeWindow(win);
    SDL_StartTextInput(win);
#ifdef __APPLE__
    theos_install_menu();
#endif
    SDL_GetWindowSize(win, &ui.win_w, &ui.win_h);
    if (ui.win_w <= 0) ui.win_w = win_w;
    if (ui.win_h <= 0) ui.win_h = win_h;
    ui.apply_layout();
    ui.first_row = theos_line_row_index(theos_position_line(), theos_position_row_off());
    ui.clamp_first_row();
    ui.dirty_pos = 0;
    ui.last_pos_save = SDL_GetTicks();
    int running = 1;
    if (g_gui_actions != NULL) {
        ui.apply_demo_actions(g_gui_actions);
        int ro2 = 0;
        int tl2 = ui.top_line_of(&ro2);
        theos_set_position(tl2, ro2);
    }
    if (g_gui_shot_path != NULL) {
        for (int f = 0; f < 4; f++) {
            ui.draw_ui();
            SDL_Delay(30);
        }
        int shot_ok = cplus_gfx_screenshot(&ui.g, g_gui_shot_path);
        if (!shot_ok) fprintf(stderr, "theos-reader: screenshot failed: %s\n", SDL_GetError());
        running = 0;
    }
    while (running) {
        int mcmd = theos_menu_take();
        if (mcmd != 0) {
            if (mcmd == CMD_FIND_PREV_KEY) ui.ui_command(CMD_FIND_PREV);
            else ui.ui_command(mcmd);
        }
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_WINDOW_RESIZED || ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                int nw = 0, nh = 0;
                SDL_GetWindowSize(win, &nw, &nh);
                if (nw > 0 && nh > 0 && (nw != ui.win_w || nh != ui.win_h)) {
                    int ro = 0;
                    int line = ui.top_line_of(&ro);
                    ui.win_w = nw;
                    ui.win_h = nh;
                    ui.apply_layout();
                    ui.first_row = theos_line_row_index(line, ro);
                    ui.clamp_first_row();
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                if (ui.search_open && ev.text.text != NULL) {
                    size_t l = strlen(ui.query);
                    size_t tl = strlen(ev.text.text);
                    if (l + tl < sizeof(ui.query) - 1) {
                        strcat(ui.query, ev.text.text);
                        ui.search_dirty = 1;
                        ui.search_deadline = SDL_GetTicks() + 120;
                    }
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                ui.handle_key(ev.key.key, ev.key.mod, &running);
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (ev.button.button == SDL_BUTTON_LEFT) ui.handle_mouse_down(ev.button.x, ev.button.y);
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                int dy = (int)(ev.wheel.y * (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f));
                if (dy != 0 && !ui.toc_open && !ui.lib_open && !ui.marks_open && !ui.help_open) {
                    ui.scroll_rows(-dy * 3);
                }
            }
        }
        Uint64 now = SDL_GetTicks();
        if (ui.search_dirty && now >= ui.search_deadline) {
            ui.search_dirty = 0;
            ui.refresh_query();
        }
        int ro = 0;
        int top_line = ui.top_line_of(&ro);
        if (top_line != theos_position_line() || ro != theos_position_row_off()) {
            theos_set_position(top_line, ro);
            ui.dirty_pos = 1;
        }
        if (ui.dirty_pos && now - ui.last_pos_save > 1000) {
            theos_position_save();
            ui.dirty_pos = 0;
            ui.last_pos_save = now;
        }
        ui.draw_ui();
        SDL_Delay(12);
    }
    /* persist reading position, settings and window state */
    theos_position_save();
    if (win != NULL) {
        Uint32 flags = SDL_GetWindowFlags(win);
        int is_max = (flags & SDL_WINDOW_MAXIMIZED) != 0;
        int is_full = (flags & SDL_WINDOW_FULLSCREEN) != 0;
        if (!is_max && !is_full) {
            int wx = 0, wy = 0, ww = 0, wh = 0;
            SDL_GetWindowPosition(win, &wx, &wy);
            SDL_GetWindowSize(win, &ww, &wh);
            if (ww > 0 && wh > 0) {
                g_reader.settings.window_x = wx;
                g_reader.settings.window_y = wy;
                g_reader.settings.window_w = ww;
                g_reader.settings.window_h = wh;
            }
        }
        g_reader.settings.window_maximized = (is_max || is_full) ? 1 : 0;
    }
    theos_settings_save();
    cplus_gfx_close(&ui.g);
    theos_close();
    return 0;
}

/* ====================================================================== */
/* CLI                                                                    */
/* ====================================================================== */

static int parse_line_arg(const char *s) {
    if (s == NULL) return 0;
    return atoi(s);
}

static void usage(void) {
    printf("theos-reader " THEOS_VERSION " - fast desktop reader (text, Markdown, HTML, EPUB)\n");
    printf("usage: theos-reader <file> [options]\n");
    printf("       theos-reader --library | --recent [N] | --import <file|dir>\n");
    printf("       theos-reader --settings | --get <key> | --set key=value\n");
    printf("       theos-reader --selftest [file] | --version | --help\n\n");
    printf("Reading:\n");
    printf("  --stats                         bytes / lines / chapters / format / title\n");
    printf("  --chapters                      chapter list: line<TAB>title (0-based line)\n");
    printf("  --toc                           table of contents: line<TAB>level<TAB>title\n");
    printf("  --search <term>                 match lines (1-based), case-insensitive\n");
    printf("  --pages [--page-size R] [--page-cols C]      total page count\n");
    printf("  --page <n> [--page-size R] [--page-cols C]   render page n (1-based)\n");
    printf("  --goto <line|N%%>                jump to 1-based line or percent, persist\n");
    printf("  --position                      show saved reading position\n");
    printf("  --bookmark-add <line>           add bookmark (1-based, persisted)\n");
    printf("  --bookmark-remove <line>        remove bookmark\n");
    printf("  --bookmark-toggle <line>        toggle bookmark\n");
    printf("  --bookmarks                     list bookmarks: line<TAB>text\n");
    printf("  --highlight-add <line> [color]  highlight (color: yellow|green|blue|pink)\n");
    printf("  --highlight-remove <line>       remove highlight\n");
    printf("  --highlights                    list highlights: line<TAB>color<TAB>text\n");
    printf("  --clear-marks                   clear bookmarks and highlights\n");
    printf("  --no-restore                    ignore saved reading position\n");
    printf("  --bench-scroll [N]              frame layout timing (default 20000)\n");
    printf("  --bench-open                    open + index timing\n");
    printf("  --gui-shot <out.bmp> [--actions a;b]   render UI state to a BMP capture\n\n");
    printf("State (stored in $THEOS_STATE_DIR or ~/.config/theos-reader):\n");
    printf("  --library                       recent documents with progress\n");
    printf("  --recent [N]                    paths of N most recent documents\n");
    printf("  --library-remove <path>         remove a document from the library\n");
    printf("  --import <file|dir>             validate and add to the library\n");
    printf("  --settings                      print persisted settings\n");
    printf("  --get <key>                     print one setting\n");
    printf("  --set <key>=<value>             change a setting\n");
    printf("  --reset-settings                restore defaults\n");
}

class Cli {
public:


    const char *file;
    int do_stats;
    int do_chapters;
    int do_toc;
    int do_selftest;
    int do_bench;
    int bench_frames;
    int do_bench_open;
    const char *search;
    int do_page;
    int page_no;
    int page_size;
    int page_cols;
    int do_pages;
    const char *goto_spec;
    int do_position;
    int no_restore;
    int bm_add;
    int bm_remove;
    int bm_toggle;
    int bm_list;
    int hl_add;
    const char *hl_color;
    int hl_remove;
    int hl_list;
    int clear_marks;
    int do_settings;
    int do_get;
    const char *get_key;
    int do_set;
    const char *set_kv;
    int do_reset_settings;
    int do_library;
    int do_recent;
    int recent_limit;
    int do_library_remove;
    const char *library_remove_path;
    int do_import;
    const char *import_paths[64];
    int n_import;
    int do_help;
    int do_version;
    const char *gui_shot;
    const char *gui_actions;


    Cli(void) {

        this->file = NULL;
        this->do_stats = 0;
        this->do_chapters = 0;
        this->do_toc = 0;
        this->do_selftest = 0;
        this->do_bench = 0;
        this->bench_frames = 0;
        this->do_bench_open = 0;
        this->search = NULL;
        this->do_page = 0;
        this->page_no = 0;
        this->page_size = 0;
        this->page_cols = 0;
        this->do_pages = 0;
        this->goto_spec = NULL;
        this->do_position = 0;
        this->no_restore = 0;
        this->bm_add = 0;
        this->bm_remove = 0;
        this->bm_toggle = 0;
        this->bm_list = 0;
        this->hl_add = 0;
        this->hl_color = NULL;
        this->hl_remove = 0;
        this->hl_list = 0;
        this->clear_marks = 0;
        this->do_settings = 0;
        this->do_get = 0;
        this->get_key = NULL;
        this->do_set = 0;
        this->set_kv = NULL;
        this->do_reset_settings = 0;
        this->do_library = 0;
        this->do_recent = 0;
        this->recent_limit = 0;
        this->do_library_remove = 0;
        this->library_remove_path = NULL;
        this->do_import = 0;
        this->import_paths[0] = NULL;
        this->import_paths[1] = NULL;
        this->import_paths[2] = NULL;
        this->import_paths[3] = NULL;
        this->import_paths[4] = NULL;
        this->import_paths[5] = NULL;
        this->import_paths[6] = NULL;
        this->import_paths[7] = NULL;
        this->import_paths[8] = NULL;
        this->import_paths[9] = NULL;
        this->import_paths[10] = NULL;
        this->import_paths[11] = NULL;
        this->import_paths[12] = NULL;
        this->import_paths[13] = NULL;
        this->import_paths[14] = NULL;
        this->import_paths[15] = NULL;
        this->import_paths[16] = NULL;
        this->import_paths[17] = NULL;
        this->import_paths[18] = NULL;
        this->import_paths[19] = NULL;
        this->import_paths[20] = NULL;
        this->import_paths[21] = NULL;
        this->import_paths[22] = NULL;
        this->import_paths[23] = NULL;
        this->import_paths[24] = NULL;
        this->import_paths[25] = NULL;
        this->import_paths[26] = NULL;
        this->import_paths[27] = NULL;
        this->import_paths[28] = NULL;
        this->import_paths[29] = NULL;
        this->import_paths[30] = NULL;
        this->import_paths[31] = NULL;
        this->import_paths[32] = NULL;
        this->import_paths[33] = NULL;
        this->import_paths[34] = NULL;
        this->import_paths[35] = NULL;
        this->import_paths[36] = NULL;
        this->import_paths[37] = NULL;
        this->import_paths[38] = NULL;
        this->import_paths[39] = NULL;
        this->import_paths[40] = NULL;
        this->import_paths[41] = NULL;
        this->import_paths[42] = NULL;
        this->import_paths[43] = NULL;
        this->import_paths[44] = NULL;
        this->import_paths[45] = NULL;
        this->import_paths[46] = NULL;
        this->import_paths[47] = NULL;
        this->import_paths[48] = NULL;
        this->import_paths[49] = NULL;
        this->import_paths[50] = NULL;
        this->import_paths[51] = NULL;
        this->import_paths[52] = NULL;
        this->import_paths[53] = NULL;
        this->import_paths[54] = NULL;
        this->import_paths[55] = NULL;
        this->import_paths[56] = NULL;
        this->import_paths[57] = NULL;
        this->import_paths[58] = NULL;
        this->import_paths[59] = NULL;
        this->import_paths[60] = NULL;
        this->import_paths[61] = NULL;
        this->import_paths[62] = NULL;
        this->import_paths[63] = NULL;
        this->n_import = 0;
        this->do_help = 0;
        this->do_version = 0;
        this->gui_shot = NULL;
        this->gui_actions = NULL;

    }


        int parse(int argc, char **argv) {
        this->page_size = 42;
        this->recent_limit = 10;
        for (int i = 1; i < argc; i++) {
            const char *a = argv[i];
            if (strcmp(a, "--stats") == 0) this->do_stats = 1;
            else if (strcmp(a, "--chapters") == 0) this->do_chapters = 1;
            else if (strcmp(a, "--toc") == 0) this->do_toc = 1;
            else if (strcmp(a, "--selftest") == 0) this->do_selftest = 1;
            else if (strcmp(a, "--bench-scroll") == 0) {
                this->do_bench = 1;
                this->bench_frames = 20000;
                if (i + 1 < argc && argv[i + 1][0] != '-') { this->bench_frames = atoi(argv[++i]); }
            } else if (strcmp(a, "--bench-open") == 0) this->do_bench_open = 1;
            else if (strcmp(a, "--search") == 0 && i + 1 < argc) this->search = argv[++i];
            else if (strcmp(a, "--page") == 0 && i + 1 < argc) { this->do_page = 1; this->page_no = atoi(argv[++i]); }
            else if (strcmp(a, "--pages") == 0) this->do_pages = 1;
            else if (strcmp(a, "--page-size") == 0 && i + 1 < argc) { this->page_size = atoi(argv[++i]); if (this->page_size < 1) this->page_size = 1; }
            else if (strcmp(a, "--page-cols") == 0 && i + 1 < argc) { this->page_cols = atoi(argv[++i]); }
            else if (strcmp(a, "--goto") == 0 && i + 1 < argc) this->goto_spec = argv[++i];
            else if (strcmp(a, "--position") == 0) this->do_position = 1;
            else if (strcmp(a, "--no-restore") == 0) this->no_restore = 1;
            else if (strcmp(a, "--bookmark-add") == 0 && i + 1 < argc) this->bm_add = parse_line_arg(argv[++i]);
            else if (strcmp(a, "--bookmark-remove") == 0 && i + 1 < argc) this->bm_remove = parse_line_arg(argv[++i]);
            else if (strcmp(a, "--bookmark-toggle") == 0 && i + 1 < argc) this->bm_toggle = parse_line_arg(argv[++i]);
            else if (strcmp(a, "--bookmarks") == 0) this->bm_list = 1;
            else if (strcmp(a, "--highlight-add") == 0 && i + 1 < argc) {
                this->hl_add = parse_line_arg(argv[++i]);
                if (i + 1 < argc && argv[i + 1][0] != '-') this->hl_color = argv[++i];
            } else if (strcmp(a, "--highlight-remove") == 0 && i + 1 < argc) this->hl_remove = parse_line_arg(argv[++i]);
            else if (strcmp(a, "--highlights") == 0) this->hl_list = 1;
            else if (strcmp(a, "--clear-marks") == 0) this->clear_marks = 1;
            else if (strcmp(a, "--settings") == 0) this->do_settings = 1;
            else if (strcmp(a, "--get") == 0 && i + 1 < argc) { this->do_get = 1; this->get_key = argv[++i]; }
            else if (strcmp(a, "--set") == 0 && i + 1 < argc) { this->do_set = 1; this->set_kv = argv[++i]; }
            else if (strcmp(a, "--reset-settings") == 0) this->do_reset_settings = 1;
            else if (strcmp(a, "--library") == 0) this->do_library = 1;
            else if (strcmp(a, "--recent") == 0) {
                this->do_recent = 1;
                if (i + 1 < argc && argv[i + 1][0] != '-') this->recent_limit = atoi(argv[++i]);
            } else if (strcmp(a, "--library-remove") == 0 && i + 1 < argc) { this->do_library_remove = 1; this->library_remove_path = argv[++i]; }
            else if (strcmp(a, "--import") == 0 && i + 1 < argc) {
                this->do_import = 1;
                if (this->n_import < 64) this->import_paths[this->n_import++] = argv[++i];
            } else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) this->do_help = 1;
            else if (strcmp(a, "--version") == 0) this->do_version = 1;
            else if (strcmp(a, "--gui-shot") == 0 && i + 1 < argc) this->gui_shot = argv[++i];
            else if (strcmp(a, "--actions") == 0 && i + 1 < argc) this->gui_actions = argv[++i];
            else if (a[0] != '-') this->file = a;
            else {
                fprintf(stderr, "theos-reader: unknown option %s\n", a);
                return 0;
            }
        }
        return 1;
    }

};

static int parse_color_name(const char *s) {
    if (s == NULL) return 0;
    if (strcasecmp(s, "yellow") == 0 || strcmp(s, "0") == 0) return 0;
    if (strcasecmp(s, "green") == 0 || strcmp(s, "1") == 0) return 1;
    if (strcasecmp(s, "blue") == 0 || strcmp(s, "2") == 0) return 2;
    if (strcasecmp(s, "pink") == 0 || strcmp(s, "3") == 0) return 3;
    return -1;
}

static const char *color_name(int c) {
    if (c == 1) return "green";
    if (c == 2) return "blue";
    if (c == 3) return "pink";
    return "yellow";
}

static void print_line_text(int line) {
    if (line < 0 || (uint32_t)line >= g_reader.doc.line_off.size()) return;
    uint32_t off = (uint32_t)g_reader.doc.line_off_value((size_t)line);
    uint32_t len = trim_right_len(g_reader.doc.data + off, (uint32_t)g_reader.doc.line_len_value((size_t)line));
    if (len > 200) len = 200;
    for (uint32_t i = 0; i < len; i++) {
        char ch = g_reader.doc.data[off + i];
        if (ch == '\t') ch = ' ';
        putchar(ch);
    }
}

static int run_page(int page_no, int page_size, int page_cols) {
    if (page_size < 1) page_size = 1;
    if (page_cols > 0) theos_set_wrap(page_cols);
    else theos_set_wrap(0);
    int pages = theos_page_count(page_size);
    if (pages < 1) pages = 1;
    if (page_no < 1) page_no = 1;
    if (page_no > pages) page_no = pages;
    int start = (page_no - 1) * page_size;
    printf("page=%d/%d rows=%d-%d total_rows=%u\n", page_no, pages, start + 1, start + page_size, theos_total_rows());
    int n = theos_fill_rows(start, page_size);
    for (int i = 0; i < n; i++) {
        const TheosRow *r = &theos_rows()[i];
        uint32_t cl = r->len;
        if (page_cols <= 0 && cl > 4096) cl = 4096;
        size_t fw_ok = fwrite(r->ptr, 1, cl, stdout);
        (void)fw_ok;
        putchar('\n');
    }
    return 0;
}

int main(int argc, char **argv) {
    Cli c;
    g_reader = Reader();
    if (!c.parse(argc, argv)) return 2;
    if (c.do_help) {
        usage();
        return 0;
    }
    if (c.do_version) {
        printf("theos-reader " THEOS_VERSION " (C+ reader: text/Markdown/HTML/EPUB, pagination, search, marks, library)\n");
        return 0;
    }
    theos_state_init();
    if (c.do_selftest) {
        const char *file = c.file != NULL ? c.file : "apps/theos-reader/samples/sample.txt";
        return g_reader.selftest(file);
    }
    if (c.do_settings) {
        theos_settings_print();
        return 0;
    }
    if (c.do_get) {
        CPLUS_NULLABLE const char *v = theos_setting_get(c.get_key);
        if (v == NULL) {
            fprintf(stderr, "theos-reader: unknown setting '%s'\n", c.get_key);
            return 2;
        }
        printf("%s\n", v);
        return 0;
    }
    if (c.do_set) {
        const char *eq = strchr(c.set_kv, '=');
        if (eq == NULL) {
            fprintf(stderr, "theos-reader: --set expects key=value\n");
            return 2;
        }
        char key[128];
        size_t kl = (size_t)(eq - c.set_kv);
        if (kl >= sizeof(key)) kl = sizeof(key) - 1;
        memcpy(key, c.set_kv, kl);
        key[kl] = '\0';
        char err[256];
        if (!theos_setting_set(key, eq + 1, err, sizeof(err))) {
            fprintf(stderr, "theos-reader: %s\n", err);
            return 2;
        }
        printf("%s=%s\n", key, theos_setting_get(key));
        return 0;
    }
    if (c.do_reset_settings) {
        theos_settings_defaults();
        theos_settings_save();
        printf("settings reset to defaults\n");
        return 0;
    }
    if (c.do_library) {
        theos_library_reload();
        theos_library_print(0, 0);
        return 0;
    }
    if (c.do_recent) {
        theos_library_reload();
        theos_library_print(1, c.recent_limit);
        return 0;
    }
    if (c.do_library_remove) {
        theos_library_reload();
        int ok = theos_library_remove(c.library_remove_path);
        printf("%s\n", ok ? "removed" : "not found");
        return ok ? 0 : 2;
    }
    if (c.do_import) {
        int failed = 0;
        for (int i = 0; i < c.n_import; i++) {
            char err[256];
            if (!theos_import_path(c.import_paths[i], err, sizeof(err))) {
                fprintf(stderr, "theos-reader: %s: %s\n", c.import_paths[i], err);
                failed = 1;
            }
        }
        return failed ? 2 : 0;
    }
    const char *file = c.file;
    if (file == NULL) file = "apps/theos-reader/samples/sample.txt";
    if (c.do_bench_open) {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        if (!theos_open_ex(file, 0)) {
            fprintf(stderr, "theos-reader: %s: %s\n", file, theos_error());
            return 2;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        printf("open_ms=%.3f bytes=%zu lines=%u chapters=%u\n", ms, theos_file_size(), (unsigned)theos_total_lines(), (unsigned)theos_total_chapters());
        theos_close();
        return 0;
    }
    int restore = !c.no_restore;
    if (!theos_open_ex(file, restore)) {
        fprintf(stderr, "theos-reader: %s: %s\n", file, g_reader.doc.error[0] != '\0' ? g_reader.doc.error : "cannot open file");
        return 2;
    }
    if (c.do_stats) {
        printf("file=%s\nbytes=%zu\nlines=%u\nchapters=%u\nformat=%s\ntitle=%s\n",
               g_reader.doc.path, g_reader.doc.size, (unsigned)g_reader.doc.line_off.size(),
               (unsigned)g_reader.doc.chap_line.size(), g_reader.doc.format, g_reader.doc.title);
        theos_close();
        return 0;
    }
    if (c.do_chapters) {
        for (size_t i = 0; i < g_reader.doc.chap_line.size(); i++) {
            if (g_reader.doc.chap_level_value(i) > 2) continue;
            printf("%u\t%.*s\n", (unsigned)g_reader.doc.chap_line_value(i), (int)g_reader.doc.chap_len_value(i),
                   g_reader.doc.data + g_reader.doc.chap_off_value(i));
        }
        theos_close();
        return 0;
    }
    if (c.do_toc) {
        for (size_t i = 0; i < g_reader.doc.chap_line.size(); i++) {
            printf("%u\t%d\t%.*s\n", (unsigned)g_reader.doc.chap_line_value(i), g_reader.doc.chap_level_value(i),
                   (int)g_reader.doc.chap_len_value(i), g_reader.doc.data + g_reader.doc.chap_off_value(i));
        }
        theos_close();
        return 0;
    }
    if (c.search != NULL) {
        int n = g_reader.doc.search_all(c.search);
        for (int i = 0; i < n && i < THEOS_MAX_MATCHES; i++) {
            int ln = g_reader.doc.match_line(i);
            if (ln < 0 || (uint32_t)ln >= g_reader.doc.line_off.size()) continue;
            uint32_t off = (uint32_t)g_reader.doc.line_off_value((size_t)ln);
            uint32_t len = trim_right_len(g_reader.doc.data + off, (uint32_t)g_reader.doc.line_len_value((size_t)ln));
            printf("%d\t%.*s\n", ln + 1, (int)len, g_reader.doc.data + off);
        }
        printf("matches=%d\n", n);
        theos_close();
        return 0;
    }
    if (c.do_pages) {
        if (c.page_cols > 0) theos_set_wrap(c.page_cols);
        else theos_set_wrap(0);
        printf("pages=%d total_rows=%u rows_per_page=%d\n", theos_page_count(c.page_size), theos_total_rows(), c.page_size);
        theos_close();
        return 0;
    }
    if (c.do_page) {
        int rc = run_page(c.page_no, c.page_size, c.page_cols);
        theos_close();
        return rc;
    }
    if (c.goto_spec != NULL) {
        size_t gl = strlen(c.goto_spec);
        int line1;
        if (gl > 0 && c.goto_spec[gl - 1] == '%') {
            line1 = theos_goto_percent(atof(c.goto_spec));
        } else {
            line1 = theos_goto_line(atoi(c.goto_spec));
        }
        printf("line=%d\nrow=0\npercent=%.1f\n", line1, theos_position_percent());
        theos_close();
        return 0;
    }
    if (c.do_position) {
        printf("line=%d\nrow=%d\npercent=%.1f\nbookmarks=%d\nhighlights=%d\n",
               theos_position_line() + 1, theos_position_row_off(), theos_position_percent(),
               theos_bookmark_count(), theos_highlight_count());
        theos_close();
        return 0;
    }
    if (c.bm_add > 0) {
        if (c.bm_add > (int)g_reader.doc.line_off.size()) {
            fprintf(stderr, "theos-reader: line %d is out of range (1..%u)\n", c.bm_add, (unsigned)g_reader.doc.line_off.size());
            theos_close();
            return 2;
        }
        int added = theos_bookmark_add(c.bm_add - 1);
        printf("bookmark=%d\t%s\n", c.bm_add, added ? "added" : "exists");
        theos_close();
        return 0;
    }
    if (c.bm_remove > 0) {
        int removed = theos_bookmark_remove(c.bm_remove - 1);
        printf("removed=%d\n", removed);
        theos_close();
        return 0;
    }
    if (c.bm_toggle > 0) {
        int on = theos_bookmark_toggle(c.bm_toggle - 1);
        printf("%s=%d\n", on ? "bookmark" : "removed", c.bm_toggle);
        theos_close();
        return 0;
    }
    if (c.bm_list) {
        for (int i = 0; i < theos_bookmark_count(); i++) {
            int line = theos_bookmark_at_index(i);
            printf("%d\t", line + 1);
            print_line_text(line);
            printf("\n");
        }
        theos_close();
        return 0;
    }
    if (c.hl_add > 0) {
        if (c.hl_add > (int)g_reader.doc.line_off.size()) {
            fprintf(stderr, "theos-reader: line %d is out of range (1..%u)\n", c.hl_add, (unsigned)g_reader.doc.line_off.size());
            theos_close();
            return 2;
        }
        int color = parse_color_name(c.hl_color);
        if (color < 0) {
            fprintf(stderr, "theos-reader: unknown highlight color '%s' (yellow, green, blue, pink)\n", c.hl_color);
            theos_close();
            return 2;
        }
        theos_highlight_add(c.hl_add - 1, color);
        printf("highlight=%d\t%s\n", c.hl_add, color_name(color));
        theos_close();
        return 0;
    }
    if (c.hl_remove > 0) {
        int removed = theos_highlight_remove(c.hl_remove - 1);
        printf("removed=%d\n", removed);
        theos_close();
        return 0;
    }
    if (c.hl_list) {
        for (int i = 0; i < theos_highlight_count(); i++) {
            int line = -1, color = 0;
            theos_highlight_info(i, &line, &color);
            printf("%d\t%s\t", line + 1, color_name(color));
            print_line_text(line);
            printf("\n");
        }
        theos_close();
        return 0;
    }
    if (c.clear_marks) {
        theos_marks_clear();
        printf("cleared\n");
        theos_close();
        return 0;
    }
    if (c.do_bench) {
        theos_set_wrap(0);
        int rc = g_reader.bench_scroll(c.bench_frames);
        theos_close();
        return rc;
    }
    g_gui_shot_path = c.gui_shot;
    g_gui_actions = c.gui_actions;
    int rc = theos_run_gui(file);
    return rc;
}
