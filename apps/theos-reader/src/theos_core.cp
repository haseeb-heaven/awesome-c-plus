/* theos-reader - production desktop reader
 * Memory-mapped text (plus Markdown/HTML/EPUB import), paged line + wrap
 * index, pagination, search, persisted bookmarks/highlights, library and
 * reading-position restore, persisted settings, and an SDL3 window that saves
 * its position/size. The macOS menu bar lives in theos_menu.m.
 */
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

static Theos g_theos;
static int g_theos_open = 0;
static int g_persist = 1;
static char g_state_dir[1024];
static char g_last_error[256];
static TheosSettings g_settings;
static int g_settings_loaded = 0;

/* library entries, ordered most-recent-first */
typedef struct {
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
} LibEntry;

static CPLUS_NULLABLE LibEntry *g_lib = NULL;
static int g_nlib = 0;
static int g_lib_cap = 0;
static long long g_lib_seq = 0;

/* ---------- small string helpers ---------- */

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
    copy_str(g_last_error, sizeof(g_last_error), msg);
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

static void state_path(const char *name, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", g_state_dir, name);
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

/* ---------- growable string buffer ---------- */

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} StrBuf;

static int sb_reserve(StrBuf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return 1;
    size_t nc = b->cap == 0 ? 4096 : b->cap;
    while (nc < b->len + extra + 1) nc *= 2;
    char *nb = (char *)realloc(b->buf, nc);
    if (nb == NULL) return 0;
    b->buf = nb;
    b->cap = nc;
    return 1;
}

static void sb_put(StrBuf *b, const char *s, size_t n) {
    if (!sb_reserve(b, n)) return;
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
}

static void sb_puts(StrBuf *b, const char *s) {
    sb_put(b, s, strlen(s));
}

static void sb_putc(StrBuf *b, char c) {
    if (!sb_reserve(b, 1)) return;
    b->buf[b->len++] = c;
    b->buf[b->len] = '\0';
}

static void sb_reset(StrBuf *b) {
    b->len = 0;
    if (b->buf != NULL) b->buf[0] = '\0';
}

/* ---------- settings ---------- */

void theos_settings_defaults(void) {
    memset(&g_settings, 0, sizeof(g_settings));
    g_settings.font_scale = 2;
    g_settings.line_spacing = 140;
    copy_str(g_settings.theme, sizeof(g_settings.theme), "light");
    g_settings.page_mode = 0;
    g_settings.wrap = 1;
    g_settings.window_x = -1;
    g_settings.window_y = -1;
    g_settings.window_w = 1080;
    g_settings.window_h = 720;
    g_settings.window_maximized = 0;
    g_settings.last_document[0] = '\0';
}

static int parse_int(const char *s, int *out) {
    if (s == NULL || s[0] == '\0') return 0;
    CPLUS_NULLABLE char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || (end != NULL && *end != '\0')) return 0;
    *out = (int)v;
    return 1;
}

void theos_settings_load(void) {
    theos_settings_defaults();
    char path[1200];
    state_path("settings.ini", path, sizeof(path));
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
                    copy_str(g_settings.theme, sizeof(g_settings.theme), v);
            } else if (strcmp(k, "font_scale") == 0 && parse_int(v, &iv) && iv >= 1 && iv <= 3) g_settings.font_scale = iv;
            else if (strcmp(k, "line_spacing") == 0 && parse_int(v, &iv) && iv >= 100 && iv <= 250) g_settings.line_spacing = iv;
            else if (strcmp(k, "page_mode") == 0 && parse_int(v, &iv)) g_settings.page_mode = iv ? 1 : 0;
            else if (strcmp(k, "wrap") == 0 && parse_int(v, &iv)) g_settings.wrap = iv ? 1 : 0;
            else if (strcmp(k, "window_x") == 0 && parse_int(v, &iv)) g_settings.window_x = iv;
            else if (strcmp(k, "window_y") == 0 && parse_int(v, &iv)) g_settings.window_y = iv;
            else if (strcmp(k, "window_w") == 0 && parse_int(v, &iv) && iv >= 480 && iv <= 8000) g_settings.window_w = iv;
            else if (strcmp(k, "window_h") == 0 && parse_int(v, &iv) && iv >= 320 && iv <= 6000) g_settings.window_h = iv;
            else if (strcmp(k, "window_maximized") == 0 && parse_int(v, &iv)) g_settings.window_maximized = iv ? 1 : 0;
            else if (strcmp(k, "last_document") == 0) copy_str(g_settings.last_document, sizeof(g_settings.last_document), v);
        }
        fclose(f);
    }
    g_settings_loaded = 1;
}

void theos_settings_save(void) {
    if (!g_persist) return;
    char path[1200];
    state_path("settings.ini", path, sizeof(path));
    mkdir_p(g_state_dir);
    char buf[4096];
    int n = snprintf(buf, sizeof(buf),
        "theme=%s\nfont_scale=%d\nline_spacing=%d\npage_mode=%d\nwrap=%d\n"
        "window_x=%d\nwindow_y=%d\nwindow_w=%d\nwindow_h=%d\nwindow_maximized=%d\nlast_document=%s\n",
        g_settings.theme, g_settings.font_scale, g_settings.line_spacing, g_settings.page_mode, g_settings.wrap,
        g_settings.window_x, g_settings.window_y, g_settings.window_w, g_settings.window_h,
        g_settings.window_maximized, g_settings.last_document);
    if (n < 0) return;
    if ((size_t)n >= sizeof(buf)) n = (int)sizeof(buf) - 1;
    atomic_write_file(path, buf, (size_t)n);
}

void theos_settings_print(void) {
    printf("theme=%s\n", g_settings.theme);
    printf("font_scale=%d\n", g_settings.font_scale);
    printf("line_spacing=%d\n", g_settings.line_spacing);
    printf("page_mode=%d\n", g_settings.page_mode);
    printf("wrap=%d\n", g_settings.wrap);
    printf("window_x=%d\n", g_settings.window_x);
    printf("window_y=%d\n", g_settings.window_y);
    printf("window_w=%d\n", g_settings.window_w);
    printf("window_h=%d\n", g_settings.window_h);
    printf("window_maximized=%d\n", g_settings.window_maximized);
    printf("last_document=%s\n", g_settings.last_document);
}

CPLUS_NULLABLE const char *theos_setting_get(const char *key) {
    if (key == NULL) return NULL;
    if (strcmp(key, "theme") == 0) return g_settings.theme;
    if (strcmp(key, "last_document") == 0) return g_settings.last_document;
    static char num[32];
    if (strcmp(key, "font_scale") == 0) { snprintf(num, sizeof(num), "%d", g_settings.font_scale); return num; }
    if (strcmp(key, "line_spacing") == 0) { snprintf(num, sizeof(num), "%d", g_settings.line_spacing); return num; }
    if (strcmp(key, "page_mode") == 0) { snprintf(num, sizeof(num), "%d", g_settings.page_mode); return num; }
    if (strcmp(key, "wrap") == 0) { snprintf(num, sizeof(num), "%d", g_settings.wrap); return num; }
    if (strcmp(key, "window_x") == 0) { snprintf(num, sizeof(num), "%d", g_settings.window_x); return num; }
    if (strcmp(key, "window_y") == 0) { snprintf(num, sizeof(num), "%d", g_settings.window_y); return num; }
    if (strcmp(key, "window_w") == 0) { snprintf(num, sizeof(num), "%d", g_settings.window_w); return num; }
    if (strcmp(key, "window_h") == 0) { snprintf(num, sizeof(num), "%d", g_settings.window_h); return num; }
    if (strcmp(key, "window_maximized") == 0) { snprintf(num, sizeof(num), "%d", g_settings.window_maximized); return num; }
    return NULL;
}

int theos_setting_set(const char *key, const char *value, char *err, size_t errcap) {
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
        copy_str(g_settings.theme, sizeof(g_settings.theme), value);
    } else if (strcmp(key, "font_scale") == 0) {
        if (!parse_int(value, &iv) || iv < 1 || iv > 3) { set_error(err, errcap, "font_scale must be 1..3"); return 0; }
        g_settings.font_scale = iv;
    } else if (strcmp(key, "line_spacing") == 0) {
        if (!parse_int(value, &iv) || iv < 100 || iv > 250) { set_error(err, errcap, "line_spacing must be 100..250"); return 0; }
        g_settings.line_spacing = iv;
    } else if (strcmp(key, "page_mode") == 0) {
        if (!parse_int(value, &iv) || (iv != 0 && iv != 1)) { set_error(err, errcap, "page_mode must be 0 or 1"); return 0; }
        g_settings.page_mode = iv;
    } else if (strcmp(key, "wrap") == 0) {
        if (!parse_int(value, &iv) || (iv != 0 && iv != 1)) { set_error(err, errcap, "wrap must be 0 or 1"); return 0; }
        g_settings.wrap = iv;
    } else if (strcmp(key, "window_x") == 0) {
        if (!parse_int(value, &iv) || iv < -1 || iv > 20000) { set_error(err, errcap, "window_x out of range"); return 0; }
        g_settings.window_x = iv;
    } else if (strcmp(key, "window_y") == 0) {
        if (!parse_int(value, &iv) || iv < -1 || iv > 20000) { set_error(err, errcap, "window_y out of range"); return 0; }
        g_settings.window_y = iv;
    } else if (strcmp(key, "window_w") == 0) {
        if (!parse_int(value, &iv) || iv < 480 || iv > 8000) { set_error(err, errcap, "window_w must be 480..8000"); return 0; }
        g_settings.window_w = iv;
    } else if (strcmp(key, "window_h") == 0) {
        if (!parse_int(value, &iv) || iv < 320 || iv > 6000) { set_error(err, errcap, "window_h must be 320..6000"); return 0; }
        g_settings.window_h = iv;
    } else if (strcmp(key, "window_maximized") == 0) {
        if (!parse_int(value, &iv) || (iv != 0 && iv != 1)) { set_error(err, errcap, "window_maximized must be 0 or 1"); return 0; }
        g_settings.window_maximized = iv;
    } else if (strcmp(key, "last_document") == 0) {
        copy_str(g_settings.last_document, sizeof(g_settings.last_document), value);
    } else {
        set_error(err, errcap, "unknown setting");
        return 0;
    }
    theos_settings_save();
    return 1;
}

void theos_state_init(void) {
    if (g_state_dir[0] == '\0') {
        const char *env = getenv("THEOS_STATE_DIR");
        if (env != NULL && env[0] != '\0') {
            copy_str(g_state_dir, sizeof(g_state_dir), env);
        } else {
            const char *home = getenv("HOME");
            if (home == NULL) home = "/tmp";
            snprintf(g_state_dir, sizeof(g_state_dir), "%s/.config/theos-reader", home);
        }
    }
    mkdir_p(g_state_dir);
    theos_settings_load();
}

const char *theos_state_dir(void) {
    return g_state_dir;
}

/* ---------- library ---------- */

static void lib_free(void) {
    free(g_lib);
    g_lib = NULL;
    g_nlib = 0;
    g_lib_cap = 0;
}

static int lib_push(const LibEntry *e) {
    if (g_nlib == g_lib_cap) {
        int nc = g_lib_cap == 0 ? 32 : g_lib_cap * 2;
        LibEntry *nl = (LibEntry *)realloc(g_lib, sizeof(LibEntry) * (size_t)nc);
        if (nl == NULL) return 0;
        g_lib = nl;
        g_lib_cap = nc;
    }
    g_lib[g_nlib++] = *e;
    return 1;
}

static int lib_cmp_recent(const void *a, const void *b) {
    const LibEntry *ea = (const LibEntry *)a;
    const LibEntry *eb = (const LibEntry *)b;
    if (ea->seq > eb->seq) return -1;
    if (ea->seq < eb->seq) return 1;
    return strcmp(ea->path, eb->path);
}

void theos_library_reload(void) {
    lib_free();
    g_lib_seq = 0;
    char path[1200];
    state_path("library.tsv", path, sizeof(path));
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
        LibEntry e;
        memset(&e, 0, sizeof(e));
        copy_str(e.path, sizeof(e.path), fields[0]);
        copy_str(e.title, sizeof(e.title), fields[1]);
        copy_str(e.format, sizeof(e.format), fields[2]);
        e.bytes = atoll(fields[3]);
        e.lines = (uint32_t)strtoul(fields[4], NULL, 10);
        e.line = atoi(fields[5]);
        e.row_off = atoi(fields[6]);
        e.percent = atof(fields[7]);
        e.last_opened = atoll(fields[8]);
        e.seq = atoll(fields[9]);
        if (e.seq > g_lib_seq) g_lib_seq = e.seq;
        lib_push(&e);
    }
    fclose(f);
    if (g_nlib > 1) qsort(g_lib, (size_t)g_nlib, sizeof(LibEntry), lib_cmp_recent);
}

static void library_save(void) {
    if (!g_persist) return;
    char path[1200];
    state_path("library.tsv", path, sizeof(path));
    mkdir_p(g_state_dir);
    StrBuf b = {0};
    for (int i = 0; i < g_nlib; i++) {
        LibEntry *e = &g_lib[i];
        char row[2200];
        snprintf(row, sizeof(row), "%s\t%s\t%s\t%lld\t%u\t%d\t%d\t%.2f\t%lld\t%lld\n",
                 e->path, e->title, e->format, e->bytes, e->lines, e->line, e->row_off,
                 e->percent, e->last_opened, e->seq);
        sb_puts(&b, row);
    }
    atomic_write_file(path, b.buf != NULL ? b.buf : "", b.len);
    free(b.buf);
}

void theos_library_print(int recent_only, int limit) {
    int shown = 0;
    for (int i = 0; i < g_nlib; i++) {
        LibEntry *e = &g_lib[i];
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
    if (recent_only && shown == 0 && g_nlib > 0) {
        /* nothing */
    }
}

int theos_library_count(void) {
    return g_nlib;
}

const char *theos_library_path(int i) {
    if (i < 0 || i >= g_nlib) return "";
    return g_lib[i].path;
}

const char *theos_library_title(int i) {
    if (i < 0 || i >= g_nlib) return "";
    return g_lib[i].title;
}

const char *theos_library_format(int i) {
    if (i < 0 || i >= g_nlib) return "";
    return g_lib[i].format;
}

double theos_library_percent(int i) {
    if (i < 0 || i >= g_nlib) return 0.0;
    return g_lib[i].percent;
}

int theos_library_exists(int i) {
    if (i < 0 || i >= g_nlib) return 0;
    return access(g_lib[i].path, R_OK) == 0;
}

static CPLUS_NULLABLE LibEntry *lib_find(const char *abs_path) {
    for (int i = 0; i < g_nlib; i++) {
        if (strcmp(g_lib[i].path, abs_path) == 0) return &g_lib[i];
    }
    return NULL;
}

static void library_touch_current(void) {
    if (!g_persist || !g_theos_open) return;
    if (g_nlib == 0) theos_library_reload();
    LibEntry *e = lib_find(g_theos.path);
    if (e == NULL) {
        if (g_nlib >= THEOS_LIB_MAX) {
            g_nlib = THEOS_LIB_MAX - 1;
        }
        LibEntry ne;
        memset(&ne, 0, sizeof(ne));
        copy_str(ne.path, sizeof(ne.path), g_theos.path);
        if (!lib_push(&ne)) return;
        e = &g_lib[g_nlib - 1];
    }
    copy_str(e->title, sizeof(e->title), g_theos.title);
    copy_str(e->format, sizeof(e->format), g_theos.format);
    e->bytes = (long long)g_theos.size;
    e->lines = g_theos.nlines;
    e->line = g_theos.cur_line;
    e->row_off = g_theos.cur_row_off;
    e->percent = theos_position_percent();
    e->last_opened = (long long)time(NULL);
    g_lib_seq++;
    e->seq = g_lib_seq;
    /* keep list sorted most-recent-first */
    if (g_nlib > 1) qsort(g_lib, (size_t)g_nlib, sizeof(LibEntry), lib_cmp_recent);
    library_save();
}

int theos_library_remove(const char *path) {
    char abs_path[1024];
    make_abs_path(path, abs_path, sizeof(abs_path));
    for (int i = 0; i < g_nlib; i++) {
        if (strcmp(g_lib[i].path, abs_path) == 0 || strcmp(g_lib[i].path, path) == 0) {
            for (int j = i; j + 1 < g_nlib; j++) g_lib[j] = g_lib[j + 1];
            g_nlib--;
            library_save();
            return 1;
        }
    }
    return 0;
}

int theos_library_add(const char *path, char *err, size_t errcap) {
    if (!theos_open_ex(path, 0)) {
        set_error(err, errcap, g_theos.error[0] != '\0' ? g_theos.error : "cannot open document");
        return 0;
    }
    theos_close();
    return 1;
}

int theos_open_library_document(int index) {
    if (index < 0 || index >= g_nlib) return 0;
    char path[1024];
    copy_str(path, sizeof(path), g_lib[index].path);
    return theos_open_ex(path, 1);
}

int theos_import_path(const char *path, char *err, size_t errcap) {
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
                char sub_err[256];
                if (theos_open_ex(full, 0)) {
                    printf("imported\t%s\t%s\t%u\t%s\n", g_theos.title, g_theos.format, g_theos.nlines, g_theos.path);
                    theos_close();
                    count++;
                } else {
                    fprintf(stderr, "theos-reader: skipped %s: %s\n", full, g_theos.error[0] != '\0' ? g_theos.error : sub_err);
                    copy_str(sub_err, sizeof(sub_err), "skip");
                    (void)sub_err;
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
    if (!theos_open_ex(path, 0)) {
        set_error(err, errcap, g_theos.error[0] != '\0' ? g_theos.error : "cannot open document");
        return 0;
    }
    printf("imported\t%s\t%s\t%u\t%s\n", g_theos.title, g_theos.format, g_theos.nlines, g_theos.path);
    theos_close();
    return 1;
}

/* ---------- arena ---------- */

static CPLUS_NULLABLE void *theos_arena_alloc(TheosArena *a, size_t n) {
    if (n == 0) n = 1;
    size_t need = (n + 7u) & ~(size_t)7u;
    if (a->cur == NULL || (size_t)a->cur->used + need > (size_t)a->cur->cap) {
        uint32_t cap = THEOS_ARENA_PAGE;
        if (need > (size_t)cap) cap = (uint32_t)need;
        TheosArenaPage *p = (TheosArenaPage *)malloc(sizeof(TheosArenaPage));
        if (p == NULL) return NULL;
        p->data = (unsigned char *)malloc(cap);
        if (p->data == NULL) {
            free(p);
            return NULL;
        }
        p->next = NULL;
        p->used = 0;
        p->cap = cap;
        if (a->cur != NULL) a->cur->next = p;
        else a->head = p;
        a->cur = p;
        a->pages++;
    }
    unsigned char *ptr = a->cur->data + a->cur->used;
    a->cur->used += (uint32_t)need;
    a->live_allocs++;
    return ptr;
}

static void theos_arena_reset(TheosArena *a) {
    TheosArenaPage *p = a->head;
    while (p != NULL) {
        p->used = 0;
        p = p->next;
    }
    a->cur = a->head;
    a->live_allocs = 0;
}

static void theos_arena_free(TheosArena *a) {
    TheosArenaPage *p = a->head;
    while (p != NULL) {
        TheosArenaPage *next = p->next;
        free(p->data);
        free(p);
        p = next;
    }
    a->head = NULL;
    a->cur = NULL;
    a->pages = 0;
    a->live_allocs = 0;
}

/* ---------- paged line index (O(1) page lookup) ---------- */

static void theos_lines_free(Theos *t) {
    TheosLinePage *p = t->line_pages;
    while (p != NULL) {
        TheosLinePage *next = p->next;
        free(p);
        p = next;
    }
    t->line_pages = NULL;
    free(t->page_index);
    t->page_index = NULL;
    t->npages = 0;
    t->page_cap = 0;
    t->nlines = 0;
}

static CPLUS_NULLABLE TheosLine *theos_line_at(const Theos *t, uint32_t i) {
    if (i >= t->nlines) return NULL;
    uint32_t page_idx = i / THEOS_LINES_PER_PAGE;
    uint32_t within = i % THEOS_LINES_PER_PAGE;
    if (page_idx >= t->npages) return NULL;
    TheosLinePage *p = t->page_index[page_idx];
    if (p == NULL || within >= p->count) return NULL;
    return &p->lines[within];
}

static int theos_lines_push(Theos *t, uint32_t off, uint32_t len) {
    uint32_t idx = t->nlines;
    uint32_t page_idx = idx / THEOS_LINES_PER_PAGE;
    TheosLinePage *p = t->line_pages;
    while (p != NULL && p->next != NULL) p = p->next;
    if (p == NULL || p->count == THEOS_LINES_PER_PAGE) {
        TheosLinePage *np = (TheosLinePage *)calloc(1, sizeof(TheosLinePage));
        if (np == NULL) return 0;
        np->first = page_idx * THEOS_LINES_PER_PAGE;
        np->count = 0;
        if (p != NULL) p->next = np;
        else t->line_pages = np;
        p = np;
        if (t->npages == t->page_cap) {
            uint32_t nc = t->page_cap == 0 ? 16 : t->page_cap * 2;
            TheosLinePage **ni = (TheosLinePage **)realloc(t->page_index, sizeof(TheosLinePage *) * (size_t)nc);
            if (ni == NULL) return 0;
            t->page_index = ni;
            t->page_cap = nc;
        }
        t->page_index[t->npages++] = np;
    }
    p->lines[p->count].off = off;
    p->lines[p->count].len = len;
    p->count++;
    t->nlines++;
    return 1;
}

/* ---------- chapters ---------- */

static void theos_add_chapter(Theos *t, uint32_t line, uint32_t off, uint32_t len, int level) {
    if (t->nchapters == t->chapters_cap) {
        uint32_t nc = t->chapters_cap == 0 ? 64 : t->chapters_cap * 2;
        TheosChapter *arr = (TheosChapter *)malloc(sizeof(TheosChapter) * nc);
        if (arr == NULL) return;
        for (uint32_t i = 0; i < t->nchapters; i++) arr[i] = t->chapters[i];
        if (t->chapters != NULL) free(t->chapters);
        t->chapters = arr;
        t->chapters_cap = nc;
    }
    t->chapters[t->nchapters].line = line;
    t->chapters[t->nchapters].title_off = off;
    t->chapters[t->nchapters].title_len = len;
    t->chapters[t->nchapters].level = (uint8_t)(level < 1 ? 1 : (level > 6 ? 6 : level));
    t->nchapters++;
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

static int theos_build_index(Theos *t) {
    const char *data = t->data;
    size_t size = t->size;
    size_t line_start = 0;
    uint32_t line_no = 0;
    for (size_t i = 0; i <= size; i++) {
        if (i == size || data[i] == '\n') {
            uint32_t len = (uint32_t)(i - line_start);
            uint32_t trim = trim_right_len(data + line_start, len);
            if (!theos_lines_push(t, (uint32_t)line_start, len)) return 0;
            uint32_t prefix_len = 0;
            int level = 1;
            uint32_t left = trim_left_len(data + line_start, trim);
            if (left > 0 && theos_is_heading(data + line_start + (trim - left), left, &prefix_len, &level)) {
                uint32_t off = (uint32_t)(line_start + (trim - left) + prefix_len);
                uint32_t tlen = left - prefix_len;
                while (tlen > 0 && data[off] == ' ') {
                    off++;
                    tlen--;
                }
                if (tlen > 0) theos_add_chapter(t, line_no, off, tlen, level);
            }
            line_no++;
            line_start = i + 1;
        }
    }
    if (size > 0 && data[size - 1] == '\n' && t->nlines > 0) {
        /* file ended with newline: drop the trailing empty line */
        t->nlines--;
        TheosLinePage *lp = t->line_pages;
        while (lp != NULL && lp->next != NULL) lp = lp->next;
        if (lp != NULL && lp->count > 0) lp->count--;
        if (t->npages > 0 && t->page_index[t->npages - 1] == lp && lp->count == 0 && t->npages > 1) {
            t->npages--;
        }
    }
    return 1;
}

/* ---------- document loaders ---------- */

static const char *errno_text(int e) {
    if (e == ENOENT) return "file not found";
    if (e == EACCES || e == EPERM) return "permission denied (file is locked or unreadable)";
    if (e == EISDIR) return "is a directory";
    if (e == ENOTDIR) return "not a regular file";
    if (e == EMFILE || e == ENFILE) return "too many open files";
    return strerror(e);
}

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

static CPLUS_NULLABLE char *utf16_to_utf8(const unsigned char *b, size_t n, int little, size_t *out_len) {
    size_t units = (n >= 2 ? n - 2 : 0) / 2;
    char *out = (char *)malloc(units * 3 + 4);
    if (out == NULL) return NULL;
    size_t o = 0;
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
        if (u < 0x80u) out[o++] = (char)u;
        else if (u < 0x800u) {
            out[o++] = (char)(0xC0u | (u >> 6));
            out[o++] = (char)(0x80u | (u & 0x3Fu));
        } else if (u < 0x10000u) {
            out[o++] = (char)(0xE0u | (u >> 12));
            out[o++] = (char)(0x80u | ((u >> 6) & 0x3Fu));
            out[o++] = (char)(0x80u | (u & 0x3Fu));
        } else {
            out[o++] = (char)(0xF0u | (u >> 18));
            out[o++] = (char)(0x80u | ((u >> 12) & 0x3Fu));
            out[o++] = (char)(0x80u | ((u >> 6) & 0x3Fu));
            out[o++] = (char)(0x80u | (u & 0x3Fu));
        }
    }
    out[o] = '\0';
    *out_len = o;
    return out;
}

static int needs_normalize(const unsigned char *b, size_t n) {
    for (size_t i = 0; i + 1 < n; i++) {
        if (b[i] == '\r' && b[i + 1] != '\n') return 1;
    }
    if (n > 0 && b[n - 1] == '\r') return 1;
    return 0;
}

static CPLUS_NULLABLE char *normalize_newlines(const unsigned char *b, size_t n, size_t *out_len) {
    char *out = (char *)malloc(n + 1);
    if (out == NULL) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (b[i] == '\r') {
            out[o++] = '\n';
            if (i + 1 < n && b[i + 1] == '\n') i++;
        } else {
            out[o++] = (char)b[i];
        }
    }
    out[o] = '\0';
    *out_len = o;
    return out;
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

static void sb_html_char(StrBuf *b, const char *utf8, size_t n, int *pending_space, int *line_start) {
    for (size_t i = 0; i < n; i++) {
        char c = utf8[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            *pending_space = 1;
            continue;
        }
        if (*pending_space && !*line_start && b->len > 0 && b->buf[b->len - 1] != '\n') sb_putc(b, ' ');
        *pending_space = 0;
        *line_start = 0;
        sb_putc(b, c);
    }
}

static void sb_html_nl(StrBuf *b, int blank, int *pending_space, int *line_start) {
    *pending_space = 0;
    if (b->len == 0) return;
    while (b->len > 0 && b->buf[b->len - 1] == ' ') b->len--;
    if (b->buf != NULL) b->buf[b->len] = '\0';
    if (b->buf == NULL || b->len == 0) return;
    if (b->buf[b->len - 1] != '\n') sb_putc(b, '\n');
    if (blank && (b->len < 2 || b->buf[b->len - 2] != '\n')) sb_putc(b, '\n');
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

static CPLUS_NULLABLE char *html_to_text(const char *src, size_t len, char *title_out, size_t title_cap, size_t *out_len, int *has_heading) {
    StrBuf b = {0};
    sb_reserve(&b, 1024);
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
                    sb_html_nl(&b, 1, &pending_space, &line_start);
                    for (int k = 0; k < lvl; k++) sb_putc(&b, '#');
                    sb_putc(&b, ' ');
                    line_start = 0;
                    pending_space = 0;
                    if (has_heading != NULL) *has_heading = 1;
                } else {
                    sb_html_nl(&b, 0, &pending_space, &line_start);
                }
                continue;
            }
            if (strcmp(name, "br") == 0) {
                sb_html_nl(&b, 0, &pending_space, &line_start);
                continue;
            }
            if (strcmp(name, "li") == 0) {
                if (!closing) {
                    sb_html_nl(&b, 0, &pending_space, &line_start);
                    if (b.len > 0 && b.buf[b.len - 1] == '\n') {
                        sb_puts(&b, "- ");
                        line_start = 0;
                    }
                } else {
                    sb_html_nl(&b, 0, &pending_space, &line_start);
                }
                continue;
            }
            if (strcmp(name, "tr") == 0) {
                sb_html_nl(&b, 0, &pending_space, &line_start);
                continue;
            }
            if (strcmp(name, "td") == 0 || strcmp(name, "th") == 0) {
                if (closing) {
                    sb_putc(&b, ' ');
                    pending_space = 0;
                }
                continue;
            }
            if (html_is_block_tag(name)) {
                if (self_close) sb_html_nl(&b, 1, &pending_space, &line_start);
                else if (closing) sb_html_nl(&b, 1, &pending_space, &line_start);
                else sb_html_nl(&b, 1, &pending_space, &line_start);
                continue;
            }
            continue;
        }
        if (c == '&') {
            char dec[8];
            size_t consumed = 0;
            size_t dl = 0;
            if (html_entity(src + i + 1, len - i - 1, &consumed, dec, &dl)) {
                sb_html_char(&b, dec, dl, &pending_space, &line_start);
                i += 1 + consumed;
                continue;
            }
            sb_html_char(&b, "&", 1, &pending_space, &line_start);
            i++;
            continue;
        }
        sb_html_char(&b, &c, 1, &pending_space, &line_start);
        i++;
    }
    /* trim trailing whitespace/newlines */
    while (b.len > 0 && (b.buf[b.len - 1] == '\n' || b.buf[b.len - 1] == ' ' || b.buf[b.len - 1] == '\r')) b.len--;
    if (b.buf != NULL) b.buf[b.len] = '\0';
    *out_len = b.len;
    char *out_buf = (char *)malloc(b.len + 1);
    if (out_buf == NULL) {
        free(b.buf);
        return NULL;
    }
    if (b.buf != NULL && b.len > 0) memcpy(out_buf, b.buf, b.len);
    out_buf[b.len] = '\0';
    free(b.buf);
    return out_buf;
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
static char g_epub_ids[EPUB_MAX_ITEMS][64];
static char g_epub_hrefs[EPUB_MAX_ITEMS][512];
static int g_epub_nitems = 0;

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

static int theos_load_epub(Theos *t, const char *path, char *err, size_t errcap) {
    size_t zs = 0;
    unsigned char *zip = read_whole_file(path, &zs, err, errcap);
    if (zip == NULL) return 0;
    size_t cd_off = 0, cd_size = 0;
    uint32_t count = 0;
    int eo = zip_find_eocd(zip, zs, &cd_off, &cd_size, &count);
    if (eo == 0) { set_error(err, errcap, "invalid or corrupt EPUB archive (not a ZIP file)"); free(zip); return 0; }
    if (eo < 0) { set_error(err, errcap, "ZIP64 EPUB archives are not supported"); free(zip); return 0; }
    size_t enc_len = 0;
    unsigned char *enc = zip_extract(zip, zs, "META-INF/encryption.xml", &enc_len);
    if (enc != NULL) {
        int encrypted = find_sub((const char *)enc, enc_len, "EncryptionMethod", 16) != NULL;
        free(enc);
        if (encrypted) {
            set_error(err, errcap, "EPUB is encrypted (DRM-protected) and cannot be opened");
            free(zip);
            return 0;
        }
    }
    size_t cont_len = 0;
    unsigned char *cont = zip_extract(zip, zs, "META-INF/container.xml", &cont_len);
    if (cont == NULL) { set_error(err, errcap, "invalid or corrupt EPUB archive (missing META-INF/container.xml)"); free(zip); return 0; }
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
    if (opf_path[0] == '\0') { set_error(err, errcap, "invalid or corrupt EPUB archive (no package document)"); free(zip); return 0; }
    size_t opf_len = 0;
    unsigned char *opf = zip_extract(zip, zs, opf_path, &opf_len);
    if (opf == NULL) { set_error(err, errcap, "invalid or corrupt EPUB archive (missing package document)"); free(zip); return 0; }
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
                for (size_t k = 0; k < tl && o + 1 < sizeof(t->query); k++) {
                    char ch = gt[1 + k];
                    if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
                    t->query[o++] = ch;
                }
                t->query[o] = '\0';
                while (o > 0 && t->query[o - 1] == ' ') t->query[--o] = '\0';
            }
        }
    }
    g_epub_nitems = 0;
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
            if (strstr(media, "html") != NULL && g_epub_nitems < EPUB_MAX_ITEMS) {
                copy_str(g_epub_ids[g_epub_nitems], sizeof(g_epub_ids[0]), id);
                copy_str(g_epub_hrefs[g_epub_nitems], sizeof(g_epub_hrefs[0]), href);
                g_epub_nitems++;
            }
        }
        scan = off + 5;
    }
    /* spine order */
    char *sp = find_sub(opfp, opf_len, "<spine", 6);
    char *sp_end = sp != NULL ? find_sub(sp, opf_len - (size_t)(sp - opfp), "</spine>", 8) : NULL;
    StrBuf full = {0};
    sb_reserve(&full, 4096);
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
                for (int k = 0; k < g_epub_nitems; k++) {
                    if (strcmp(g_epub_ids[k], idref) == 0) { href = g_epub_hrefs[k]; break; }
                }
                if (href != NULL) {
                    char full_path[1024];
                    epub_resolve(opf_path, href, full_path, sizeof(full_path));
                    size_t html_len = 0;
                    unsigned char *html = zip_extract(zip, zs, full_path, &html_len);
                    if (html != NULL) {
                        char title[256];
                        int has_heading = 0;
                        size_t text_len = 0;
                        char *text = html_to_text((const char *)html, html_len, title, sizeof(title), &text_len, &has_heading);
                        free(html);
                        if (text != NULL && text_len > 0) {
                            if (full.len > 0) sb_puts(&full, "\n\n");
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
                                sb_puts(&full, head);
                            }
                            sb_put(&full, text, text_len);
                            chapters_ok++;
                        }
                        free(text);
                    }
                }
            }
            spos = off + 8;
        }
    }
    free(opf);
    free(zip);
    if (full.len == 0 || chapters_ok == 0) {
        free(full.buf);
        set_error(err, errcap, "invalid or corrupt EPUB archive (no readable chapters)");
        return 0;
    }
    t->owns_data = 1;
    t->data = full.buf;
    t->size = full.len;
    t->fd = -1;
    return 1;
}

static int theos_load_html(Theos *t, const char *path, char *err, size_t errcap) {
    size_t sz = 0;
    unsigned char *raw = read_whole_file(path, &sz, err, errcap);
    if (raw == NULL) return 0;
    char title[256];
    int has_heading = 0;
    size_t out_len = 0;
    char *text = html_to_text((const char *)raw, sz, title, sizeof(title), &out_len, &has_heading);
    free(raw);
    if (text == NULL || out_len == 0) {
        free(text);
        set_error(err, errcap, "HTML document has no readable text");
        return 0;
    }
    t->owns_data = 1;
    t->data = text;
    t->size = out_len;
    t->fd = -1;
    if (title[0] != '\0') {
        /* prefer the HTML <title> as the document title */
        snprintf(t->query, sizeof(t->query), "%s", title);
    }
    (void)has_heading;
    return 1;
}

static int theos_load_plain(Theos *t, const char *path, char *err, size_t errcap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        set_error(err, errcap, errno_text(errno));
        return 0;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        set_error(err, errcap, errno_text(errno));
        close(fd);
        return 0;
    }
    if (st.st_size <= 0) {
        set_error(err, errcap, "file is empty");
        close(fd);
        return 0;
    }
    if ((size_t)st.st_size > THEOS_MAX_DOC_BYTES) {
        set_error(err, errcap, "file too large");
        close(fd);
        return 0;
    }
    void *map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) {
        set_error(err, errcap, errno_text(errno));
        close(fd);
        return 0;
    }
    const unsigned char *b = (const unsigned char *)map;
    size_t n = (size_t)st.st_size;
    /* UTF-16 BOM */
    if (n >= 2 && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] == 0xFE && b[1] == 0xFF))) {
        size_t out_len = 0;
        char *utf8 = utf16_to_utf8(b, n, b[0] == 0xFF, &out_len);
        munmap(map, n);
        close(fd);
        if (utf8 == NULL) {
            set_error(err, errcap, "out of memory");
            return 0;
        }
        t->owns_data = 1;
        t->data = utf8;
        t->size = out_len;
        t->fd = -1;
        return 1;
    }
    int kind = sniff_binary(b, n);
    if (kind == 2) {
        munmap(map, n);
        close(fd);
        set_error(err, errcap, "unsupported format (binary or container file; supported: text, Markdown, HTML, EPUB)");
        return 0;
    }
    if (kind == 1) {
        munmap(map, n);
        close(fd);
        set_error(err, errcap, "binary or unsupported file (not readable text)");
        return 0;
    }
    /* UTF-8 BOM: strip into owned copy */
    if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) {
        size_t out_len = n - 3;
        char *copy = (char *)malloc(out_len + 1);
        if (copy == NULL) {
            munmap(map, n);
            close(fd);
            set_error(err, errcap, "out of memory");
            return 0;
        }
        memcpy(copy, b + 3, out_len);
        copy[out_len] = '\0';
        munmap(map, n);
        close(fd);
        t->owns_data = 1;
        t->data = copy;
        t->size = out_len;
        t->fd = -1;
        return 1;
    }
    if (needs_normalize(b, n)) {
        size_t out_len = 0;
        char *norm = normalize_newlines(b, n, &out_len);
        munmap(map, n);
        close(fd);
        if (norm == NULL) {
            set_error(err, errcap, "out of memory");
            return 0;
        }
        t->owns_data = 1;
        t->data = norm;
        t->size = out_len;
        t->fd = -1;
        return 1;
    }
    t->owns_data = 0;
    t->data = (const char *)map;
    t->size = n;
    t->fd = fd;
    return 1;
}

/* ---------- marks store ---------- */

static void marks_path_for(const char *key, char *out, size_t cap) {
    snprintf(out, cap, "%s/marks/%s.tsv", g_state_dir, key);
}

static void marks_sort_and_dedupe(Theos *t) {
    for (int i = 1; i < t->nbookmarks; i++) {
        int v = t->bookmarks[i];
        int j = i - 1;
        while (j >= 0 && t->bookmarks[j] > v) { t->bookmarks[j + 1] = t->bookmarks[j]; j--; }
        t->bookmarks[j + 1] = v;
    }
    int w = 0;
    for (int i = 0; i < t->nbookmarks; i++) {
        if (w == 0 || t->bookmarks[i] != t->bookmarks[w - 1]) t->bookmarks[w++] = t->bookmarks[i];
    }
    t->nbookmarks = w;
    for (int i = 1; i < t->nhighlights; i++) {
        TheosHighlight v = t->highlights[i];
        int j = i - 1;
        while (j >= 0 && t->highlights[j].line > v.line) { t->highlights[j + 1] = t->highlights[j]; j--; }
        t->highlights[j + 1] = v;
    }
    w = 0;
    for (int i = 0; i < t->nhighlights; i++) {
        if (w == 0 || t->highlights[i].line != t->highlights[w - 1].line) t->highlights[w++] = t->highlights[i];
    }
    t->nhighlights = w;
}

static void theos_marks_save(Theos *t) {
    if (!g_persist || t->doc_key[0] == '\0') return;
    char dir[1200];
    snprintf(dir, sizeof(dir), "%s/marks", g_state_dir);
    mkdir_p(dir);
    char path[1200];
    marks_path_for(t->doc_key, path, sizeof(path));
    StrBuf b = {0};
    char head[1200];
    snprintf(head, sizeof(head), "# path=%s\n", t->path);
    sb_puts(&b, head);
    for (int i = 0; i < t->nbookmarks; i++) {
        char row[64];
        snprintf(row, sizeof(row), "B\t%d\n", t->bookmarks[i]);
        sb_puts(&b, row);
    }
    for (int i = 0; i < t->nhighlights; i++) {
        char row[64];
        snprintf(row, sizeof(row), "H\t%d\t%d\n", t->highlights[i].line, t->highlights[i].color);
        sb_puts(&b, row);
    }
    atomic_write_file(path, b.buf != NULL ? b.buf : "", b.len);
    free(b.buf);
}

static void theos_marks_load(Theos *t) {
    t->nbookmarks = 0;
    t->nhighlights = 0;
    if (t->doc_key[0] == '\0') return;
    char path[1200];
    marks_path_for(t->doc_key, path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (f == NULL) return;
    char line[512];
    while (fgets(line, sizeof(line), f) != NULL) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (l < 2 || line[0] == '#') continue;
        if (line[0] == 'B' && line[1] == '\t') {
            int ln = atoi(line + 2);
            if (ln >= 0 && (uint32_t)ln < t->nlines && theos_bookmark_add(ln) < 0) {
                /* ignore */
            }
        } else if (line[0] == 'H' && line[1] == '\t') {
            char *tab = strchr(line + 2, '\t');
            int ln = atoi(line + 2);
            int color = tab != NULL ? atoi(tab + 1) : 0;
            if (color < 0 || color > 3) color = 0;
            if (ln >= 0 && (uint32_t)ln < t->nlines) theos_highlight_add(ln, color);
        }
    }
    fclose(f);
}

/* ---------- open / close ---------- */

void theos_close(void) {
    if (!g_theos_open) return;
    theos_position_save();
    if (g_theos.owns_data) free((void *)g_theos.data);
    else if (g_theos.data != NULL && g_theos.data != MAP_FAILED) munmap((void *)g_theos.data, g_theos.size);
    if (g_theos.fd >= 0) close(g_theos.fd);
    theos_lines_free(&g_theos);
    free(g_theos.chapters);
    free(g_theos.row_cum);
    free(g_theos.bookmarks);
    free(g_theos.highlights);
    theos_arena_free(&g_theos.arena);
    memset(&g_theos, 0, sizeof(g_theos));
    g_theos.fd = -1;
    g_theos_open = 0;
}

int theos_open_ex(const char *path, int restore_position) {
    theos_close();
    if (g_theos.fd == 0) g_theos.fd = -1;
    g_theos.fd = -1;
    g_theos.error[0] = '\0';
    if (path == NULL || path[0] == '\0') {
        set_error(g_theos.error, sizeof(g_theos.error), "no document path");
        return 0;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        set_error(g_theos.error, sizeof(g_theos.error), errno_text(errno));
        return 0;
    }
    if (S_ISDIR(st.st_mode)) {
        set_error(g_theos.error, sizeof(g_theos.error), "is a directory");
        return 0;
    }
    if (st.st_size <= 0) {
        set_error(g_theos.error, sizeof(g_theos.error), "file is empty");
        return 0;
    }
    if ((size_t)st.st_size > THEOS_MAX_DOC_BYTES) {
        set_error(g_theos.error, sizeof(g_theos.error), "file too large");
        return 0;
    }
    if (unsupported_doc_ext(path)) {
        set_error(g_theos.error, sizeof(g_theos.error), "unsupported document format (supported: text, Markdown, HTML, EPUB)");
        return 0;
    }
    const char *fmt = detect_format_ext(path);
    int ok;
    if (strcmp(fmt, "epub") == 0) ok = theos_load_epub(&g_theos, path, g_theos.error, sizeof(g_theos.error));
    else if (strcmp(fmt, "html") == 0) ok = theos_load_html(&g_theos, path, g_theos.error, sizeof(g_theos.error));
    else ok = theos_load_plain(&g_theos, path, g_theos.error, sizeof(g_theos.error));
    if (!ok) {
        char saved_err[256];
        copy_str(saved_err, sizeof(saved_err), g_theos.error);
        if (g_theos.data != NULL && !g_theos.owns_data && g_theos.data != MAP_FAILED) munmap((void *)g_theos.data, g_theos.size);
        if (g_theos.owns_data) free((void *)g_theos.data);
        if (g_theos.fd >= 0) close(g_theos.fd);
        memset(&g_theos, 0, sizeof(g_theos));
        g_theos.fd = -1;
        copy_str(g_theos.error, sizeof(g_theos.error), saved_err);
        return 0;
    }
    snprintf(g_theos.format, sizeof(g_theos.format), "%s", fmt);
    if (!theos_build_index(&g_theos)) {
        if (g_theos.owns_data) free((void *)g_theos.data);
        else munmap((void *)g_theos.data, g_theos.size);
        if (g_theos.fd >= 0) close(g_theos.fd);
        theos_lines_free(&g_theos);
        free(g_theos.chapters);
        memset(&g_theos, 0, sizeof(g_theos));
        g_theos.fd = -1;
        set_error(g_theos.error, sizeof(g_theos.error), "out of memory while indexing document");
        return 0;
    }
    make_abs_path(path, g_theos.path, sizeof(g_theos.path));
    doc_key_for(g_theos.path, g_theos.doc_key);
    /* title: HTML/EPUB <title>, else first heading near the top, else the file name */
    g_theos.title[0] = '\0';
    if (g_theos.query[0] != '\0') {
        copy_str(g_theos.title, sizeof(g_theos.title), g_theos.query);
    } else if (g_theos.nchapters > 0 && g_theos.chapters[0].line <= 20) {
        uint32_t tl = g_theos.chapters[0].title_len;
        if (tl > sizeof(g_theos.title) - 1) tl = sizeof(g_theos.title) - 1;
        memcpy(g_theos.title, g_theos.data + g_theos.chapters[0].title_off, tl);
        g_theos.title[tl] = '\0';
    } else {
        copy_str(g_theos.title, sizeof(g_theos.title), path_basename(path));
        strip_extension(g_theos.title);
    }
    sanitize_field(g_theos.title, sizeof(g_theos.title));
    if (g_theos.title[0] == '\0') copy_str(g_theos.title, sizeof(g_theos.title), "Untitled");
    g_theos.wrap_cols = 0;
    g_theos.total_rows = g_theos.nlines;
    g_theos.cur_line = 0;
    g_theos.cur_row_off = 0;
    g_theos.highlight_line = -1;
    g_theos.match_count = 0;
    g_theos.match_index = 0;
    g_theos.query[0] = '\0';
    theos_marks_load(&g_theos);
    if (restore_position && g_persist) {
        if (g_nlib == 0) theos_library_reload();
        LibEntry *e = lib_find(g_theos.path);
        if (e != NULL) {
            int ln = e->line;
            if (ln < 0) ln = 0;
            if ((uint32_t)ln >= g_theos.nlines) ln = g_theos.nlines > 0 ? (int)g_theos.nlines - 1 : 0;
            g_theos.cur_line = ln;
            g_theos.cur_row_off = e->row_off < 0 ? 0 : e->row_off;
        }
    }
    if (g_persist && g_nlib == 0) theos_library_reload();
    g_theos_open = 1;
    if (g_persist) {
        library_touch_current();
        copy_str(g_settings.last_document, sizeof(g_settings.last_document), g_theos.path);
        theos_settings_save();
    }
    return 1;
}

int theos_open(const char *path) {
    return theos_open_ex(path, 0);
}

const char *theos_error(void) {
    return g_theos.error;
}

const char *theos_path(void) {
    return g_theos.path;
}

const char *theos_title(void) {
    return g_theos.title;
}

const char *theos_format(void) {
    return g_theos.format;
}

size_t theos_file_size(void) {
    return g_theos.size;
}

int theos_total_lines(void) {
    return (int)g_theos.nlines;
}

int theos_total_chapters(void) {
    return (int)g_theos.nchapters;
}

int theos_chapter_line(int i) {
    if (i < 0 || (uint32_t)i >= g_theos.nchapters) return 0;
    return (int)g_theos.chapters[i].line;
}

void theos_chapter_info(int i, const char **title, uint32_t *len) {
    if (i < 0 || (uint32_t)i >= g_theos.nchapters) {
        if (title != NULL) *title = "";
        if (len != NULL) *len = 0;
        return;
    }
    if (title != NULL) *title = g_theos.data + g_theos.chapters[i].title_off;
    if (len != NULL) *len = g_theos.chapters[i].title_len;
}

int theos_chapter_level(int i) {
    if (i < 0 || (uint32_t)i >= g_theos.nchapters) return 1;
    return (int)g_theos.chapters[i].level;
}

int theos_chapter_of_line(int line) {
    int found = 0;
    if (g_theos.nchapters == 0) return -1;
    uint32_t lo = 0, hi = g_theos.nchapters;
    while (lo + 1 < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if ((int)g_theos.chapters[mid].line <= line) lo = mid;
        else hi = mid;
    }
    found = (int)lo;
    if ((int)g_theos.chapters[0].line > line) return -1;
    return found;
}

/* ---------- wrap index, layout, pagination ---------- */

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

static int theos_rebuild_row_index(Theos *t) {
    if (t->row_cum_cap < t->nlines) {
        uint32_t nc = t->nlines < 1024 ? 1024 : t->nlines;
        uint32_t *ni = (uint32_t *)realloc(t->row_cum, sizeof(uint32_t) * (size_t)nc);
        if (ni == NULL) return 0;
        t->row_cum = ni;
        t->row_cum_cap = nc;
    }
    uint64_t total = 0;
    for (uint32_t i = 0; i < t->nlines; i++) {
        TheosLine *ln = theos_line_at(t, i);
        uint32_t len = ln != NULL ? trim_right_len(t->data + ln->off, ln->len) : 0;
        uint32_t rows = 1;
        if (t->wrap_cols > 0 && ln != NULL) rows = count_rows_line(t->data + ln->off, len, t->wrap_cols);
        total += rows;
        if (total > 0xFFFFFFFEu) total = 0xFFFFFFFEu;
        t->row_cum[i] = (uint32_t)total;
    }
    if (total > 0xFFFFFFFEu) total = 0xFFFFFFFEu;
    t->total_rows = (uint32_t)total;
    return 1;
}

int theos_set_wrap(int cols) {
    if (cols < 0) cols = 0;
    if (cols == g_theos.wrap_cols && g_theos.row_cum != NULL) return 1;
    g_theos.wrap_cols = cols;
    return theos_rebuild_row_index(&g_theos);
}

uint32_t theos_total_rows(void) {
    return g_theos.total_rows;
}

int theos_line_row_index(int line, int row_off) {
    if (g_theos.nlines == 0) return 0;
    if (line < 0) line = 0;
    if ((uint32_t)line >= g_theos.nlines) line = (int)g_theos.nlines - 1;
    uint32_t before = line > 0 && g_theos.row_cum != NULL ? g_theos.row_cum[line - 1] : 0;
    if (row_off < 0) row_off = 0;
    uint32_t rows_here = 1;
    if (g_theos.row_cum != NULL) rows_here = g_theos.row_cum[line] - before;
    if ((uint32_t)row_off >= rows_here) row_off = (int)rows_here - 1;
    return (int)(before + (uint32_t)row_off);
}

int theos_row_to_line(int row, int *row_off) {
    if (g_theos.nlines == 0 || row < 0) {
        if (row_off != NULL) *row_off = 0;
        return 0;
    }
    if ((uint32_t)row >= g_theos.total_rows) row = (int)g_theos.total_rows - 1;
    if (g_theos.row_cum == NULL) {
        if (row_off != NULL) *row_off = 0;
        return row < 0 ? 0 : row;
    }
    uint32_t lo = 0, hi = g_theos.nlines;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if ((int)g_theos.row_cum[mid] <= row) lo = mid + 1;
        else hi = mid;
    }
    uint32_t line = lo < g_theos.nlines ? lo : g_theos.nlines - 1;
    uint32_t before = line > 0 ? g_theos.row_cum[line - 1] : 0;
    if (row_off != NULL) *row_off = row - (int)before;
    return (int)line;
}

static int theos_emit_row(Theos *t, TheosArena *arena, int row_index, uint32_t li, uint32_t row_off, TheosRow *out) {
    TheosLine *ln = theos_line_at(t, li);
    if (ln == NULL) return 0;
    uint32_t len = trim_right_len(t->data + ln->off, ln->len);
    uint32_t cl = 0, ns = 0;
    uint32_t start = 0;
    for (uint32_t k = 0; k < row_off; k++) {
        if (!wrap_chunk(t->data + ln->off, len, t->wrap_cols, start, &cl, &ns)) break;
        if (ns <= start) break;
        start = ns;
    }
    if (!wrap_chunk(t->data + ln->off, len, t->wrap_cols, start, &cl, &ns)) {
        cl = 0;
    }
    TheosRow *r = (TheosRow *)theos_arena_alloc(arena, sizeof(TheosRow));
    if (r == NULL) return 0;
    r->ptr = t->data + ln->off + start;
    r->len = cl;
    r->col = start;
    r->line = (int)li;
    r->row = row_index;
    uint32_t prefix = 0;
    int level = 1;
    uint32_t left = trim_left_len(r->ptr, cl);
    if (cl > 0 && r->ptr[0] == '#') r->style = 2;
    else if (left > 0 && theos_is_heading(r->ptr + (cl - left), left, &prefix, &level)) r->style = 2;
    else if (cl == 0) r->style = 1;
    else if (g_theos.highlight_line == (int)li) r->style = 3;
    else r->style = 0;
    out[0] = *r;
    return 1;
}

int theos_fill_rows(int first_row, int max_rows) {
    if (max_rows > 256) max_rows = 256;
    if (max_rows < 0) max_rows = 0;
    theos_arena_reset(&g_theos.arena);
    int n = 0;
    if (g_theos.nlines == 0 || g_theos.total_rows == 0) {
        g_theos.row_count = 0;
        return 0;
    }
    if (first_row < 0) first_row = 0;
    if ((uint32_t)first_row >= g_theos.total_rows) {
        g_theos.row_count = 0;
        return 0;
    }
    int row_off = 0;
    int line = theos_row_to_line(first_row, &row_off);
    int cur_row = first_row;
    while (n < max_rows && (uint32_t)cur_row < g_theos.total_rows && (uint32_t)line < g_theos.nlines) {
        if (!theos_emit_row(&g_theos, &g_theos.arena, cur_row, (uint32_t)line, (uint32_t)row_off, &g_theos.rows[n])) break;
        n++;
        cur_row++;
        row_off++;
        uint32_t before = line > 0 && g_theos.row_cum != NULL ? g_theos.row_cum[line - 1] : 0;
        uint32_t rows_here = g_theos.row_cum != NULL ? g_theos.row_cum[line] - before : 1;
        if ((uint32_t)row_off >= rows_here) {
            line++;
            row_off = 0;
        }
    }
    g_theos.row_count = n;
    return n;
}

const TheosRow *theos_rows(void) {
    return g_theos.rows;
}

int theos_row_count(void) {
    return g_theos.row_count;
}

int theos_page_count(int rows_per_page) {
    if (rows_per_page <= 0) rows_per_page = 1;
    if (g_theos.total_rows == 0) return 0;
    return (int)(((uint64_t)g_theos.total_rows + (uint64_t)rows_per_page - 1) / (uint64_t)rows_per_page);
}

int theos_page_start_row(int page, int rows_per_page) {
    if (rows_per_page <= 0) rows_per_page = 1;
    if (page < 0) page = 0;
    int start = page * rows_per_page;
    if ((uint32_t)start >= g_theos.total_rows) start = (int)g_theos.total_rows - 1;
    if (start < 0) start = 0;
    return start;
}

int theos_page_of_row(int row, int rows_per_page) {
    if (rows_per_page <= 0) rows_per_page = 1;
    if (row < 0) row = 0;
    return row / rows_per_page;
}

/* ---------- search ---------- */

static int theos_line_of_offset(const Theos *t, size_t off) {
    uint32_t lo = 0;
    uint32_t hi = t->nlines;
    while (lo + 1 < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        TheosLine *ln = theos_line_at(t, mid);
        if (ln != NULL && ln->off <= off) lo = mid;
        else hi = mid;
    }
    return (int)lo;
}

static int theos_search_all(Theos *t, CPLUS_NULLABLE const char *term, int *out, int max_out) {
    const char *q = term;
    int n = 0;
    if (q == NULL || q[0] == '\0') return 0;
    int *dst = out;
    size_t tl = strlen(q);
    snprintf(g_theos.query, sizeof(g_theos.query), "%s", q);
    int last_line = -1;
    unsigned char first = (unsigned char)tolower((unsigned char)q[0]);
    for (size_t i = 0; i + tl <= t->size; i++) {
        if ((unsigned char)tolower((unsigned char)t->data[i]) != first) continue;
        if (strncasecmp(t->data + i, q, tl) != 0) continue;
        int ln = theos_line_of_offset(t, i);
        if (ln != last_line) {
            if (n < max_out) dst[n] = ln;
            n++;
            last_line = ln;
            if (n >= THEOS_MAX_MATCHES) break;
        }
    }
    return n;
}

int theos_search(const char *term, int from_line, int max_results) {
    (void)max_results;
    int total = theos_search_all(&g_theos, term, g_theos.match_lines, THEOS_MAX_MATCHES);
    g_theos.match_count = total < THEOS_MAX_MATCHES ? total : THEOS_MAX_MATCHES;
    if (g_theos.match_count == 0) {
        g_theos.highlight_line = -1;
        g_theos.match_index = 0;
        return 0;
    }
    int pick = 0;
    if (from_line >= 0) {
        int found = 0;
        for (int i = 0; i < g_theos.match_count; i++) {
            if (g_theos.match_lines[i] > from_line) {
                pick = i;
                found = 1;
                break;
            }
        }
        if (!found) pick = 0;
    }
    g_theos.match_index = pick;
    g_theos.highlight_line = g_theos.match_lines[pick];
    return total;
}

int theos_search_step(int delta) {
    if (g_theos.match_count <= 0) return 0;
    int i = g_theos.match_index + delta;
    while (i < 0) i += g_theos.match_count;
    while (i >= g_theos.match_count) i -= g_theos.match_count;
    g_theos.match_index = i;
    g_theos.highlight_line = g_theos.match_lines[i];
    return g_theos.highlight_line;
}

int theos_match_total(void) {
    return g_theos.match_count;
}

int theos_match_line(int i) {
    if (i < 0 || i >= g_theos.match_count) return -1;
    return g_theos.match_lines[i];
}

int theos_highlight_line(void) {
    return g_theos.highlight_line;
}

void theos_clear_highlight(void) {
    g_theos.highlight_line = -1;
    g_theos.match_count = 0;
    g_theos.match_index = 0;
    g_theos.query[0] = '\0';
}

/* ---------- bookmarks & highlights ---------- */

int theos_bookmark_at(int line) {
    for (int i = 0; i < g_theos.nbookmarks; i++) {
        if (g_theos.bookmarks[i] == line) return 1;
    }
    return 0;
}

int theos_bookmark_add(int line) {
    if (line < 0 || (uint32_t)line >= g_theos.nlines) return 0;
    if (theos_bookmark_at(line)) return 0;
    if (g_theos.nbookmarks == g_theos.bookmarks_cap) {
        int nc = g_theos.bookmarks_cap == 0 ? 16 : g_theos.bookmarks_cap * 2;
        int *nb = (int *)realloc(g_theos.bookmarks, sizeof(int) * (size_t)nc);
        if (nb == NULL) return 0;
        g_theos.bookmarks = nb;
        g_theos.bookmarks_cap = nc;
    }
    g_theos.bookmarks[g_theos.nbookmarks++] = line;
    marks_sort_and_dedupe(&g_theos);
    theos_marks_save(&g_theos);
    return 1;
}

int theos_bookmark_remove(int line) {
    for (int i = 0; i < g_theos.nbookmarks; i++) {
        if (g_theos.bookmarks[i] == line) {
            for (int j = i; j + 1 < g_theos.nbookmarks; j++) g_theos.bookmarks[j] = g_theos.bookmarks[j + 1];
            g_theos.nbookmarks--;
            theos_marks_save(&g_theos);
            return 1;
        }
    }
    return 0;
}

int theos_bookmark_toggle(int line) {
    if (theos_bookmark_at(line)) {
        theos_bookmark_remove(line);
        return 0;
    }
    theos_bookmark_add(line);
    return 1;
}

int theos_bookmark_count(void) {
    return g_theos.nbookmarks;
}

int theos_bookmark_at_index(int i) {
    if (i < 0 || i >= g_theos.nbookmarks) return -1;
    return g_theos.bookmarks[i];
}

int theos_bookmark_next(int line) {
    for (int i = 0; i < g_theos.nbookmarks; i++) {
        if (g_theos.bookmarks[i] > line) return g_theos.bookmarks[i];
    }
    return -1;
}

int theos_bookmark_prev(int line) {
    int best = -1;
    for (int i = 0; i < g_theos.nbookmarks; i++) {
        if (g_theos.bookmarks[i] < line) best = g_theos.bookmarks[i];
    }
    return best;
}

int theos_highlight_color(int line) {
    for (int i = 0; i < g_theos.nhighlights; i++) {
        if (g_theos.highlights[i].line == line) return g_theos.highlights[i].color;
    }
    return -1;
}

int theos_highlight_add(int line, int color) {
    if (line < 0 || (uint32_t)line >= g_theos.nlines) return 0;
    if (color < 0 || color > 3) color = 0;
    for (int i = 0; i < g_theos.nhighlights; i++) {
        if (g_theos.highlights[i].line == line) {
            g_theos.highlights[i].color = color;
            theos_marks_save(&g_theos);
            return 1;
        }
    }
    if (g_theos.nhighlights == g_theos.highlights_cap) {
        int nc = g_theos.highlights_cap == 0 ? 16 : g_theos.highlights_cap * 2;
        TheosHighlight *nh = (TheosHighlight *)realloc(g_theos.highlights, sizeof(TheosHighlight) * (size_t)nc);
        if (nh == NULL) return 0;
        g_theos.highlights = nh;
        g_theos.highlights_cap = nc;
    }
    g_theos.highlights[g_theos.nhighlights].line = line;
    g_theos.highlights[g_theos.nhighlights].color = color;
    g_theos.nhighlights++;
    marks_sort_and_dedupe(&g_theos);
    theos_marks_save(&g_theos);
    return 1;
}

int theos_highlight_remove(int line) {
    for (int i = 0; i < g_theos.nhighlights; i++) {
        if (g_theos.highlights[i].line == line) {
            for (int j = i; j + 1 < g_theos.nhighlights; j++) g_theos.highlights[j] = g_theos.highlights[j + 1];
            g_theos.nhighlights--;
            theos_marks_save(&g_theos);
            return 1;
        }
    }
    return 0;
}

int theos_highlight_toggle(int line, int color) {
    if (theos_highlight_color(line) >= 0) {
        theos_highlight_remove(line);
        return 0;
    }
    theos_highlight_add(line, color);
    return 1;
}

int theos_highlight_count(void) {
    return g_theos.nhighlights;
}

void theos_highlight_info(int i, int *line, int *color) {
    if (line != NULL) *line = -1;
    if (color != NULL) *color = 0;
    if (i < 0 || i >= g_theos.nhighlights) return;
    if (line != NULL) *line = g_theos.highlights[i].line;
    if (color != NULL) *color = g_theos.highlights[i].color;
}

void theos_marks_clear(void) {
    g_theos.nbookmarks = 0;
    g_theos.nhighlights = 0;
    theos_marks_save(&g_theos);
}

/* ---------- position ---------- */

void theos_set_position(int line, int row_off) {
    if (g_theos.nlines == 0) {
        g_theos.cur_line = 0;
        g_theos.cur_row_off = 0;
        return;
    }
    if (line < 0) line = 0;
    if ((uint32_t)line >= g_theos.nlines) line = (int)g_theos.nlines - 1;
    if (row_off < 0) row_off = 0;
    g_theos.cur_line = line;
    g_theos.cur_row_off = row_off;
}

int theos_position_line(void) {
    return g_theos.cur_line;
}

int theos_position_row_off(void) {
    return g_theos.cur_row_off;
}

double theos_position_percent(void) {
    if (g_theos.nlines == 0) return 0.0;
    if (g_theos.total_rows > 1 && g_theos.row_cum != NULL) {
        int row = theos_line_row_index(g_theos.cur_line, g_theos.cur_row_off);
        double p = 100.0 * (double)row / (double)(g_theos.total_rows - 1);
        if (p < 0.0) p = 0.0;
        if (p > 100.0) p = 100.0;
        return p;
    }
    if (g_theos.nlines <= 1) return 0.0;
    double p = 100.0 * (double)g_theos.cur_line / (double)(g_theos.nlines - 1);
    if (p < 0.0) p = 0.0;
    if (p > 100.0) p = 100.0;
    return p;
}

static void library_update_position(void) {
    if (!g_persist || !g_theos_open) return;
    LibEntry *e = lib_find(g_theos.path);
    if (e == NULL) {
        library_touch_current();
        return;
    }
    e->line = g_theos.cur_line;
    e->row_off = g_theos.cur_row_off;
    e->percent = theos_position_percent();
    library_save();
}

void theos_position_save(void) {
    if (!g_theos_open) return;
    library_update_position();
}

int theos_goto_line(int line1) {
    if (g_theos.nlines == 0) return 0;
    int line = line1 - 1;
    if (line < 0) line = 0;
    if ((uint32_t)line >= g_theos.nlines) line = (int)g_theos.nlines - 1;
    g_theos.cur_line = line;
    g_theos.cur_row_off = 0;
    library_update_position();
    return line + 1;
}

int theos_goto_percent(double pct) {
    if (g_theos.nlines == 0) return 0;
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    int line = (int)((double)(g_theos.nlines - 1) * (pct / 100.0) + 0.5);
    g_theos.cur_line = line;
    g_theos.cur_row_off = 0;
    library_update_position();
    return line + 1;
}

/* ---------- bench ---------- */

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    if (da < db) return -1;
    if (da > db) return 1;
    return 0;
}

static int theos_bench_scroll(int frames) {
    if (!g_theos_open) {
        fprintf(stderr, "theos: no file loaded\n");
        return 1;
    }
    if (frames < 1000) frames = 1000;
    const int batch = 100;
    int nsamples = frames / batch;
    double *samples = (double *)malloc(sizeof(double) * (size_t)nsamples);
    if (samples == NULL) return 1;
    TheosRow rows[64];
    int viewport_rows = 42;
    uint32_t span = g_theos.total_rows > (uint32_t)(viewport_rows + 1) ? g_theos.total_rows - (uint32_t)(viewport_rows + 1) : 1;
    struct timespec t0;
    struct timespec t1;
    int rows_total = 0;
    int junk = 0;
    int first = 0;
    for (int s = 0; s < nsamples; s++) {
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int b = 0; b < batch; b++) {
            theos_arena_reset(&g_theos.arena);
            int n = theos_fill_rows(first, viewport_rows);
            for (int r = 0; r < n; r++) {
                rows_total++;
                junk += (int)rows[r].len + rows[r].style;
            }
            first += 37;
            while (first >= (int)span) first -= (int)span;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double us = (double)(t1.tv_sec - t0.tv_sec) * 1e6 + (double)(t1.tv_nsec - t0.tv_nsec) / 1000.0;
        samples[s] = us / (double)batch;
    }
    double sum = 0;
    for (int i = 0; i < nsamples; i++) sum += samples[i];
    double avg = sum / (double)nsamples;
    qsort(samples, (size_t)nsamples, sizeof(double), cmp_double);
    double p50 = samples[nsamples / 2];
    double p95 = samples[(int)(nsamples * 0.95)];
    double mx = samples[nsamples - 1];
    int total_frames = nsamples * batch;
    printf("frames=%d rows_per_frame=%d avg_us=%.3f p50_us=%.3f p95_us=%.3f max_us=%.3f rows_per_sec=%.1f\n",
           total_frames, viewport_rows, avg, p50, p95, mx, (double)rows_total / (sum * batch) * 1e6);
    free(samples);
    return 0 + (junk & 0);
}

/* ---------- selftest ---------- */

static int st_pass = 0;
static int st_total = 0;

static void st_check(int cond, const char *msg) {
    st_total++;
    if (cond) st_pass++;
    else printf("FAIL: %s\n", msg);
}

static int theos_selftest(const char *path) {
    st_pass = 0;
    st_total = 0;
    int ok = theos_open_ex(path, 0);
    st_check(ok && g_theos.nlines > 0 && g_theos.size > 0 && g_theos.data != NULL, "open");
    if (!ok) {
        printf("SELFTEST FAIL 0/1\n");
        return 1;
    }
    st_check(g_theos.nchapters >= 3, "chapters >= 3");
    int found = theos_search_all(&g_theos, "fuzzy", g_theos.match_lines, THEOS_MAX_MATCHES);
    st_check(found > 0, "search hits");
    TheosRow rows[64];
    theos_arena_reset(&g_theos.arena);
    int n = theos_fill_rows(0, 20);
    st_check(n == 20 && g_theos.rows[0].line == 0 && g_theos.rows[0].ptr >= g_theos.data && g_theos.rows[0].ptr < g_theos.data + g_theos.size, "layout 20 rows");
    int mono = 1;
    uint32_t prev = 0;
    for (uint32_t i = 0; i < g_theos.nlines; i++) {
        TheosLine *ln = theos_line_at(&g_theos, i);
        if (ln == NULL || ln->off < prev || (size_t)ln->off + ln->len > g_theos.size) {
            mono = 0;
            break;
        }
        prev = ln->off;
    }
    st_check(mono, "line index monotonic");
    if (g_theos.nlines > THEOS_LINES_PER_PAGE + 10) {
        TheosLine *a = theos_line_at(&g_theos, THEOS_LINES_PER_PAGE - 1);
        TheosLine *b = theos_line_at(&g_theos, THEOS_LINES_PER_PAGE);
        st_check(a != NULL && b != NULL && a->off < b->off, "page boundary lookup");
    } else {
        st_check(1, "page boundary lookup (small)");
    }
    theos_fill_rows(0, 30);
    uint32_t pages_before = g_theos.arena.pages;
    theos_fill_rows(0, 30);
    int after = g_theos.arena.live_allocs;
    uint32_t pages_after = g_theos.arena.pages;
    st_check(after == 30 && pages_before == pages_after, "arena reuse");
    /* wrapping + pagination */
    theos_set_wrap(40);
    st_check(g_theos.total_rows >= g_theos.nlines, "wrap rows >= lines");
    int wrap_ok = 1;
    for (int i = 0; i < 10; i++) {
        int ro = 0;
        int rli = theos_row_to_line(i * 7, &ro);
        int back = theos_line_row_index(rli, ro);
        if (back != i * 7) { wrap_ok = 0; break; }
    }
    st_check(wrap_ok, "row/line roundtrip");
    int pc = theos_page_count(42);
    st_check(pc >= 1 && theos_page_start_row(1, 42) == 42 && theos_page_of_row(84, 42) == 2, "pagination math");
    theos_set_wrap(0);
    st_check(g_theos.total_rows == g_theos.nlines, "no-wrap rows == lines");
    /* search stepping */
    theos_search("fuzzy", 0, 0);
    int m1 = theos_highlight_line();
    theos_search_step(1);
    int m2 = theos_highlight_line();
    st_check(m1 >= 0 && m2 >= 0 && m1 != m2, "search next");
    theos_search_step(-1);
    st_check(theos_highlight_line() == m1, "search prev");
    theos_clear_highlight();
    /* marks in memory (persistence disabled for selftest) */
    int was = g_persist;
    g_persist = 0;
    int bm_ok = theos_bookmark_add(3) == 1 && theos_bookmark_at(3) && theos_bookmark_count() == 1;
    theos_bookmark_remove(3);
    bm_ok = bm_ok && !theos_bookmark_at(3);
    st_check(bm_ok, "bookmark add/remove");
    int hl_ok = theos_highlight_add(5, 2) == 1 && theos_highlight_color(5) == 2;
    theos_highlight_remove(5);
    hl_ok = hl_ok && theos_highlight_color(5) == -1;
    st_check(hl_ok, "highlight add/remove");
    g_persist = was;
    /* chapter ordering and levels */
    int ch_ok = g_theos.nchapters > 0;
    for (uint32_t i = 1; i < g_theos.nchapters; i++) {
        if (g_theos.chapters[i].line <= g_theos.chapters[i - 1].line) ch_ok = 0;
    }
    st_check(ch_ok, "chapters strictly increasing");
    /* title and format */
    st_check(theos_title()[0] != '\0' && theos_format()[0] != '\0', "title and format set");
    /* goto/position */
    theos_goto_line(10);
    st_check(theos_position_line() == 9, "goto line");
    theos_goto_percent(50.0);
    st_check(theos_position_percent() >= 40.0 && theos_position_percent() <= 60.0, "goto percent");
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
    int miss = theos_open_ex("/nonexistent/theos-missing.txt", 0);
    st_check(miss == 0 && theos_error()[0] != '\0', "missing file error");
    int bin = theos_open_ex(tmp_path, 0);
    st_check(bin == 0 && theos_error()[0] != '\0', "binary file error");
    unlink(tmp_path);
    if (ok) theos_close();
    printf("theos-reader selftest: %d/%d checks\n", st_pass, st_total);
    if (st_pass == st_total) {
        printf("SELFTEST PASS %d/%d\n", st_pass, st_total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d\n", st_pass, st_total);
    return 1;
}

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

typedef struct {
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
} Ui;

static const int *theme_color(const Ui *u, int idx) {
    int t = u->theme;
    if (t < 0 || t > 3) t = 0;
    return THEME[t][idx];
}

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

static void ui_status(Ui *u, const char *msg) {
    copy_str(u->status, sizeof(u->status), msg);
    u->status_until = SDL_GetTicks() + 2600;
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
static int top_line_of(Ui *u, int *row_off) {
    return theos_row_to_line(u->first_row, row_off);
}

static void clamp_first_row(Ui *u) {
    uint32_t total = theos_total_rows();
    if (total == 0) {
        u->first_row = 0;
        return;
    }
    if (u->page_mode) {
        int pages = theos_page_count(u->rows_pp);
        if (pages < 1) pages = 1;
        int page = theos_page_of_row(u->first_row, u->rows_pp);
        if (page >= pages) page = pages - 1;
        u->first_row = page * u->rows_pp;
        if ((uint32_t)u->first_row >= total) {
            int last_page = pages - 1;
            if (last_page < 0) last_page = 0;
            u->first_row = last_page * u->rows_pp;
        }
    } else {
        int max_first = (int)total - u->rows_pp;
        if (max_first < 0) max_first = 0;
        if (u->first_row > max_first) u->first_row = max_first;
        if (u->first_row < 0) u->first_row = 0;
    }
}

static void jump_to_line(Ui *u, int line) {
    if (line < 0) line = 0;
    int row = theos_line_row_index(line, 0);
    if (u->page_mode) {
        int page = theos_page_of_row(row, u->rows_pp);
        u->first_row = page * u->rows_pp;
    } else {
        u->first_row = row - (u->page_mode ? 0 : 2);
        if (u->first_row < 0) u->first_row = 0;
    }
    clamp_first_row(u);
}

static void apply_layout(Ui *u) {
    int new_lh = (8 * u->font_scale * u->line_spacing + 50) / 100;
    if (new_lh < 8 * u->font_scale + 2) new_lh = 8 * u->font_scale + 2;
    u->line_h = new_lh;
    u->cell_w = 8 * u->font_scale;
    int avail_w = u->win_w - THEOS_MARGIN_X - THEOS_GUTTER - 8;
    int new_cols = avail_w / u->cell_w;
    if (new_cols < 24) new_cols = 24;
    u->cols = new_cols;
    int avail_h = u->win_h - THEOS_TOP_BAR - THEOS_BOTTOM_BAR - 14;
    int new_rows = avail_h / u->line_h;
    if (new_rows < 4) new_rows = 4;
    if (new_rows > 120) new_rows = 120;
    u->rows_pp = new_rows;
    theos_set_wrap(u->wrap_on ? u->cols : 0);
    clamp_first_row(u);
}

static void refresh_query(Ui *u) {
    if (u->query[0] == '\0') {
        theos_clear_highlight();
        return;
    }
    int ro = 0;
    int top_line = top_line_of(u, &ro);
    theos_search(u->query, top_line - 1, 0);
    u->search_moved = 1;
}

static void gui_open_path(Ui *u, const char *path) {
    if (!theos_open_ex(path, 1)) {
        char msg[260];
        snprintf(msg, sizeof(msg), "Cannot open: %s", theos_error());
        ui_status(u, msg);
        return;
    }
    u->theme = 0;
    for (int i = 0; i < 4; i++) {
        if (strcmp(g_settings.theme, THEME_NAMES[i]) == 0) u->theme = i;
    }
    u->font_scale = g_settings.font_scale;
    u->line_spacing = g_settings.line_spacing;
    u->page_mode = g_settings.page_mode;
    u->wrap_on = g_settings.wrap;
    u->search_open = 0;
    u->query[0] = '\0';
    u->toc_open = 0;
    u->lib_open = 0;
    u->marks_open = 0;
    u->help_open = 0;
    theos_clear_highlight();
    int ro = 0;
    int line = theos_position_line();
    int row_off = theos_position_row_off();
    apply_layout(u);
    u->first_row = theos_line_row_index(line, row_off);
    clamp_first_row(u);
    char msg[260];
    snprintf(msg, sizeof(msg), "Opened %s", theos_title());
    ui_status(u, msg);
}

static void toggle_page_mode(Ui *u) {
    u->page_mode = !u->page_mode;
    g_settings.page_mode = u->page_mode;
    theos_settings_save();
    int ro = 0;
    int line = top_line_of(u, &ro);
    apply_layout(u);
    if (u->page_mode) {
        int row = theos_line_row_index(line, ro);
        u->first_row = theos_page_of_row(row, u->rows_pp) * u->rows_pp;
    } else {
        u->first_row = theos_line_row_index(line, ro);
    }
    clamp_first_row(u);
    ui_status(u, u->page_mode ? "Paged mode on (Left/Right turn pages)" : "Continuous scroll mode");
}

static void cycle_theme(Ui *u) {
    u->theme = (u->theme + 1) % 4;
    copy_str(g_settings.theme, sizeof(g_settings.theme), THEME_NAMES[u->theme]);
    theos_settings_save();
    char msg[80];
    snprintf(msg, sizeof(msg), "Theme: %s", THEME_NAMES[u->theme]);
    ui_status(u, msg);
}

static void change_zoom(Ui *u, int delta) {
    if (delta == 0) {
        u->font_scale = 2;
        u->line_spacing = 140;
    } else {
        int ns = u->font_scale + delta;
        if (ns < 1) ns = 1;
        if (ns > 3) ns = 3;
        u->font_scale = ns;
    }
    g_settings.font_scale = u->font_scale;
    g_settings.line_spacing = u->line_spacing;
    theos_settings_save();
    int ro = 0;
    int line = top_line_of(u, &ro);
    apply_layout(u);
    u->first_row = theos_line_row_index(line, ro);
    clamp_first_row(u);
    char msg[80];
    snprintf(msg, sizeof(msg), "Text size %d  spacing %d%%", u->font_scale, u->line_spacing);
    ui_status(u, msg);
}

static void change_spacing(Ui *u, int delta) {
    int ns = u->line_spacing + delta;
    if (ns < 100) ns = 100;
    if (ns > 250) ns = 250;
    u->line_spacing = ns;
    g_settings.line_spacing = ns;
    theos_settings_save();
    int ro = 0;
    int line = top_line_of(u, &ro);
    apply_layout(u);
    u->first_row = theos_line_row_index(line, ro);
    clamp_first_row(u);
    char msg[80];
    snprintf(msg, sizeof(msg), "Line spacing %d%%", u->line_spacing);
    ui_status(u, msg);
}

static void page_turn(Ui *u, int delta) {
    if (u->page_mode) {
        int pages = theos_page_count(u->rows_pp);
        int page = theos_page_of_row(u->first_row, u->rows_pp) + delta;
        if (page < 0) page = 0;
        if (page >= pages) page = pages - 1;
        u->first_row = page * u->rows_pp;
    } else {
        u->first_row += delta * (u->rows_pp - 2);
    }
    clamp_first_row(u);
    u->dirty_pos = 1;
}

static void scroll_rows(Ui *u, int delta) {
    if (u->page_mode) {
        int pages = theos_page_count(u->rows_pp);
        int cur = theos_page_of_row(u->first_row, u->rows_pp);
        int page = cur + delta;
        if (page < 0) page = 0;
        if (page >= pages) page = pages - 1;
        u->first_row = page * u->rows_pp;
    } else {
        u->first_row += delta;
    }
    clamp_first_row(u);
    u->dirty_pos = 1;
}

static void goto_chapter(Ui *u, int delta) {
    int ro = 0;
    int line = top_line_of(u, &ro);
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
    jump_to_line(u, theos_chapter_line(target));
    char msg[200];
    const char *ct = "";
    uint32_t cl = 0;
    theos_chapter_info(target, &ct, &cl);
    int cp = cl > 80 ? 80 : (int)cl;
    snprintf(msg, sizeof(msg), "Chapter %d/%d: %.*s", target + 1, nc, cp, ct);
    ui_status(u, msg);
}

static void toggle_bookmark(Ui *u) {
    int ro = 0;
    int line = top_line_of(u, &ro);
    int added = theos_bookmark_toggle(line);
    char msg[120];
    snprintf(msg, sizeof(msg), "%s bookmark at line %d (%d total)", added ? "Added" : "Removed", line + 1, theos_bookmark_count());
    ui_status(u, msg);
}

static void toggle_highlight(Ui *u, int cycle) {
    int ro = 0;
    int line = top_line_of(u, &ro);
    int cur = theos_highlight_color(line);
    if (cycle) {
        int nc = cur < 0 ? 0 : (cur + 1) % 4;
        if (cur == 3) {
            theos_highlight_remove(line);
            ui_status(u, "Highlight removed");
        } else {
            theos_highlight_add(line, nc);
            char msg[80];
            snprintf(msg, sizeof(msg), "Highlight color %d", nc + 1);
            ui_status(u, msg);
        }
        return;
    }
    int on = theos_highlight_toggle(line, 0);
    char msg[120];
    snprintf(msg, sizeof(msg), "%s highlight at line %d", on ? "Added" : "Removed", line + 1);
    ui_status(u, msg);
}

static void jump_bookmark(Ui *u, int dir) {
    int ro = 0;
    int line = top_line_of(u, &ro);
    if (theos_bookmark_count() == 0) {
        ui_status(u, "No bookmarks in this document");
        return;
    }
    int target = dir > 0 ? theos_bookmark_next(line) : theos_bookmark_prev(line);
    if (target < 0) target = dir > 0 ? theos_bookmark_at_index(0) : theos_bookmark_at_index(theos_bookmark_count() - 1);
    if (target >= 0) {
        jump_to_line(u, target);
        char msg[80];
        snprintf(msg, sizeof(msg), "Bookmark line %d", target + 1);
        ui_status(u, msg);
    }
}

static void jump_highlight_line(Ui *u) {
    int hl = theos_highlight_line();
    if (hl >= 0) {
        jump_to_line(u, hl);
    }
}

static void ui_command(Ui *u, int cmd) {
    switch (cmd) {
        case CMD_OPEN_LIBRARY:
            theos_library_reload();
            u->lib_open = 1;
            u->lib_sel = 0;
            u->lib_scroll = 0;
            u->search_open = 0;
            u->toc_open = 0;
            u->marks_open = 0;
            u->help_open = 0;
            break;
        case CMD_FIND:
            u->search_open = 1;
            u->query[0] = '\0';
            u->search_dirty = 0;
            u->search_moved = 0;
            u->toc_open = 0;
            u->lib_open = 0;
            u->marks_open = 0;
            u->help_open = 0;
            break;
        case CMD_FIND_NEXT:
            if (u->query[0] != '\0') {
                if (u->search_moved) { u->search_moved = 0; jump_highlight_line(u); }
                else { theos_search_step(1); jump_highlight_line(u); }
            } else {
                ui_command(u, CMD_FIND);
            }
            break;
        case CMD_FIND_PREV:
            if (u->query[0] != '\0') {
                theos_search_step(-1);
                jump_highlight_line(u);
            }
            break;
        case CMD_TOGGLE_PAGED:
            toggle_page_mode(u);
            break;
        case CMD_TOC:
            u->toc_open = !u->toc_open;
            if (u->toc_open) {
                u->toc_sel = theos_chapter_of_line(top_line_of(u, &(int){0}));
                if (u->toc_sel < 0) u->toc_sel = 0;
                u->search_open = 0;
                u->lib_open = 0;
                u->marks_open = 0;
                u->help_open = 0;
            }
            break;
        case CMD_ZOOM_IN:
            change_zoom(u, 1);
            break;
        case CMD_ZOOM_OUT:
            change_zoom(u, -1);
            break;
        case CMD_ZOOM_RESET:
            change_zoom(u, 0);
            break;
        case CMD_THEME:
            cycle_theme(u);
            break;
        case CMD_FULLSCREEN: {
            SDL_Window *w = u->g.window;
            if (w != NULL) {
                Uint32 flags = SDL_GetWindowFlags(w);
                SDL_SetWindowFullscreen(w, (flags & SDL_WINDOW_FULLSCREEN) ? 0 : SDL_WINDOW_FULLSCREEN);
            }
            break;
        }
        case CMD_BOOKMARK:
            toggle_bookmark(u);
            break;
        case CMD_HIGHLIGHT:
            toggle_highlight(u, 0);
            break;
        case CMD_BM_NEXT:
            jump_bookmark(u, 1);
            break;
        case CMD_BM_PREV:
            jump_bookmark(u, -1);
            break;
        case CMD_MARKS:
            u->marks_open = !u->marks_open;
            u->marks_sel = 0;
            if (u->marks_open) {
                u->toc_open = 0;
                u->lib_open = 0;
                u->search_open = 0;
                u->help_open = 0;
            }
            break;
        case CMD_HELP:
            u->help_open = !u->help_open;
            if (u->help_open) {
                u->toc_open = 0;
                u->lib_open = 0;
                u->marks_open = 0;
                u->search_open = 0;
            }
            break;
        default:
            break;
    }
}

static int ui_marks_total(void) {
    return theos_bookmark_count() + theos_highlight_count();
}

static void ui_open_marks_entry(Ui *u, int idx) {
    int nbm = theos_bookmark_count();
    int line = -1;
    if (idx < nbm) line = theos_bookmark_at_index(idx);
    else {
        int hi = idx - nbm;
        int c = 0;
        theos_highlight_info(hi, &line, &c);
    }
    if (line >= 0) {
        jump_to_line(u, line);
        u->marks_open = 0;
    }
}

/* renders + handles events; returns 0 to quit */
static void draw_ui(Ui *u) {
    cplus_gfx_window *g = &u->g;
    uint32_t total = theos_total_rows();
    const int *bg = theme_color(u, TC_BG);
    cplus_gfx_clear(g, (unsigned char)bg[0], (unsigned char)bg[1], (unsigned char)bg[2]);
    /* top bar */
    ui_rect(g, 0, 0, u->win_w, THEOS_TOP_BAR, theme_color(u, TC_BAR_BG));
    char line[1200];
    int total_lines = theos_total_lines();
    const int *bar_fg = theme_color(u, TC_BAR_FG);
    char titlebuf[200];
    ascii_fold(theos_title(), (uint32_t)strlen(theos_title()), 58, titlebuf, sizeof(titlebuf));
    snprintf(line, sizeof(line), "%s  [%s]", titlebuf, theos_format());
    ui_text(g, 14, 8, line, 1, bar_fg);
    int page = theos_page_of_row(u->first_row, u->rows_pp) + 1;
    int pages = theos_page_count(u->rows_pp);
    if (pages < 1) pages = 1;
    double pct = total > 0 ? 100.0 * (double)u->first_row / (double)(total > 1 ? total - 1 : 1) : 100.0;
    if (pct > 100.0) pct = 100.0;
    if (u->page_mode) snprintf(line, sizeof(line), "%d lines  Page %d/%d  %d%%  *%d  H%d", total_lines, page, pages, (int)pct, theos_bookmark_count(), theos_highlight_count());
    else {
        int tro = 0;
        int tline = total_lines > 0 ? theos_row_to_line(u->first_row, &tro) + 1 : 0;
        snprintf(line, sizeof(line), "%d / %d lines  %d%%  *%d  H%d", tline, total_lines, (int)pct, theos_bookmark_count(), theos_highlight_count());
    }
    int lw = (int)strlen(line) * 8;
    if (lw > u->win_w - 180) {
        /* compact status to keep the title readable */
        if (u->page_mode) snprintf(line, sizeof(line), "p.%d/%d %d%% *%d H%d", page, pages, (int)pct, theos_bookmark_count(), theos_highlight_count());
    }
    lw = (int)strlen(line) * 8;
    ui_text(g, u->win_w - lw - 14, 8, line, 1, bar_fg);
    if (u->page_mode) {
        /* page progress strip */
        int bar_y = THEOS_TOP_BAR - 4;
        int bar_w = u->win_w;
        ui_rect(g, 0, bar_y, bar_w, 4, theme_color(u, TC_BORDER));
        int fw = (int)((long long)bar_w * (long long)page / (long long)pages);
        ui_rect(g, 0, bar_y, fw, 4, theme_color(u, TC_ACCENT));
    }
    /* rows */
    int y0 = THEOS_TOP_BAR + 8 + (u->search_open ? 36 : 0);
    int n = theos_fill_rows(u->first_row, u->rows_pp);
    int max_visible = (u->win_h - THEOS_BOTTOM_BAR - y0 + 2) / u->line_h;
    if (max_visible < 1) max_visible = 1;
    if (n > max_visible) n = max_visible;
    int hl = theos_highlight_line();
    for (int i = 0; i < n; i++) {
        const TheosRow *r = &theos_rows()[i];
        int y = y0 + i * u->line_h;
        int hlc = theos_highlight_color(r->line);
        CPLUS_NULLABLE const int *row_bg = NULL;
        if (r->line == hl) row_bg = theme_color(u, TC_SEL);
        else if (hlc >= 0) row_bg = theme_color(u, TC_HL_Y + (hlc & 3));
        if (row_bg != NULL) ui_rect(g, 0, y - 2, u->win_w, u->line_h, row_bg);
        if (theos_bookmark_at(r->line) && r->col == 0) {
            ui_text(g, 6, y, "*", u->font_scale, theme_color(u, TC_BOOK));
        }
        if (hlc >= 0 && r->col == 0) {
            ui_text(g, 6 + 8 * u->font_scale, y, "H", u->font_scale, theme_color(u, TC_ACCENT));
        }
        ascii_fold(r->ptr, r->len, u->cols, line, sizeof(line));
        const int *fg;
        if (r->style == 2) fg = theme_color(u, TC_HEADING);
        else if (r->style == 3) fg = theme_color(u, TC_ACCENT);
        else if (r->style == 1) fg = theme_color(u, TC_MUTED);
        else fg = theme_color(u, TC_FG);
        ui_text(g, THEOS_MARGIN_X, y, line, u->font_scale, fg);
    }
    if (total == 0 || n == 0) {
        ui_text(g, THEOS_MARGIN_X, y0 + 20, "(empty document)", u->font_scale, theme_color(u, TC_MUTED));
    }
    /* search bar */
    if (u->search_open) {
        int sy = THEOS_TOP_BAR + 2;
        ui_rect(g, 0, sy, u->win_w, 34, theme_color(u, TC_PANEL));
        ui_rect(g, 0, sy + 33, u->win_w, 1, theme_color(u, TC_BORDER));
        snprintf(line, sizeof(line), "Find: %s_", u->query);
        ui_text(g, 14, sy + 10, line, 1, theme_color(u, TC_PANEL_FG));
        char m[120];
        if (u->query[0] != '\0' && theos_match_total() > 0) {
            int cur = 0;
            for (int i = 0; i < theos_match_total(); i++) if (theos_match_line(i) == hl) cur = i + 1;
            snprintf(m, sizeof(m), "match %d / %d  (Enter next, Shift+Enter prev, Esc close)", cur, theos_match_total());
        } else if (u->query[0] != '\0') {
            snprintf(m, sizeof(m), "no matches");
        } else {
            snprintf(m, sizeof(m), "type to search");
        }
        int mw = (int)strlen(m) * 8;
        ui_text(g, u->win_w - mw - 14, sy + 10, m, 1, theme_color(u, TC_MUTED));
    }
    /* toc panel */
    if (u->toc_open) {
        int pw = 360;
        int px = u->win_w - pw - 12;
        int py = THEOS_TOP_BAR + 10;
        int ph = u->win_h - py - THEOS_BOTTOM_BAR - 10;
        ui_rect(g, px, py, pw, ph, theme_color(u, TC_PANEL));
        ui_rect(g, px, py, 1, ph, theme_color(u, TC_BORDER));
        ui_text(g, px + 12, py + 8, "Contents  (Up/Down, Return, Esc)", 1, theme_color(u, TC_PANEL_FG));
        int nc = theos_total_chapters();
        int visible = (ph - 40) / 18;
        if (visible < 1) visible = 1;
        int start = u->toc_sel - visible / 2;
        if (start < 0) start = 0;
        if (start > nc - visible) start = nc - visible;
        if (start < 0) start = 0;
        for (int i = 0; i < visible && start + i < nc; i++) {
            int ci = start + i;
            int y = py + 30 + i * 18;
            if (ci == u->toc_sel) ui_rect(g, px + 6, y - 2, pw - 12, 17, theme_color(u, TC_SEL));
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
            ui_text(g, px + 12 + (lvl - 1) * 14, y, item, 1, theme_color(u, ci == u->toc_sel ? TC_SEL_FG : TC_PANEL_FG));
        }
        if (nc == 0) ui_text(g, px + 12, py + 34, "No chapters in this document", 1, theme_color(u, TC_MUTED));
    }
    /* library panel */
    if (u->lib_open) {
        int pw = 760;
        if (pw > u->win_w - 40) pw = u->win_w - 40;
        int ph = 500;
        if (ph > u->win_h - 60) ph = u->win_h - 60;
        int px = (u->win_w - pw) / 2;
        int py = (u->win_h - ph) / 2;
        ui_rect(g, px - 2, py - 2, pw + 4, ph + 4, theme_color(u, TC_BORDER));
        ui_rect(g, px, py, pw, ph, theme_color(u, TC_PANEL));
        int nl = theos_library_count();
        char header[160];
        snprintf(header, sizeof(header), "Library  (%d documents)  Up/Down, Return open, Esc close", nl);
        ui_text(g, px + 14, py + 10, header, 1, theme_color(u, TC_PANEL_FG));
        int visible = (ph - 46) / 44;
        if (visible < 1) visible = 1;
        if (u->lib_sel < u->lib_scroll) u->lib_scroll = u->lib_sel;
        if (u->lib_sel >= u->lib_scroll + visible) u->lib_scroll = u->lib_sel - visible + 1;
        if (u->lib_scroll > nl - visible) u->lib_scroll = nl - visible;
        if (u->lib_scroll < 0) u->lib_scroll = 0;
        for (int i = 0; i < visible && u->lib_scroll + i < nl; i++) {
            int idx = u->lib_scroll + i;
            int y = py + 36 + i * 44;
            int sel = (idx == u->lib_sel);
            if (sel) ui_rect(g, px + 8, y - 4, pw - 16, 40, theme_color(u, TC_SEL));
            char tbuf[200];
            ascii_fold(theos_library_title(idx), (uint32_t)strlen(theos_library_title(idx)), 70, tbuf, sizeof(tbuf));
            const int *tfg = theme_color(u, sel ? TC_SEL_FG : TC_PANEL_FG);
            ui_text(g, px + 16, y, tbuf, 1, tfg);
            char sub[600];
            snprintf(sub, sizeof(sub), "%s  %.0f%%%s", theos_library_format(idx), theos_library_percent(idx),
                     theos_library_exists(idx) ? "" : "  [missing]");
            ui_text(g, px + 16, y + 15, sub, 1, theme_color(u, sel ? TC_SEL_FG : TC_MUTED));
            char pbuf[600];
            ascii_fold(theos_library_path(idx), (uint32_t)strlen(theos_library_path(idx)), (pw - 40) / 8, pbuf, sizeof(pbuf));
            ui_text(g, px + 16, y + 28, pbuf, 1, theme_color(u, sel ? TC_SEL_FG : TC_MUTED));
        }
        if (nl == 0) ui_text(g, px + 16, py + 46, "No documents yet. Open a file with theos-reader <file>.", 1, theme_color(u, TC_MUTED));
    }
    /* marks panel */
    if (u->marks_open) {
        int pw = 360;
        int px = u->win_w - pw - 12;
        int py = THEOS_TOP_BAR + 10;
        int ph = u->win_h - py - THEOS_BOTTOM_BAR - 10;
        ui_rect(g, px, py, pw, ph, theme_color(u, TC_PANEL));
        ui_rect(g, px, py, 1, ph, theme_color(u, TC_BORDER));
        int nbm = theos_bookmark_count();
        int nhl = theos_highlight_count();
        char header[120];
        snprintf(header, sizeof(header), "Bookmarks %d  Highlights %d  (Return, Esc)", nbm, nhl);
        ui_text(g, px + 12, py + 8, header, 1, theme_color(u, TC_PANEL_FG));
        int totalm = nbm + nhl;
        int visible = (ph - 40) / 20;
        if (visible < 1) visible = 1;
        int start = u->marks_sel - visible / 2;
        if (start < 0) start = 0;
        if (start > totalm - visible) start = totalm - visible;
        if (start < 0) start = 0;
        for (int i = 0; i < visible && start + i < totalm; i++) {
            int idx = start + i;
            int y = py + 30 + i * 20;
            if (idx == u->marks_sel) ui_rect(g, px + 6, y - 2, pw - 12, 18, theme_color(u, TC_SEL));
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
            ui_text(g, px + 12, y, label, 1, theme_color(u, idx == u->marks_sel ? TC_SEL_FG : TC_PANEL_FG));
        }
        if (totalm == 0) ui_text(g, px + 12, py + 34, "No bookmarks or highlights yet (b / h)", 1, theme_color(u, TC_MUTED));
    }
    /* help overlay */
    if (u->help_open) {
        int pw = 700;
        if (pw > u->win_w - 40) pw = u->win_w - 40;
        int ph = 470;
        if (ph > u->win_h - 40) ph = u->win_h - 40;
        int px = (u->win_w - pw) / 2;
        int py = (u->win_h - ph) / 2;
        ui_rect(g, px - 2, py - 2, pw + 4, ph + 4, theme_color(u, TC_BORDER));
        ui_rect(g, px, py, pw, ph, theme_color(u, TC_PANEL));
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
            ui_text(g, px + 16, py + 12 + i * 17, lines[i], 1, theme_color(u, i == 0 ? TC_HEADING : TC_PANEL_FG));
        }
    }
    /* status / shortcut bar */
    ui_rect(g, 0, u->win_h - THEOS_BOTTOM_BAR, u->win_w, THEOS_BOTTOM_BAR, theme_color(u, TC_BAR_BG));
    if (u->status[0] != '\0' && SDL_GetTicks() < u->status_until) {
        ui_text(g, 10, u->win_h - THEOS_BOTTOM_BAR + 8, u->status, 1, theme_color(u, TC_BAR_FG));
    } else {
        ui_text(g, 10, u->win_h - THEOS_BOTTOM_BAR + 8,
                "Space/PgDn next  / find  t contents  b bookmark  h highlight  o library  P paged  +/- size  c theme  F1 help",
                1, theme_color(u, TC_BAR_FG));
    }
    cplus_gfx_present(g);
}

static int ui_lib_activate(Ui *u) {
    if (u->lib_sel < 0 || u->lib_sel >= theos_library_count()) return 0;
    char path[1024];
    copy_str(path, sizeof(path), theos_library_path(u->lib_sel));
    int ok = theos_open_library_document(u->lib_sel);
    if (!ok) {
        char msg[260];
        snprintf(msg, sizeof(msg), "Cannot open: %s", theos_error());
        ui_status(u, msg);
        theos_library_reload();
        return 0;
    }
    char opened[1024];
    copy_str(opened, sizeof(opened), path);
    u->lib_open = 0;
    u->search_open = 0;
    u->query[0] = '\0';
    u->toc_open = 0;
    u->marks_open = 0;
    u->help_open = 0;
    theos_clear_highlight();
    u->first_row = 0;
    apply_layout(u);
    int ro = 0;
    (void)ro;
    u->first_row = theos_line_row_index(theos_position_line(), theos_position_row_off());
    clamp_first_row(u);
    char msg[260];
    snprintf(msg, sizeof(msg), "Opened %s", theos_title());
    ui_status(u, msg);
    return 1;
}

static void handle_key(Ui *u, SDL_Keycode key, Uint16 mod, int *running) {
    int cmd_mod = ((mod & SDL_KMOD_GUI) != 0) || ((mod & SDL_KMOD_CTRL) != 0);
    int shift = (mod & SDL_KMOD_SHIFT) != 0;
    if (u->search_open) {
        if (key == SDLK_ESCAPE) {
            u->search_open = 0;
            u->query[0] = '\0';
            theos_clear_highlight();
            return;
        }
        if (key == SDLK_BACKSPACE) {
            size_t l = strlen(u->query);
            if (l > 0) {
                u->query[l - 1] = '\0';
                u->search_dirty = 1;
                u->search_deadline = SDL_GetTicks() + 120;
            }
            return;
        }
        if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (u->query[0] != '\0') {
                if (u->search_dirty) {
                    refresh_query(u);
                    u->search_dirty = 0;
                    u->search_moved = 0;
                    jump_highlight_line(u);
                } else if (u->search_moved) {
                    u->search_moved = 0;
                    jump_highlight_line(u);
                } else {
                    theos_search_step(shift ? -1 : 1);
                    jump_highlight_line(u);
                }
            }
            return;
        }
        if (cmd_mod && key == SDLK_F) {
            u->query[0] = '\0';
            u->search_dirty = 0;
            theos_clear_highlight();
            return;
        }
        return;
    }
    if (cmd_mod) {
        if (key == SDLK_F) ui_command(u, shift ? CMD_FIND_PREV : CMD_FIND);
        else if (key == SDLK_G) ui_command(u, shift ? CMD_FIND_PREV : CMD_FIND_NEXT);
        else if (key == SDLK_P) ui_command(u, CMD_TOGGLE_PAGED);
        else if (key == SDLK_T) ui_command(u, shift ? CMD_THEME : CMD_TOC);
        else if (key == SDLK_O) ui_command(u, CMD_OPEN_LIBRARY);
        else if (key == SDLK_B) ui_command(u, shift ? CMD_MARKS : CMD_BOOKMARK);
        else if (key == SDLK_H) ui_command(u, CMD_HIGHLIGHT);
        else if (key == SDLK_EQUALS || key == SDLK_PLUS || key == SDLK_KP_PLUS) ui_command(u, CMD_ZOOM_IN);
        else if (key == SDLK_MINUS || key == SDLK_KP_MINUS) ui_command(u, CMD_ZOOM_OUT);
        else if (key == SDLK_0 || key == SDLK_KP_0) ui_command(u, CMD_ZOOM_RESET);
        else if (key == SDLK_RIGHTBRACKET) ui_command(u, CMD_BM_NEXT);
        else if (key == SDLK_LEFTBRACKET) ui_command(u, CMD_BM_PREV);
        else if (key == SDLK_SLASH) ui_command(u, CMD_HELP);
        else if (key == SDLK_F && (mod & SDL_KMOD_CTRL)) ui_command(u, CMD_FULLSCREEN);
        else if (key == SDLK_W) *running = 0;
        else if (key == SDLK_Q) *running = 0;
        return;
    }
    if (key == SDLK_F11 || (key == SDLK_F && (mod & SDL_KMOD_CTRL))) {
        ui_command(u, CMD_FULLSCREEN);
        return;
    }
    if (u->toc_open) {
        int nc = theos_total_chapters();
        if (key == SDLK_ESCAPE || key == SDLK_T) u->toc_open = 0;
        else if (key == SDLK_DOWN) { if (u->toc_sel + 1 < nc) u->toc_sel++; }
        else if (key == SDLK_UP) { if (u->toc_sel > 0) u->toc_sel--; }
        else if (key == SDLK_PAGEDOWN) { u->toc_sel += 10; if (u->toc_sel >= nc) u->toc_sel = nc > 0 ? nc - 1 : 0; }
        else if (key == SDLK_PAGEUP) { u->toc_sel -= 10; if (u->toc_sel < 0) u->toc_sel = 0; }
        else if (key == SDLK_HOME) u->toc_sel = 0;
        else if (key == SDLK_END) u->toc_sel = nc > 0 ? nc - 1 : 0;
        else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (nc > 0) jump_to_line(u, theos_chapter_line(u->toc_sel));
            u->toc_open = 0;
            u->dirty_pos = 1;
        }
        return;
    }
    if (u->lib_open) {
        int nl = theos_library_count();
        if (key == SDLK_ESCAPE || key == SDLK_O) u->lib_open = 0;
        else if (key == SDLK_DOWN) { if (u->lib_sel + 1 < nl) u->lib_sel++; }
        else if (key == SDLK_UP) { if (u->lib_sel > 0) u->lib_sel--; }
        else if (key == SDLK_HOME) u->lib_sel = 0;
        else if (key == SDLK_END) u->lib_sel = nl > 0 ? nl - 1 : 0;
        else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) { if (ui_lib_activate(u)) u->dirty_pos = 1; }
        return;
    }
    if (u->marks_open) {
        int totalm = ui_marks_total();
        if (key == SDLK_ESCAPE || (key == SDLK_B && shift)) u->marks_open = 0;
        else if (key == SDLK_DOWN) { if (u->marks_sel + 1 < totalm) u->marks_sel++; }
        else if (key == SDLK_UP) { if (u->marks_sel > 0) u->marks_sel--; }
        else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) { if (totalm > 0) ui_open_marks_entry(u, u->marks_sel); u->dirty_pos = 1; }
        return;
    }
    if (u->help_open) {
        if (key == SDLK_ESCAPE || key == SDLK_F1) u->help_open = 0;
        return;
    }
    switch (key) {
        case SDLK_ESCAPE: *running = 0; break;
        case SDLK_PAGEDOWN: page_turn(u, 1); break;
        case SDLK_PAGEUP: page_turn(u, -1); break;
        case SDLK_SPACE:
            if (shift) page_turn(u, -1);
            else page_turn(u, 1);
            break;
        case SDLK_DOWN: scroll_rows(u, 1); break;
        case SDLK_UP: scroll_rows(u, -1); break;
        case SDLK_J: scroll_rows(u, 1); break;
        case SDLK_K: scroll_rows(u, -1); break;
        case SDLK_HOME: u->first_row = 0; u->dirty_pos = 1; break;
        case SDLK_G:
            if (shift) {
                u->first_row = (int)theos_total_rows() - u->rows_pp;
                clamp_first_row(u);
            } else {
                u->first_row = 0;
            }
            u->dirty_pos = 1;
            break;
        case SDLK_END:
            u->first_row = (int)theos_total_rows() - u->rows_pp;
            clamp_first_row(u);
            u->dirty_pos = 1;
            break;
        case SDLK_RIGHT:
            if (u->page_mode) page_turn(u, 1);
            break;
        case SDLK_LEFT:
            if (u->page_mode) page_turn(u, -1);
            break;
        case SDLK_N: goto_chapter(u, 1); u->dirty_pos = 1; break;
        case SDLK_P: goto_chapter(u, -1); u->dirty_pos = 1; break;
        case SDLK_T: ui_command(u, CMD_TOC); break;
        case SDLK_SLASH: ui_command(u, CMD_FIND); break;
        case SDLK_O: ui_command(u, CMD_OPEN_LIBRARY); break;
        case SDLK_B: ui_command(u, shift ? CMD_MARKS : CMD_BOOKMARK); break;
        case SDLK_H: toggle_highlight(u, shift ? 1 : 0); break;
        case SDLK_LEFTBRACKET: ui_command(u, CMD_BM_PREV); u->dirty_pos = 1; break;
        case SDLK_RIGHTBRACKET: ui_command(u, CMD_BM_NEXT); u->dirty_pos = 1; break;
        case SDLK_EQUALS:
        case SDLK_PLUS:
        case SDLK_KP_PLUS: change_zoom(u, 1); break;
        case SDLK_MINUS:
        case SDLK_KP_MINUS: change_zoom(u, -1); break;
        case SDLK_COMMA: change_spacing(u, -10); break;
        case SDLK_PERIOD: change_spacing(u, 10); break;
        case SDLK_C: cycle_theme(u); break;
        case SDLK_F1: ui_command(u, CMD_HELP); break;
        default:
            /* P uppercase toggles paged mode when shift is held */
            if (key == SDLK_P && shift) ui_command(u, CMD_TOGGLE_PAGED);
            break;
    }
}

static void handle_mouse_down(Ui *u, float mx, float my) {
    int x = (int)mx;
    int y = (int)my;
    if (u->help_open) {
        u->help_open = 0;
        return;
    }
    if (u->toc_open) {
        int pw = 360;
        int px = u->win_w - pw - 12;
        int py = THEOS_TOP_BAR + 10;
        int ph = u->win_h - py - THEOS_BOTTOM_BAR - 10;
        if (x < px || x > px + pw || y < py || y > py + ph) {
            u->toc_open = 0;
            return;
        }
        int nc = theos_total_chapters();
        int visible = (ph - 40) / 18;
        if (visible < 1) visible = 1;
        int start = u->toc_sel - visible / 2;
        if (start < 0) start = 0;
        if (start > nc - visible) start = nc - visible;
        if (start < 0) start = 0;
        int row = (y - (py + 30) + 2) / 18;
        if (row >= 0 && row < visible && start + row < nc) {
            u->toc_sel = start + row;
            jump_to_line(u, theos_chapter_line(u->toc_sel));
            u->toc_open = 0;
            u->dirty_pos = 1;
        }
        return;
    }
    if (u->lib_open) {
        int pw = 760;
        if (pw > u->win_w - 40) pw = u->win_w - 40;
        int ph = 500;
        if (ph > u->win_h - 60) ph = u->win_h - 60;
        int px = (u->win_w - pw) / 2;
        int py = (u->win_h - ph) / 2;
        if (x < px || x > px + pw || y < py || y > py + ph) {
            u->lib_open = 0;
            return;
        }
        int visible = (ph - 46) / 44;
        if (visible < 1) visible = 1;
        int row = (y - (py + 36) + 4) / 44;
        if (row >= 0 && row < visible && u->lib_scroll + row < theos_library_count()) {
            u->lib_sel = u->lib_scroll + row;
            ui_lib_activate(u);
        }
        return;
    }
    if (u->marks_open) {
        int pw = 360;
        int px = u->win_w - pw - 12;
        int py = THEOS_TOP_BAR + 10;
        int ph = u->win_h - py - THEOS_BOTTOM_BAR - 10;
        if (x < px || x > px + pw || y < py || y > py + ph) {
            u->marks_open = 0;
            return;
        }
        int totalm = ui_marks_total();
        int visible = (ph - 40) / 20;
        if (visible < 1) visible = 1;
        int start = u->marks_sel - visible / 2;
        if (start < 0) start = 0;
        if (start > totalm - visible) start = totalm - visible;
        if (start < 0) start = 0;
        int row = (y - (py + 30) + 2) / 20;
        if (row >= 0 && row < visible && start + row < totalm) {
            u->marks_sel = start + row;
            ui_open_marks_entry(u, u->marks_sel);
            u->dirty_pos = 1;
        }
        return;
    }
}

static CPLUS_NULLABLE const char *g_gui_shot_path = NULL;
static CPLUS_NULLABLE const char *g_gui_actions = NULL;

static void apply_demo_actions(Ui *u, const char *spec) {
    if (spec == NULL || spec[0] == '\0') return;
    char buf[1024];
    copy_str(buf, sizeof(buf), spec);
    char *p = buf;
    while (p != NULL && *p != '\0') {
        char *next = strchr(p, ';');
        if (next != NULL) *next = '\0';
        if (strcmp(p, "toc") == 0) ui_command(u, CMD_TOC);
        else if (strcmp(p, "library") == 0) ui_command(u, CMD_OPEN_LIBRARY);
        else if (strcmp(p, "marks") == 0) ui_command(u, CMD_MARKS);
        else if (strcmp(p, "help") == 0) ui_command(u, CMD_HELP);
        else if (strcmp(p, "paged") == 0) { if (!u->page_mode) toggle_page_mode(u); }
        else if (strcmp(p, "bookmark") == 0) toggle_bookmark(u);
        else if (strcmp(p, "highlight") == 0) toggle_highlight(u, 0);
        else if (strncmp(p, "find:", 5) == 0) {
            ui_command(u, CMD_FIND);
            copy_str(u->query, sizeof(u->query), p + 5);
            u->search_dirty = 0;
            refresh_query(u);
        } else if (strncmp(p, "theme:", 6) == 0) {
            for (int i = 0; i < 4; i++) {
                if (strcmp(p + 6, THEME_NAMES[i]) == 0) {
                    u->theme = i;
                    copy_str(g_settings.theme, sizeof(g_settings.theme), THEME_NAMES[i]);
                }
            }
            theos_settings_save();
        } else if (strncmp(p, "font:", 5) == 0) {
            int n = atoi(p + 5);
            if (n >= 1 && n <= 3) { u->font_scale = n; g_settings.font_scale = n; theos_settings_save(); apply_layout(u); }
        } else if (strncmp(p, "spacing:", 8) == 0) {
            int n = atoi(p + 8);
            if (n >= 100 && n <= 250) { u->line_spacing = n; g_settings.line_spacing = n; theos_settings_save(); apply_layout(u); }
        } else if (strncmp(p, "goto:", 5) == 0) {
            jump_to_line(u, atoi(p + 5) - 1);
        } else if (strncmp(p, "select:", 7) == 0) {
            int n = atoi(p + 7);
            if (u->toc_open) u->toc_sel = n;
            if (u->lib_open) u->lib_sel = n;
            if (u->marks_open) u->marks_sel = n;
        } else if (strcmp(p, "next") == 0) {
            page_turn(u, 1);
        } else if (strcmp(p, "jumpmatch") == 0 || strcmp(p, "enter") == 0) {
            if (u->query[0] != '\0') {
                if (u->search_moved) { u->search_moved = 0; jump_highlight_line(u); }
                else { theos_search_step(1); jump_highlight_line(u); }
            }
        } else if (strcmp(p, "paged") == 0 || strcmp(p, "pages:on") == 0) {
            if (!u->page_mode) toggle_page_mode(u);
        } else if (strcmp(p, "pages:off") == 0) {
            if (u->page_mode) toggle_page_mode(u);
        }
        if (next == NULL) break;
        p = next + 1;
    }
}

int theos_run_gui(const char *path) {
    theos_state_init();
    Ui u;
    memset(&u, 0, sizeof(u));
    u.font_scale = g_settings.font_scale;
    u.line_spacing = g_settings.line_spacing;
    u.page_mode = g_settings.page_mode;
    u.wrap_on = g_settings.wrap;
    u.theme = 0;
    for (int i = 0; i < 4; i++) {
        if (strcmp(g_settings.theme, THEME_NAMES[i]) == 0) u.theme = i;
    }
    if (!theos_open_ex(path, 1)) {
        fprintf(stderr, "theos-reader: cannot open %s: %s\n", path, theos_error());
        return 2;
    }
    int win_w = g_settings.window_w;
    int win_h = g_settings.window_h;
    if (win_w < 480) win_w = 480;
    if (win_h < 320) win_h = 320;
    if (!cplus_gfx_open(&u.g, "theos-reader", win_w, win_h)) {
        fprintf(stderr, "theos-reader: cannot open window (SDL3 video unavailable)\n");
        theos_close();
        return 1;
    }
    SDL_Window *win = u.g.window;
    SDL_SetWindowMinimumSize(win, 520, 360);
    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    if (g_settings.window_x >= 0 && g_settings.window_y >= 0) {
        SDL_Rect bounds;
        bounds.x = 0; bounds.y = 0; bounds.w = 1440; bounds.h = 900;
        SDL_DisplayID did = SDL_GetDisplayForWindow(win);
        if (did != 0) SDL_GetDisplayUsableBounds(did, &bounds);
        int px = g_settings.window_x;
        int py = g_settings.window_y;
        if (px < bounds.x - 80) px = bounds.x + 20;
        if (py < bounds.y - 40) py = bounds.y + 20;
        if (px > bounds.x + bounds.w - 160) px = bounds.x + bounds.w - 160;
        if (py > bounds.y + bounds.h - 120) py = bounds.y + bounds.h - 120;
        SDL_SetWindowPosition(win, px, py);
    }
    if (g_settings.window_maximized) SDL_MaximizeWindow(win);
    SDL_StartTextInput(win);
#ifdef __APPLE__
    theos_install_menu();
#endif
    SDL_GetWindowSize(win, &u.win_w, &u.win_h);
    if (u.win_w <= 0) u.win_w = win_w;
    if (u.win_h <= 0) u.win_h = win_h;
    apply_layout(&u);
    u.first_row = theos_line_row_index(theos_position_line(), theos_position_row_off());
    clamp_first_row(&u);
    u.dirty_pos = 0;
    u.last_pos_save = SDL_GetTicks();
    int running = 1;
    if (g_gui_actions != NULL) {
        apply_demo_actions(&u, g_gui_actions);
        int ro2 = 0;
        int tl2 = top_line_of(&u, &ro2);
        theos_set_position(tl2, ro2);
    }
    if (g_gui_shot_path != NULL) {
        for (int f = 0; f < 4; f++) {
            draw_ui(&u);
            SDL_Delay(30);
        }
        int shot_ok = cplus_gfx_screenshot(&u.g, g_gui_shot_path);
        if (!shot_ok) fprintf(stderr, "theos-reader: screenshot failed: %s\n", SDL_GetError());
        running = 0;
    }
    while (running) {
        int mcmd = theos_menu_take();
        if (mcmd != 0) {
            if (mcmd == CMD_FIND_PREV_KEY) ui_command(&u, CMD_FIND_PREV);
            else ui_command(&u, mcmd);
        }
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_WINDOW_RESIZED || ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                int nw = 0, nh = 0;
                SDL_GetWindowSize(win, &nw, &nh);
                if (nw > 0 && nh > 0 && (nw != u.win_w || nh != u.win_h)) {
                    int ro = 0;
                    int line = top_line_of(&u, &ro);
                    u.win_w = nw;
                    u.win_h = nh;
                    apply_layout(&u);
                    u.first_row = theos_line_row_index(line, ro);
                    clamp_first_row(&u);
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                if (u.search_open && ev.text.text != NULL) {
                    size_t l = strlen(u.query);
                    size_t tl = strlen(ev.text.text);
                    if (l + tl < sizeof(u.query) - 1) {
                        strcat(u.query, ev.text.text);
                        u.search_dirty = 1;
                        u.search_deadline = SDL_GetTicks() + 120;
                    }
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                handle_key(&u, ev.key.key, ev.key.mod, &running);
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (ev.button.button == SDL_BUTTON_LEFT) handle_mouse_down(&u, ev.button.x, ev.button.y);
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                int dy = (int)(ev.wheel.y * (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f));
                if (dy != 0 && !u.toc_open && !u.lib_open && !u.marks_open && !u.help_open) {
                    scroll_rows(&u, -dy * 3);
                }
            }
        }
        Uint64 now = SDL_GetTicks();
        if (u.search_dirty && now >= u.search_deadline) {
            u.search_dirty = 0;
            refresh_query(&u);
        }
        int ro = 0;
        int top_line = top_line_of(&u, &ro);
        if (top_line != theos_position_line() || ro != theos_position_row_off()) {
            theos_set_position(top_line, ro);
            u.dirty_pos = 1;
        }
        if (u.dirty_pos && now - u.last_pos_save > 1000) {
            theos_position_save();
            u.dirty_pos = 0;
            u.last_pos_save = now;
        }
        draw_ui(&u);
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
                g_settings.window_x = wx;
                g_settings.window_y = wy;
                g_settings.window_w = ww;
                g_settings.window_h = wh;
            }
        }
        g_settings.window_maximized = (is_max || is_full) ? 1 : 0;
    }
    theos_settings_save();
    cplus_gfx_close(&u.g);
    theos_close();
    return 0;
}

/* ====================================================================== */
/* CLI                                                                    */
/* ====================================================================== */

typedef struct {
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
} Cli;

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

static int parse_cli(int argc, char **argv, Cli *c) {
    memset(c, 0, sizeof(*c));
    c->page_size = 42;
    c->recent_limit = 10;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--stats") == 0) c->do_stats = 1;
        else if (strcmp(a, "--chapters") == 0) c->do_chapters = 1;
        else if (strcmp(a, "--toc") == 0) c->do_toc = 1;
        else if (strcmp(a, "--selftest") == 0) c->do_selftest = 1;
        else if (strcmp(a, "--bench-scroll") == 0) {
            c->do_bench = 1;
            c->bench_frames = 20000;
            if (i + 1 < argc && argv[i + 1][0] != '-') { c->bench_frames = atoi(argv[++i]); }
        } else if (strcmp(a, "--bench-open") == 0) c->do_bench_open = 1;
        else if (strcmp(a, "--search") == 0 && i + 1 < argc) c->search = argv[++i];
        else if (strcmp(a, "--page") == 0 && i + 1 < argc) { c->do_page = 1; c->page_no = atoi(argv[++i]); }
        else if (strcmp(a, "--pages") == 0) c->do_pages = 1;
        else if (strcmp(a, "--page-size") == 0 && i + 1 < argc) { c->page_size = atoi(argv[++i]); if (c->page_size < 1) c->page_size = 1; }
        else if (strcmp(a, "--page-cols") == 0 && i + 1 < argc) { c->page_cols = atoi(argv[++i]); }
        else if (strcmp(a, "--goto") == 0 && i + 1 < argc) c->goto_spec = argv[++i];
        else if (strcmp(a, "--position") == 0) c->do_position = 1;
        else if (strcmp(a, "--no-restore") == 0) c->no_restore = 1;
        else if (strcmp(a, "--bookmark-add") == 0 && i + 1 < argc) c->bm_add = parse_line_arg(argv[++i]);
        else if (strcmp(a, "--bookmark-remove") == 0 && i + 1 < argc) c->bm_remove = parse_line_arg(argv[++i]);
        else if (strcmp(a, "--bookmark-toggle") == 0 && i + 1 < argc) c->bm_toggle = parse_line_arg(argv[++i]);
        else if (strcmp(a, "--bookmarks") == 0) c->bm_list = 1;
        else if (strcmp(a, "--highlight-add") == 0 && i + 1 < argc) {
            c->hl_add = parse_line_arg(argv[++i]);
            if (i + 1 < argc && argv[i + 1][0] != '-') c->hl_color = argv[++i];
        } else if (strcmp(a, "--highlight-remove") == 0 && i + 1 < argc) c->hl_remove = parse_line_arg(argv[++i]);
        else if (strcmp(a, "--highlights") == 0) c->hl_list = 1;
        else if (strcmp(a, "--clear-marks") == 0) c->clear_marks = 1;
        else if (strcmp(a, "--settings") == 0) c->do_settings = 1;
        else if (strcmp(a, "--get") == 0 && i + 1 < argc) { c->do_get = 1; c->get_key = argv[++i]; }
        else if (strcmp(a, "--set") == 0 && i + 1 < argc) { c->do_set = 1; c->set_kv = argv[++i]; }
        else if (strcmp(a, "--reset-settings") == 0) c->do_reset_settings = 1;
        else if (strcmp(a, "--library") == 0) c->do_library = 1;
        else if (strcmp(a, "--recent") == 0) {
            c->do_recent = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') c->recent_limit = atoi(argv[++i]);
        } else if (strcmp(a, "--library-remove") == 0 && i + 1 < argc) { c->do_library_remove = 1; c->library_remove_path = argv[++i]; }
        else if (strcmp(a, "--import") == 0 && i + 1 < argc) {
            c->do_import = 1;
            if (c->n_import < 64) c->import_paths[c->n_import++] = argv[++i];
        } else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) c->do_help = 1;
        else if (strcmp(a, "--version") == 0) c->do_version = 1;
        else if (strcmp(a, "--gui-shot") == 0 && i + 1 < argc) c->gui_shot = argv[++i];
        else if (strcmp(a, "--actions") == 0 && i + 1 < argc) c->gui_actions = argv[++i];
        else if (a[0] != '-') c->file = a;
        else {
            fprintf(stderr, "theos-reader: unknown option %s\n", a);
            return 0;
        }
    }
    return 1;
}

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
    TheosLine *ln = theos_line_at(&g_theos, (uint32_t)line);
    if (ln == NULL) return;
    uint32_t len = trim_right_len(g_theos.data + ln->off, ln->len);
    if (len > 200) len = 200;
    for (uint32_t i = 0; i < len; i++) {
        char ch = g_theos.data[ln->off + i];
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
    if (!parse_cli(argc, argv, &c)) return 2;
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
        return theos_selftest(file);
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
        fprintf(stderr, "theos-reader: %s: %s\n", file, g_theos.error[0] != '\0' ? g_theos.error : "cannot open file");
        return 2;
    }
    if (c.do_stats) {
        printf("file=%s\nbytes=%zu\nlines=%u\nchapters=%u\nformat=%s\ntitle=%s\n",
               g_theos.path, g_theos.size, g_theos.nlines, g_theos.nchapters, g_theos.format, g_theos.title);
        theos_close();
        return 0;
    }
    if (c.do_chapters) {
        for (uint32_t i = 0; i < g_theos.nchapters; i++) {
            if (g_theos.chapters[i].level > 2) continue;
            printf("%u\t%.*s\n", g_theos.chapters[i].line, (int)g_theos.chapters[i].title_len,
                   g_theos.data + g_theos.chapters[i].title_off);
        }
        theos_close();
        return 0;
    }
    if (c.do_toc) {
        for (uint32_t i = 0; i < g_theos.nchapters; i++) {
            printf("%u\t%d\t%.*s\n", g_theos.chapters[i].line, (int)g_theos.chapters[i].level,
                   (int)g_theos.chapters[i].title_len, g_theos.data + g_theos.chapters[i].title_off);
        }
        theos_close();
        return 0;
    }
    if (c.search != NULL) {
        int n = theos_search_all(&g_theos, c.search, g_theos.match_lines, THEOS_MAX_MATCHES);
        for (int i = 0; i < n && i < THEOS_MAX_MATCHES; i++) {
            TheosLine *ln = theos_line_at(&g_theos, (uint32_t)g_theos.match_lines[i]);
            if (ln == NULL) continue;
            uint32_t len = trim_right_len(g_theos.data + ln->off, ln->len);
            printf("%d\t%.*s\n", g_theos.match_lines[i] + 1, (int)len, g_theos.data + ln->off);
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
        if (c.bm_add > (int)g_theos.nlines) {
            fprintf(stderr, "theos-reader: line %d is out of range (1..%u)\n", c.bm_add, g_theos.nlines);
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
        if (c.hl_add > (int)g_theos.nlines) {
            fprintf(stderr, "theos-reader: line %d is out of range (1..%u)\n", c.hl_add, g_theos.nlines);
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
        int rc = theos_bench_scroll(c.bench_frames);
        theos_close();
        return rc;
    }
    g_gui_shot_path = c.gui_shot;
    g_gui_actions = c.gui_actions;
    int rc = theos_run_gui(file);
    return rc;
}
