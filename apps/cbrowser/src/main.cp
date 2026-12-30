/* cbrowser — a native macOS browser (AppKit + WKWebView) whose CLI, URL
 * normalization, start page and persisted stores (bookmarks, per-site zoom,
 * settings, history, session and downloads ledger) are Modern C+.
 *
 * C+ owns: argument parsing, the address-bar normalizer, the embedded start
 * page, all JSON stores and the headless `--render` command. bridge.m owns
 * only the Apple framework calls: windows, toolbar, tabs, find bar, dialogs,
 * downloads, WKWebView instances and WebKit rendering.
 *
 * Every store is a C+ class holding a stdlib `vector<Record, arena>`; record
 * fields are fixed buffers because the C+ 0.4.0-alpha toolchain miscompiles a
 * translation unit that mixes struct vectors with `string<arena>`.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cplus/cplus.h>
#include <cplus/vector.h>
#include "cbrowser.h"
#include "bridge.h"

#define CB_VERSION "4.0.0"
#define CB_MAX_BOOKMARKS 128
#define CB_MAX_ZOOMS 128
#define CB_MAX_SETTINGS 32
#define CB_MAX_HISTORY 2000
#define CB_MAX_DOWNLOADS 200

static const char *START_PAGE_HEAD =
    "<!doctype html><html><head><meta charset='utf-8'><title>CBrowser</title>"
    "<style>"
    "html,body{margin:0;height:100%;font-family:-apple-system,BlinkMacSystemFont,'Helvetica Neue',Arial,sans-serif;}"
    "body{background:#fff7f5;color:#2a1414;display:flex;flex-direction:column;align-items:center;justify-content:center;}"
    ".card{max-width:760px;padding:44px 52px;background:#fff;border-radius:18px;box-shadow:0 18px 50px rgba(190,30,35,.16);border:1px solid #ffdcd8;}"
    ".mark{width:64px;height:64px;border-radius:16px;background:linear-gradient(135deg,#ff5a4e,#c81e2b);display:flex;align-items:center;justify-content:center;font-weight:800;font-size:34px;color:#fff;margin-bottom:18px;}"
    "h1{margin:0 0 6px;font-size:34px;letter-spacing:-.5px;}"
    "p.sub{margin:0 0 24px;color:#8a5552;font-size:15px;}"
    ".links{display:grid;grid-template-columns:1fr 1fr;gap:12px;}"
    ".links a{display:block;padding:13px 16px;border-radius:12px;background:#fff0ee;color:#b81f2b;text-decoration:none;font-weight:600;font-size:14px;border:1px solid #ffd9d4;}"
    ".links a:hover{background:#ffe2de;}"
    ".keys{display:grid;grid-template-columns:1fr 1fr;gap:6px 18px;margin-top:22px;font-size:12px;color:#7a4d4a;}"
    ".keys b{color:#b81f2b;}"
    ".hint{margin-top:18px;font-size:12px;color:#a27572;}"
    "</style></head><body><div class='card'>"
    "<div class='mark'>C</div><h1>CBrowser</h1>"
    "<p class='sub'>A native AppKit + WebKit browser written in C+ &middot; tabs, history, bookmarks, downloads, private windows, find and per-site zoom. No Electron, no Chromium.</p>"
    "<div class='links'>";

static const char *START_PAGE_LINKS =
    "<a href='https://github.com/haseeb-heaven/c-plus'>C+ language &rarr;</a>"
    "<a href='https://github.com/haseeb-heaven/awesome-c-plus'>C+ Showcase &rarr;</a>"
    "<a href='https://www.apple.com/safari/'>Safari &rarr;</a>"
    "<a href='https://en.wikipedia.org/wiki/Web_browser'>Browser history &rarr;</a>"
    "</div><div class='keys'>"
    "<div><b>&#8984;L</b> address bar (URL or search)</div><div><b>&#8984;T / &#8984;W</b> new / close tab</div>"
    "<div><b>&#8984;&#8679;T</b> reopen closed tab</div><div><b>&#8984;1..9</b> switch tab</div>"
    "<div><b>&#8984;[ / &#8984;]</b> back / forward</div><div><b>&#8984;R</b> reload, <b>&#8984;&#8679;R</b> hard reload</div>"
    "<div><b>&#8984;F</b> find in page</div><div><b>&#8984;+ / &#8984;- / &#8984;0</b> zoom</div>"
    "<div><b>&#8984;D</b> bookmark this page</div><div><b>&#8984;Y</b> history</div>"
    "<div><b>&#8997;&#8984;L</b> downloads</div><div><b>&#8984;,&nbsp;</b> settings</div>"
    "<div><b>&#8984;&#8679;N</b> new private window</div><div><b>Esc</b> close find / stop loading</div>"
    "</div><p class='hint'>Type a URL or search term in the address bar and press Return. Open tabs are restored on the next launch.</p>"
    "</div></body></html>";

/* ----------------------------------------------------- small file helpers */

static int cb_read_text_file(const char *path, char *out, size_t cap) {
    if (cap == 0) return 0;
    out[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (f == nullptr) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) sz = 0;
    rewind(f);
    if ((size_t)sz >= cap) sz = (long)(cap - 1);
    size_t got = 0;
    if (sz > 0) got = fread(out, 1, (size_t)sz, f);
    out[got] = '\0';
    fclose(f);
    return 1;
}

/* Atomic replace: write a sibling .tmp then rename() over the target. */
static FILE *cb_open_tmp(const char *path, char *tmp_out, size_t tmp_cap) {
    snprintf(tmp_out, tmp_cap, "%s.tmp", path);
    return fopen(tmp_out, "w");
}

static void cb_commit_tmp(FILE *f, const char *tmp, const char *path) {
    if (f == nullptr) return;
    fflush(f);
    fclose(f);
    rename(tmp, path);
}

static void cb_append_escaped(char *dst, size_t cap, size_t *w, const char *s) {
    if (s == nullptr) s = "";
    for (size_t i = 0; s[i] != '\0' && *w + 8 < cap; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') { dst[(*w)++] = '\\'; dst[(*w)++] = '"'; }
        else if (c == '\\') { dst[(*w)++] = '\\'; dst[(*w)++] = '\\'; }
        else if (c == '\n') { dst[(*w)++] = '\\'; dst[(*w)++] = 'n'; }
        else if (c == '\r') { dst[(*w)++] = '\\'; dst[(*w)++] = 'r'; }
        else if (c == '\t') { dst[(*w)++] = '\\'; dst[(*w)++] = 't'; }
        else if (c < 0x20) { dst[(*w)++] = ' '; }
        else { dst[(*w)++] = (char)c; }
    }
    dst[*w] = '\0';
}

static char cb_hex_digit(const char *p) {
    if (p[0] >= '0' && p[0] <= '9') return (char)(p[0] - '0');
    if (p[0] >= 'a' && p[0] <= 'f') return (char)(10 + p[0] - 'a');
    if (p[0] >= 'A' && p[0] <= 'F') return (char)(10 + p[0] - 'A');
    return 0;
}

/* Read the JSON value that follows `"key"` and unescape it. Returns 1 when
 * found; after points past the value. */
static int cb_json_read_key(const char *p, const char *key, char *out, size_t cap, const char **after) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *k = strstr(p, pat);
    if (k == nullptr) return 0;
    const char *q = k + strlen(pat);
    while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
    if (*q != ':') return 0;
    q++;
    while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
    if (*q != '"') {
        size_t w = 0;
        while ((*q >= '0' && *q <= '9') || *q == '-') {
            if (w + 1 < cap) out[w++] = *q;
            q++;
        }
        if (w == 0) return 0;
        out[w] = '\0';
        if (after != nullptr) *after = q;
        return 1;
    }
    q++;
    size_t w = 0;
    while (*q != '\0' && *q != '"') {
        char c = *q;
        if (c == '\\' && q[1] != '\0') {
            q++;
            char e = *q;
            if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'u' && q[1] != '\0' && q[2] != '\0' && q[3] != '\0' && q[4] != '\0') {
                unsigned int cp = (unsigned int)((cb_hex_digit(q + 1) << 12) | (cb_hex_digit(q + 2) << 8) |
                                                 (cb_hex_digit(q + 3) << 4) | cb_hex_digit(q + 4));
                q += 4;
                if (cp < 0x80) {
                    c = (char)cp;
                } else if (cp < 0x800) {
                    if (w + 2 < cap) { out[w++] = (char)(0xC0 | (cp >> 6)); c = (char)(0x80 | (cp & 0x3F)); }
                    else c = 0;
                } else {
                    if (w + 3 < cap) {
                        out[w++] = (char)(0xE0 | (cp >> 12));
                        out[w++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        c = (char)(0x80 | (cp & 0x3F));
                    } else c = 0;
                }
            } else {
                c = e;
            }
        }
        if (w + 1 < cap) out[w++] = c;
        q++;
    }
    out[w] = '\0';
    if (after != nullptr) *after = (*q == '"') ? q + 1 : q;
    return 1;
}

/* ------------------------------------------------------------ state paths */

static void cb_mkdir_p(const char *dir) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    size_t len = strlen(tmp);
    if (len == 0) return;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0700);
            *p = '/';
        }
    }
    mkdir(tmp, 0700);
}

class StatePaths {
    char dir[1024];
    char bookmark_path[1200];
    char zoom_path[1200];
    char settings_path[1200];
    char history_path[1200];
    char session_path[1200];
    char downloads_path[1200];

    StatePaths() { }

    void init(void) {
        this->dir[0] = '\0';
        this->bookmark_path[0] = '\0';
        this->zoom_path[0] = '\0';
        this->settings_path[0] = '\0';
        this->history_path[0] = '\0';
        this->session_path[0] = '\0';
        this->downloads_path[0] = '\0';
    }

    void configure(const char *dir_in) {
        this->dir[0] = '\0';
        if (dir_in != nullptr && dir_in[0] != '\0') {
            snprintf(this->dir, sizeof(this->dir), "%s", dir_in);
        } else {
            const char *env = getenv("CBROWSER_STATE_DIR");
            if (env != nullptr && env[0] != '\0') {
                snprintf(this->dir, sizeof(this->dir), "%s", env);
            } else {
                const char *home = getenv("HOME");
                if (home == nullptr) home = ".";
                snprintf(this->dir, sizeof(this->dir), "%s/Library/Application Support/CBrowser", home);
            }
        }
        cb_mkdir_p(this->dir);
        snprintf(this->bookmark_path, sizeof(this->bookmark_path), "%s/bookmarks.json", this->dir);
        snprintf(this->zoom_path, sizeof(this->zoom_path), "%s/zoom.json", this->dir);
        snprintf(this->settings_path, sizeof(this->settings_path), "%s/settings.json", this->dir);
        snprintf(this->history_path, sizeof(this->history_path), "%s/history.json", this->dir);
        snprintf(this->session_path, sizeof(this->session_path), "%s/session.json", this->dir);
        snprintf(this->downloads_path, sizeof(this->downloads_path), "%s/downloads.json", this->dir);
    }

    const char *dir_cstr(void) { return this->dir; }
    const char *bookmark_file(void) { return this->bookmark_path; }
    const char *zoom_file(void) { return this->zoom_path; }
    const char *settings_file(void) { return this->settings_path; }
    const char *history_file(void) { return this->history_path; }
    const char *session_file(void) { return this->session_path; }
    const char *downloads_file(void) { return this->downloads_path; }
};

static StatePaths g_paths;

/* ---------------------------------------------------------------- settings */

/* One shared record type keeps a single vector<Record, arena> instantiation:
 * the C+ 0.4.0-alpha toolchain miscompiles a TU with two distinct struct
 * vector instantiations. */
typedef struct {
    char url[2048];
    char title[256];
    char key[64];
    char value[1024];
    char site[256];
    char id[48];
    char name[256];
    char path[1024];
    char state[24];
    long long visited;
    long long received;
    long long total;
    long long started;
    int percent;
} Record;

class SettingsStore {
    int loaded;
    vector<Record, arena> items;

    SettingsStore() { }

    void drop(void) { this->items.drop(); }

    void init(void) {
        this->loaded = 0;
        this->items = vector<Record, arena>();
    }

    void save(void) {
        char tmp[1300];
        FILE *f = cb_open_tmp(g_paths.settings_file(), tmp, sizeof(tmp));
        if (f == nullptr) return;
        fputs("{\n  \"settings\": [\n", f);
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            char esc_k[256];
            char esc_v[4096];
            size_t w = 0;
            esc_k[0] = '\0';
            cb_append_escaped(esc_k, sizeof(esc_k), &w, r.key);
            w = 0;
            esc_v[0] = '\0';
            cb_append_escaped(esc_v, sizeof(esc_v), &w, r.value);
            fprintf(f, "    {\"key\": \"%s\", \"value\": \"%s\"}%s\n", esc_k, esc_v,
                    i + 1 < n ? "," : "");
        }
        fputs("  ]\n}\n", f);
        cb_commit_tmp(f, tmp, g_paths.settings_file());
    }

    void ensure(void) {
        if (this->loaded) return;
        this->loaded = 1;
        char buf[131072];
        if (!cb_read_text_file(g_paths.settings_file(), buf, sizeof(buf))) return;
        const char *p = buf;
        while ((int)this->items.len() < CB_MAX_SETTINGS) {
            char key[64];
            char val[1024];
            const char *after_key = nullptr;
            if (!cb_json_read_key(p, "key", key, sizeof(key), &after_key)) break;
            const char *after_val = nullptr;
            if (!cb_json_read_key(after_key, "value", val, sizeof(val), &after_val)) break;
            if (key[0] != '\0') {
                Record r;
                snprintf(r.key, sizeof(r.key), "%s", key);
                snprintf(r.value, sizeof(r.value), "%s", val);
                this->items.push(r);
            }
            p = after_val;
        }
    }

    int get_copy(const char *key, char *out, size_t cap) {
        this->ensure();
        if (key == nullptr) return 0;
        if (out != nullptr && cap > 0) out[0] = '\0';
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.key, key) == 0) {
                if (out != nullptr && cap > 0) snprintf(out, cap, "%s", r.value);
                return 1;
            }
        }
        return 0;
    }

    int set(const char *key, const char *value) {
        this->ensure();
        if (key == nullptr || key[0] == '\0') return 0;
        const char *val = value != nullptr ? value : "";
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.key, key) == 0) {
                snprintf(r.value, sizeof(r.value), "%s", val);
                this->items.set((size_t)i, r);
                this->save();
                return 1;
            }
        }
        if (n >= CB_MAX_SETTINGS) return 0;
        Record nr;
        snprintf(nr.key, sizeof(nr.key), "%s", key);
        snprintf(nr.value, sizeof(nr.value), "%s", val);
        this->items.push(nr);
        this->save();
        return 1;
    }
};

static SettingsStore g_settings;

static const char *SEARCH_PREFIX_GOOGLE = "https://www.google.com/search?q=";
static const char *SEARCH_PREFIX_BING = "https://www.bing.com/search?q=";
static const char *SEARCH_PREFIX_BRAVE = "https://search.brave.com/search?q=";
static const char *SEARCH_PREFIX_STARTPAGE = "https://www.startpage.com/sp/search?query=";
static const char *SEARCH_PREFIX_DEFAULT = "https://duckduckgo.com/?q=";

/* Search engine query prefix from settings.json (default DuckDuckGo). */
static const char *cb_search_prefix(void) {
    char eng[32];
    eng[0] = '\0';
    if (g_settings.get_copy("search_engine", eng, sizeof(eng))) {
        if (strcmp(eng, "google") == 0) return SEARCH_PREFIX_GOOGLE;
        if (strcmp(eng, "bing") == 0) return SEARCH_PREFIX_BING;
        if (strcmp(eng, "brave") == 0) return SEARCH_PREFIX_BRAVE;
        if (strcmp(eng, "startpage") == 0) return SEARCH_PREFIX_STARTPAGE;
    }
    return SEARCH_PREFIX_DEFAULT;
}

/* ---------------------------------------------------------- URL handling */

class UrlNormalizer {
    UrlNormalizer() { }

    int has_scheme(const char *s) {
        if (strncmp(s, "http://", 7) == 0) return 1;
        if (strncmp(s, "https://", 8) == 0) return 1;
        if (strncmp(s, "file://", 7) == 0) return 1;
        if (strncmp(s, "about:", 6) == 0) return 1;
        if (strncmp(s, "data:", 5) == 0) return 1;
        if (strncmp(s, "view-source:", 12) == 0) return 1;
        if (strncmp(s, "javascript:", 11) == 0) return 1;
        if (strncmp(s, "cbrowser-cert:", 14) == 0) return 1;
        return 0;
    }

    int is_local_host(const char *s) {
        if (strncmp(s, "localhost", 9) == 0 && (s[9] == '\0' || s[9] == ':' || s[9] == '/')) return 1;
        if (strncmp(s, "127.0.0.1", 9) == 0 && (s[9] == '\0' || s[9] == ':' || s[9] == '/')) return 1;
        if (strncmp(s, "[::1]", 5) == 0 && (s[5] == '\0' || s[5] == ':' || s[5] == '/')) return 1;
        if (strncmp(s, "0.0.0.0", 7) == 0 && (s[7] == '\0' || s[7] == ':' || s[7] == '/')) return 1;
        return 0;
    }

    int encode_spaces(const char *in, char *out, size_t cap) {
        const char *s = in;
        char *dst = out;
        size_t w = 0;
        for (size_t i = 0; s[i] != '\0'; i++) {
            unsigned char c = (unsigned char)s[i];
            char tmp[4];
            size_t rn = 0;
            if (c == ' ') {
                tmp[0] = '+'; tmp[1] = '\0'; rn = 1;
            } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                       c == '-' || c == '_' || c == '.' || c == '~') {
                tmp[0] = (char)c; tmp[1] = '\0'; rn = 1;
            } else {
                snprintf(tmp, sizeof(tmp), "%%%02X", c);
                rn = strlen(tmp);
            }
            if (w + rn + 1 >= cap) return 0;
            memcpy(dst + w, tmp, rn);
            w += rn;
        }
        dst[w] = '\0';
        return 1;
    }

    int zoom_site(const char *url, char *out, size_t cap) {
        if (out == nullptr || cap < 2) return 0;
        out[0] = '\0';
        if (url == nullptr || url[0] == '\0') {
            snprintf(out, cap, "start");
            return 1;
        }
        size_t start = 0;
        if (strncmp(url, "http://", 7) == 0) start = 7;
        else if (strncmp(url, "https://", 8) == 0) start = 8;
        else if (strncmp(url, "file:", 5) == 0) {
            snprintf(out, cap, "file");
            return 1;
        } else if (strncmp(url, "about:", 6) == 0 || strncmp(url, "data:", 5) == 0) {
            snprintf(out, cap, "start");
            return 1;
        }
        size_t end = start;
        while (url[end] != '\0' && url[end] != '/' && url[end] != '?' && url[end] != '#') end++;
        size_t host = start;
        for (size_t i = start; i < end; i++) {
            if (url[i] == '@') host = i + 1;
        }
        size_t host_end = end;
        for (size_t i = host; i < end; i++) {
            if (url[i] == ':') {
                int port = 1;
                for (size_t j = i + 1; j < end; j++) {
                    if (url[j] < '0' || url[j] > '9') { port = 0; break; }
                }
                if (port) { host_end = i; break; }
            }
        }
        size_t n = host_end - host;
        if (n == 0) {
            snprintf(out, cap, "start");
            return 1;
        }
        if (n >= cap) n = cap - 1;
        for (size_t i = 0; i < n; i++) {
            char c = url[host + i];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            out[i] = c;
        }
        out[n] = '\0';
        return 1;
    }

    int normalize(const char *input, char *out, size_t cap) {
        if (input == nullptr || out == nullptr || cap < 16) return 0;
        const char *in = input;
        while (*in == ' ' || *in == '\t' || *in == '\n') in++;
        size_t len = strlen(in);
        while (len > 0 && (in[len - 1] == ' ' || in[len - 1] == '\t' || in[len - 1] == '\n' || in[len - 1] == '\r')) len--;
        if (len == 0) {
            snprintf(out, cap, "about:blank");
            return 1;
        }
        if (len >= cap) return 0;
        char trimmed[2048];
        if (len >= sizeof(trimmed)) len = sizeof(trimmed) - 1;
        memcpy(trimmed, in, len);
        trimmed[len] = '\0';
        if (this->has_scheme(trimmed)) {
            memcpy(out, trimmed, len + 1);
            return 1;
        }
        int looks_host = 0;
        for (size_t i = 0; i < len; i++) {
            if (trimmed[i] == '.' && i > 0 && i + 1 < len) looks_host = 1;
            if (trimmed[i] == '/' && i > 0) looks_host = 1;
            if (trimmed[i] == ':' && i > 0 && trimmed[i + 1] >= '0' && trimmed[i + 1] <= '9') looks_host = 1;
        }
        if (trimmed[0] == '/' || trimmed[0] == '~') looks_host = 0;
        if (looks_host && strchr(trimmed, ' ') == nullptr) {
            snprintf(out, cap, "%s%s", this->is_local_host(trimmed) ? "http://" : "https://", trimmed);
            return 1;
        }
        if (trimmed[0] == '/' || trimmed[0] == '.') {
            snprintf(out, cap, "file://%s", trimmed);
            return 1;
        }
        char enc[2048];
        if (!this->encode_spaces(trimmed, enc, sizeof(enc))) return 0;
        snprintf(out, cap, "%s%s", cb_search_prefix(), enc);
        return 1;
    }
};

static UrlNormalizer g_url;

/* -------------------------------------------------------------- bookmarks */

class BookmarkStore {
    int loaded;
    vector<Record, arena> items;

    BookmarkStore() { }

    void drop(void) { this->items.drop(); }

    void init(void) {
        this->loaded = 0;
        this->items = vector<Record, arena>();
    }

    void save(void) {
        char tmp[1300];
        FILE *f = cb_open_tmp(g_paths.bookmark_file(), tmp, sizeof(tmp));
        if (f == nullptr) return;
        fputs("{\n  \"bookmarks\": [\n", f);
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            char esc_title[1024];
            char esc_url[8192];
            size_t w = 0;
            esc_title[0] = '\0';
            cb_append_escaped(esc_title, sizeof(esc_title), &w, r.title);
            w = 0;
            esc_url[0] = '\0';
            cb_append_escaped(esc_url, sizeof(esc_url), &w, r.url);
            fprintf(f, "    {\"title\": \"%s\", \"url\": \"%s\"}%s\n", esc_title, esc_url,
                    i + 1 < n ? "," : "");
        }
        fputs("  ]\n}\n", f);
        cb_commit_tmp(f, tmp, g_paths.bookmark_file());
    }

    void ensure(void) {
        if (this->loaded) return;
        this->loaded = 1;
        char buf[1 << 20];
        if (!cb_read_text_file(g_paths.bookmark_file(), buf, sizeof(buf))) return;
        const char *p = buf;
        while ((int)this->items.len() < CB_MAX_BOOKMARKS) {
            char title[256];
            char url[2048];
            const char *after_title = nullptr;
            if (!cb_json_read_key(p, "title", title, sizeof(title), &after_title)) break;
            const char *after_url = nullptr;
            if (!cb_json_read_key(after_title, "url", url, sizeof(url), &after_url)) break;
            if (url[0] != '\0') {
                Record r;
                snprintf(r.title, sizeof(r.title), "%s", title[0] ? title : url);
                snprintf(r.url, sizeof(r.url), "%s", url);
                this->items.push(r);
            }
            p = after_url;
        }
    }

    int count(void) {
        this->ensure();
        return (int)this->items.len();
    }

    int at(int index, char *url, size_t urlcap, char *title, size_t titlecap) {
        this->ensure();
        if (index < 0 || index >= (int)this->items.len()) return 0;
        Record r = this->items.at((size_t)index);
        if (url != nullptr && urlcap > 0) snprintf(url, urlcap, "%s", r.url);
        if (title != nullptr && titlecap > 0) snprintf(title, titlecap, "%s", r.title);
        return 1;
    }

    int contains(const char *url) {
        this->ensure();
        if (url == nullptr) return 0;
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.url, url) == 0) return 1;
        }
        return 0;
    }

    int add(const char *url, const char *title) {
        this->ensure();
        if (url == nullptr || url[0] == '\0') return 0;
        const char *safe_title = (title != nullptr && title[0] != '\0') ? title : url;
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.url, url) == 0) {
                snprintf(r.title, sizeof(r.title), "%s", safe_title);
                this->items.set((size_t)i, r);
                this->save();
                return 1;
            }
        }
        if (n >= CB_MAX_BOOKMARKS) return 0;
        Record nr;
        snprintf(nr.title, sizeof(nr.title), "%s", safe_title);
        snprintf(nr.url, sizeof(nr.url), "%s", url);
        this->items.push(nr);
        this->save();
        return 1;
    }

    int remove(const char *url) {
        this->ensure();
        if (url == nullptr) return 0;
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.url, url) == 0) {
                this->items.erase((size_t)i);
                this->save();
                return 1;
            }
        }
        return 0;
    }

    int toggle(const char *url, const char *title) {
        this->ensure();
        if (url == nullptr || url[0] == '\0') return -1;
        if (this->contains(url)) {
            this->remove(url);
            return 0;
        }
        this->add(url, title);
        return 1;
    }
};

static BookmarkStore g_bookmarks;

/* ---------------------------------------------------------- per-site zoom */

class ZoomStore {
    int loaded;
    vector<Record, arena> items;

    ZoomStore() { }

    void drop(void) { this->items.drop(); }

    void init(void) {
        this->loaded = 0;
        this->items = vector<Record, arena>();
    }

    void save(void) {
        char tmp[1300];
        FILE *f = cb_open_tmp(g_paths.zoom_file(), tmp, sizeof(tmp));
        if (f == nullptr) return;
        fputs("{\n  \"zoom\": [\n", f);
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            char esc_site[1024];
            size_t w = 0;
            esc_site[0] = '\0';
            cb_append_escaped(esc_site, sizeof(esc_site), &w, r.site);
            fprintf(f, "    {\"site\": \"%s\", \"percent\": %d}%s\n", esc_site, r.percent,
                    i + 1 < n ? "," : "");
        }
        fputs("  ]\n}\n", f);
        cb_commit_tmp(f, tmp, g_paths.zoom_file());
    }

    void ensure(void) {
        if (this->loaded) return;
        this->loaded = 1;
        char buf[262144];
        if (!cb_read_text_file(g_paths.zoom_file(), buf, sizeof(buf))) return;
        const char *p = buf;
        while ((int)this->items.len() < CB_MAX_ZOOMS) {
            char site[256];
            char pct[16];
            const char *after_site = nullptr;
            if (!cb_json_read_key(p, "site", site, sizeof(site), &after_site)) break;
            const char *after_pct = nullptr;
            if (!cb_json_read_key(after_site, "percent", pct, sizeof(pct), &after_pct)) break;
            int v = atoi(pct);
            if (v < 50) v = 50;
            if (v > 300) v = 300;
            Record r;
            snprintf(r.site, sizeof(r.site), "%s", site);
            r.percent = v;
            this->items.push(r);
            p = after_pct;
        }
    }

    int get(const char *url) {
        this->ensure();
        char site[256];
        if (!g_url.zoom_site(url, site, sizeof(site))) return 100;
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.site, site) == 0) return r.percent;
        }
        return 100;
    }

    int set(const char *url, int percent) {
        this->ensure();
        if (percent < 50) percent = 50;
        if (percent > 300) percent = 300;
        char site[256];
        if (!g_url.zoom_site(url, site, sizeof(site))) return percent;
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.site, site) == 0) {
                r.percent = percent;
                this->items.set((size_t)i, r);
                this->save();
                return percent;
            }
        }
        if (n < CB_MAX_ZOOMS) {
            Record nr;
            snprintf(nr.site, sizeof(nr.site), "%s", site);
            nr.percent = percent;
            this->items.push(nr);
        }
        this->save();
        return percent;
    }
};

static ZoomStore g_zooms;

/* ----------------------------------------------------------------- history */

static int cb_contains_nocase(const char *haystack, const char *needle) {
    if (needle == nullptr || needle[0] == '\0') return 1;
    if (haystack == nullptr) return 0;
    size_t nl = strlen(needle);
    for (size_t i = 0; haystack[i] != '\0'; i++) {
        size_t k = 0;
        while (k < nl && haystack[i + k] != '\0') {
            char a = haystack[i + k];
            char b = needle[k];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            k++;
        }
        if (k == nl) return 1;
    }
    return 0;
}

static int cb_recordable_url(const char *url) {
    if (url == nullptr || url[0] == '\0') return 0;
    return strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0 || strncmp(url, "file://", 7) == 0;
}

class HistoryStore {
    int loaded;
    vector<Record, arena> items;

    HistoryStore() { }

    void drop(void) { this->items.drop(); }

    void init(void) {
        this->loaded = 0;
        this->items = vector<Record, arena>();
    }

    void save(void) {
        char tmp[1300];
        FILE *f = cb_open_tmp(g_paths.history_file(), tmp, sizeof(tmp));
        if (f == nullptr) return;
        fputs("{\n  \"history\": [\n", f);
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            char esc_t[1024];
            char esc_u[8192];
            size_t w = 0;
            esc_t[0] = '\0';
            cb_append_escaped(esc_t, sizeof(esc_t), &w, r.title);
            w = 0;
            esc_u[0] = '\0';
            cb_append_escaped(esc_u, sizeof(esc_u), &w, r.url);
            fprintf(f, "    {\"url\": \"%s\", \"title\": \"%s\", \"visited\": %lld}%s\n", esc_u, esc_t,
                    r.visited, i + 1 < n ? "," : "");
        }
        fputs("  ]\n}\n", f);
        cb_commit_tmp(f, tmp, g_paths.history_file());
    }

    void ensure(void) {
        if (this->loaded) return;
        this->loaded = 1;
        char buf[1 << 20];
        if (!cb_read_text_file(g_paths.history_file(), buf, sizeof(buf))) return;
        const char *p = buf;
        while ((int)this->items.len() < CB_MAX_HISTORY) {
            char url[2048];
            char title[256];
            char visited[32];
            const char *after_u = nullptr;
            if (!cb_json_read_key(p, "url", url, sizeof(url), &after_u)) break;
            const char *after_t = nullptr;
            if (!cb_json_read_key(after_u, "title", title, sizeof(title), &after_t)) break;
            const char *after_v = nullptr;
            if (!cb_json_read_key(after_t, "visited", visited, sizeof(visited), &after_v)) {
                snprintf(visited, sizeof(visited), "0");
                after_v = after_t;
            }
            if (url[0] != '\0') {
                Record r;
                snprintf(r.url, sizeof(r.url), "%s", url);
                snprintf(r.title, sizeof(r.title), "%s", title[0] ? title : url);
                r.visited = atoll(visited);
                this->items.push(r);
            }
            p = after_v;
        }
    }

    int count(void) {
        this->ensure();
        return (int)this->items.len();
    }

    int at(int index, char *url, size_t urlcap, char *title, size_t titlecap, long long *vis) {
        this->ensure();
        if (index < 0 || index >= (int)this->items.len()) return 0;
        Record r = this->items.at((size_t)index);
        if (url != nullptr && urlcap > 0) snprintf(url, urlcap, "%s", r.url);
        if (title != nullptr && titlecap > 0) snprintf(title, titlecap, "%s", r.title);
        if (vis != nullptr) *vis = r.visited;
        return 1;
    }

    int index_of(const char *url) {
        if (url == nullptr) return -1;
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.url, url) == 0) return i;
        }
        return -1;
    }

    int add(const char *url, const char *title) {
        this->ensure();
        if (!cb_recordable_url(url)) return 0;
        int existing = this->index_of(url);
        if (existing >= 0) {
            this->items.erase((size_t)existing);
        } else if ((int)this->items.len() >= CB_MAX_HISTORY) {
            size_t last = this->items.len() - 1u;
            this->items.erase(last);
        }
        const char *safe_title = (title != nullptr && title[0] != '\0') ? title : url;
        Record nr;
        snprintf(nr.url, sizeof(nr.url), "%s", url);
        snprintf(nr.title, sizeof(nr.title), "%s", safe_title);
        nr.visited = (long long)time(nullptr);
        this->items.insert(0u, nr);
        this->save();
        return 1;
    }

    int remove(const char *url) {
        this->ensure();
        if (url == nullptr) return 0;
        int removed = 0;
        int i = 0;
        while (i < (int)this->items.len()) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.url, url) == 0) {
                this->items.erase((size_t)i);
                removed = 1;
            } else {
                i++;
            }
        }
        if (removed) this->save();
        return removed;
    }

    int clear(void) {
        this->ensure();
        this->items.clear();
        this->save();
        return 1;
    }

    int search(const char *query, int nth) {
        this->ensure();
        int seen = 0;
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (cb_contains_nocase(r.url, query) || cb_contains_nocase(r.title, query)) {
                if (seen == nth) return i;
                seen++;
            }
        }
        return -1;
    }
};

static HistoryStore g_history;

/* --------------------------------------------------------------- downloads */

class DownloadsStore {
    int loaded;
    vector<Record, arena> items;

    DownloadsStore() { }

    void drop(void) { this->items.drop(); }

    void init(void) {
        this->loaded = 0;
        this->items = vector<Record, arena>();
    }

    void save(void) {
        char tmp[1300];
        FILE *f = cb_open_tmp(g_paths.downloads_file(), tmp, sizeof(tmp));
        if (f == nullptr) return;
        fputs("{\n  \"downloads\": [\n", f);
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            char esc_id[128];
            char esc_url[8192];
            char esc_name[1024];
            char esc_path[4096];
            char esc_state[128];
            size_t w = 0;
            esc_id[0] = '\0'; cb_append_escaped(esc_id, sizeof(esc_id), &w, r.id);
            w = 0; esc_url[0] = '\0'; cb_append_escaped(esc_url, sizeof(esc_url), &w, r.url);
            w = 0; esc_name[0] = '\0'; cb_append_escaped(esc_name, sizeof(esc_name), &w, r.name);
            w = 0; esc_path[0] = '\0'; cb_append_escaped(esc_path, sizeof(esc_path), &w, r.path);
            w = 0; esc_state[0] = '\0'; cb_append_escaped(esc_state, sizeof(esc_state), &w, r.state);
            fprintf(f, "    {\"id\": \"%s\", \"url\": \"%s\", \"filename\": \"%s\", \"path\": \"%s\", \"state\": \"%s\", \"received\": %lld, \"total\": %lld, \"started\": %lld}%s\n",
                    esc_id, esc_url, esc_name, esc_path, esc_state,
                    r.received, r.total, r.started,
                    i + 1 < n ? "," : "");
        }
        fputs("  ]\n}\n", f);
        cb_commit_tmp(f, tmp, g_paths.downloads_file());
    }

    void ensure(void) {
        if (this->loaded) return;
        this->loaded = 1;
        char buf[1 << 20];
        if (!cb_read_text_file(g_paths.downloads_file(), buf, sizeof(buf))) return;
        const char *p = buf;
        while ((int)this->items.len() < CB_MAX_DOWNLOADS) {
            char id[48];
            char url[2048];
            char name[256];
            char path[1024];
            char state[24];
            char rec[32];
            char tot[32];
            char st[32];
            const char *after_id = nullptr;
            if (!cb_json_read_key(p, "id", id, sizeof(id), &after_id)) break;
            const char *after_url = nullptr;
            if (!cb_json_read_key(after_id, "url", url, sizeof(url), &after_url)) break;
            const char *after_name = nullptr;
            if (!cb_json_read_key(after_url, "filename", name, sizeof(name), &after_name)) break;
            const char *after_path = nullptr;
            if (!cb_json_read_key(after_name, "path", path, sizeof(path), &after_path)) break;
            const char *after_state = nullptr;
            if (!cb_json_read_key(after_path, "state", state, sizeof(state), &after_state)) break;
            const char *after_rec = nullptr;
            if (!cb_json_read_key(after_state, "received", rec, sizeof(rec), &after_rec)) { snprintf(rec, sizeof(rec), "0"); after_rec = after_state; }
            const char *after_tot = nullptr;
            if (!cb_json_read_key(after_rec, "total", tot, sizeof(tot), &after_tot)) { snprintf(tot, sizeof(tot), "0"); after_tot = after_rec; }
            const char *after_started = nullptr;
            if (!cb_json_read_key(after_tot, "started", st, sizeof(st), &after_started)) { snprintf(st, sizeof(st), "0"); after_started = after_tot; }
            Record r;
            snprintf(r.id, sizeof(r.id), "%s", id);
            snprintf(r.url, sizeof(r.url), "%s", url);
            snprintf(r.name, sizeof(r.name), "%s", name);
            snprintf(r.path, sizeof(r.path), "%s", path);
            snprintf(r.state, sizeof(r.state), "%s", state[0] ? state : "completed");
            r.received = atoll(rec);
            r.total = atoll(tot);
            r.started = atoll(st);
            this->items.push(r);
            p = after_started;
        }
    }

    int index_of_path(const char *path) {
        if (path == nullptr) return -1;
        int n = (int)this->items.len();
        for (int i = 0; i < n; i++) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.path, path) == 0) return i;
        }
        return -1;
    }

    int clear_finished(void) {
        this->ensure();
        int i = 0;
        while (i < (int)this->items.len()) {
            Record r = this->items.at((size_t)i);
            if (strcmp(r.state, "downloading") == 0) {
                i++;
            } else {
                this->items.erase((size_t)i);
            }
        }
        this->save();
        return 1;
    }

    int add(const char *url, const char *filename, const char *path, long long total) {
        this->ensure();
        if (path == nullptr || path[0] == '\0') return -1;
        int idx = this->index_of_path(path);
        if (idx < 0) {
            if ((int)this->items.len() >= CB_MAX_DOWNLOADS) {
                this->clear_finished();
                if ((int)this->items.len() >= CB_MAX_DOWNLOADS) return -1;
            }
            idx = (int)this->items.len();
            Record r;
            snprintf(r.id, sizeof(r.id), "dl-%lld-%d", (long long)time(nullptr), idx);
            snprintf(r.url, sizeof(r.url), "%s", url != nullptr ? url : "");
            snprintf(r.name, sizeof(r.name), "%s", (filename != nullptr && filename[0] != '\0') ? filename : "download");
            snprintf(r.path, sizeof(r.path), "%s", path);
            snprintf(r.state, sizeof(r.state), "downloading");
            r.received = 0;
            r.total = total > 0 ? total : 0;
            r.started = (long long)time(nullptr);
            this->items.push(r);
        } else {
            Record r = this->items.at((size_t)idx);
            if (url != nullptr && url[0] != '\0') snprintf(r.url, sizeof(r.url), "%s", url);
            if (filename != nullptr && filename[0] != '\0') snprintf(r.name, sizeof(r.name), "%s", filename);
            if (total > 0) r.total = total;
            snprintf(r.state, sizeof(r.state), "downloading");
            r.received = 0;
            this->items.set((size_t)idx, r);
        }
        this->save();
        return idx;
    }

    int update(const char *path, long long rec, long long total, const char *state) {
        this->ensure();
        int idx = this->index_of_path(path);
        if (idx < 0) return 0;
        Record r = this->items.at((size_t)idx);
        if (rec >= 0) r.received = rec;
        if (total > 0) r.total = total;
        if (state != nullptr && state[0] != '\0') snprintf(r.state, sizeof(r.state), "%s", state);
        this->items.set((size_t)idx, r);
        this->save();
        return 1;
    }

    int remove(const char *path) {
        this->ensure();
        int idx = this->index_of_path(path);
        if (idx < 0) return 0;
        this->items.erase((size_t)idx);
        this->save();
        return 1;
    }

    int count(void) {
        this->ensure();
        return (int)this->items.len();
    }

    int at(int index, char *url, size_t urlcap, char *filename, size_t fncap,
           char *path, size_t pathcap, char *state, size_t statecap,
           long long *rec, long long *total) {
        this->ensure();
        if (index < 0 || index >= (int)this->items.len()) return 0;
        Record r = this->items.at((size_t)index);
        if (url != nullptr && urlcap > 0) snprintf(url, urlcap, "%s", r.url);
        if (filename != nullptr && fncap > 0) snprintf(filename, fncap, "%s", r.name);
        if (path != nullptr && pathcap > 0) snprintf(path, pathcap, "%s", r.path);
        if (state != nullptr && statecap > 0) snprintf(state, statecap, "%s", r.state);
        if (rec != nullptr) *rec = r.received;
        if (total != nullptr) *total = r.total;
        return 1;
    }
};

static DownloadsStore g_downloads;

/* -------------------------------------------------------------- start page */

class StartPage {
    char html[8192];
    int built;

    StartPage() { }

    void drop(void) { this->html[0] = '\0'; }

    void init(void) {
        this->built = 0;
        this->html[0] = '\0';
    }

    const char *get(void) {
        if (!this->built) {
            snprintf(this->html, sizeof(this->html), "%s%s", START_PAGE_HEAD, START_PAGE_LINKS);
            this->built = 1;
        }
        return this->html;
    }
};

static StartPage g_start_page;
static int g_runtime_ready = 0;

static void cb_runtime_init(void) {
    if (g_runtime_ready) return;
    g_runtime_ready = 1;
    g_paths.init();
    g_settings.init();
    g_bookmarks.init();
    g_zooms.init();
    g_history.init();
    g_downloads.init();
    g_start_page.init();
}

const char *cb_start_page_html(void) {
    cb_runtime_init();
    return g_start_page.get();
}

/* ----------------------------------------------------- persisted C API */

const char *cb_state_dir(void) {
    cb_runtime_init();
    return g_paths.dir_cstr();
}

void cb_state_init(const char *dir) {
    cb_runtime_init();
    g_paths.configure(dir);
}

int cb_normalize_url(const char *input, char *out, size_t cap) {
    cb_runtime_init();
    return g_url.normalize(input, out, cap);
}

/* Bookmarks */
int cb_bookmarks_count(void) { return g_bookmarks.count(); }

int cb_bookmark_at(int index, char *url, size_t urlcap, char *title, size_t titlecap) {
    return g_bookmarks.at(index, url, urlcap, title, titlecap);
}

int cb_bookmark_contains(const char *url) { return g_bookmarks.contains(url); }

int cb_bookmarks_add(const char *url, const char *title) { return g_bookmarks.add(url, title); }

int cb_bookmarks_remove(const char *url) { return g_bookmarks.remove(url); }

int cb_bookmarks_toggle(const char *url, const char *title) { return g_bookmarks.toggle(url, title); }

/* Per-site zoom */
int cb_zoom_get(const char *url) { return g_zooms.get(url); }

int cb_zoom_set(const char *url, int percent) { return g_zooms.set(url, percent); }

int cb_zoom_site(const char *url, char *out, size_t cap) {
    return g_url.zoom_site(url, out, cap);
}

/* Settings */
int cb_setting_get(const char *key, char *out, size_t cap) {
    return g_settings.get_copy(key, out, cap);
}

int cb_setting_set(const char *key, const char *value) {
    return g_settings.set(key, value);
}

int cb_setting_int(const char *key, int fallback) {
    char v[32];
    if (!g_settings.get_copy(key, v, sizeof(v))) return fallback;
    if (v[0] == '\0') return fallback;
    return atoi(v);
}

/* History */
int cb_history_count(void) { return g_history.count(); }

int cb_history_at(int index, char *url, size_t urlcap, char *title, size_t titlecap, long long *visited) {
    return g_history.at(index, url, urlcap, title, titlecap, visited);
}

int cb_history_add(const char *url, const char *title) { return g_history.add(url, title); }

int cb_history_remove(const char *url) { return g_history.remove(url); }

int cb_history_clear(void) { return g_history.clear(); }

int cb_history_search(const char *query, int nth) { return g_history.search(query, nth); }

/* Session */
int cb_session_save(const char *const *urls, int count, int active) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_paths.session_file(), tmp, sizeof(tmp));
    if (f == nullptr) return 0;
    int saved = 0;
    for (int i = 0; i < count; i++) {
        if (urls == nullptr || urls[i] == nullptr || urls[i][0] == '\0') continue;
        if (strcmp(urls[i], "about:blank") == 0) continue;
        saved++;
    }
    int clamped_active = active;
    if (clamped_active < 0 || clamped_active >= saved) clamped_active = 0;
    fprintf(f, "{\n  \"active\": %d,\n  \"saved_at\": %lld,\n  \"tabs\": [\n", clamped_active, (long long)time(nullptr));
    int written = 0;
    for (int i = 0; i < count; i++) {
        if (urls == nullptr || urls[i] == nullptr || urls[i][0] == '\0') continue;
        if (strcmp(urls[i], "about:blank") == 0) continue;
        char esc[8192];
        size_t w = 0;
        esc[0] = '\0';
        cb_append_escaped(esc, sizeof(esc), &w, urls[i]);
        written++;
        fprintf(f, "    {\"url\": \"%s\"}%s\n", esc, written < saved ? "," : "");
    }
    fputs("  ]\n}\n", f);
    cb_commit_tmp(f, tmp, g_paths.session_file());
    return saved;
}

int cb_session_load(char *out, size_t outcap, int *active) {
    if (active != nullptr) *active = 0;
    if (out == nullptr || outcap == 0) return 0;
    out[0] = '\0';
    char buf[1 << 20];
    if (!cb_read_text_file(g_paths.session_file(), buf, sizeof(buf))) return 0;
    char act[32];
    const char *after_active = buf;
    if (cb_json_read_key(buf, "active", act, sizeof(act), &after_active) && active != nullptr) {
        *active = atoi(act);
    }
    const char *p = buf;
    int count = 0;
    size_t w = 0;
    /* Skip to the "tabs" array so the "active" key cannot match. */
    const char *tabs = strstr(buf, "\"tabs\"");
    if (tabs != nullptr) p = tabs;
    char url[2048];
    while (count < 64) {
        const char *after_url = nullptr;
        url[0] = '\0';
        if (!cb_json_read_key(p, "url", url, sizeof(url), &after_url)) break;
        if (url[0] != '\0') {
            size_t ul = strlen(url);
            if (w + ul + 2 < outcap) {
                if (w > 0) out[w++] = '\n';
                memcpy(out + w, url, ul);
                w += ul;
                out[w] = '\0';
                count++;
            }
        }
        p = after_url;
    }
    return count;
}

int cb_session_clear(void) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_paths.session_file(), tmp, sizeof(tmp));
    if (f == nullptr) return 0;
    fputs("{\n  \"active\": 0,\n  \"tabs\": []\n}\n", f);
    cb_commit_tmp(f, tmp, g_paths.session_file());
    return 1;
}

/* Downloads */
int cb_download_add(const char *url, const char *filename, const char *path, long long total) {
    return g_downloads.add(url, filename, path, total);
}

int cb_download_update(const char *path, long long received, long long total, const char *state) {
    return g_downloads.update(path, received, total, state);
}

int cb_download_remove(const char *path) { return g_downloads.remove(path); }

int cb_downloads_clear_finished(void) { return g_downloads.clear_finished(); }

int cb_download_count(void) { return g_downloads.count(); }

int cb_download_at(int index, char *url, size_t urlcap, char *filename, size_t fncap,
                   char *path, size_t pathcap, char *state, size_t statecap,
                   long long *received, long long *total) {
    return g_downloads.at(index, url, urlcap, filename, fncap, path, pathcap, state, statecap,
                          received, total);
}

/* -------------------------------------------------------------- selftest */

static int cb_selftest(void) {
    int pass = 0;
    int total = 0;
    char out[256];

    char tmpl[128];
    snprintf(tmpl, sizeof(tmpl), "/tmp/cbrowser-selftest-%d", (int)getpid());
    mkdir(tmpl, 0700);
    char *dir = tmpl;
    cb_state_init(dir);

    total++;
    if (cb_normalize_url("example.com", out, sizeof(out)) && strcmp(out, "https://example.com") == 0) pass++;
    else printf("FAIL: host -> '%s'\n", out);
    total++;
    if (cb_normalize_url("https://example.com/a?b=1", out, sizeof(out)) && strcmp(out, "https://example.com/a?b=1") == 0) pass++;
    else printf("FAIL: scheme kept -> '%s'\n", out);
    total++;
    if (cb_normalize_url("  about:blank  ", out, sizeof(out)) && strcmp(out, "about:blank") == 0) pass++;
    else printf("FAIL: about:blank -> '%s'\n", out);
    total++;
    if (cb_normalize_url("c plus browser", out, sizeof(out)) && strcmp(out, "https://duckduckgo.com/?q=c+plus+browser") == 0) pass++;
    else printf("FAIL: search -> '%s'\n", out);
    total++;
    if (cb_normalize_url("file:///tmp/a.html", out, sizeof(out)) && strcmp(out, "file:///tmp/a.html") == 0) pass++;
    else printf("FAIL: file url -> '%s'\n", out);
    total++;
    if (cb_normalize_url("", out, sizeof(out)) && strcmp(out, "about:blank") == 0) pass++;
    else printf("FAIL: empty -> '%s'\n", out);
    total++;
    if (cb_normalize_url("localhost:8080", out, sizeof(out)) && strcmp(out, "http://localhost:8080") == 0) pass++;
    else printf("FAIL: localhost -> '%s'\n", out);
    total++;
    if (cb_normalize_url("/tmp/a.html", out, sizeof(out)) && strcmp(out, "file:///tmp/a.html") == 0) pass++;
    else printf("FAIL: local path -> '%s'\n", out);
    total++;
    cb_setting_set("search_engine", "google");
    if (cb_normalize_url("c plus browser", out, sizeof(out)) && strcmp(out, "https://www.google.com/search?q=c+plus+browser") == 0) pass++;
    else printf("FAIL: google search -> '%s'\n", out);
    cb_setting_set("search_engine", "duckduckgo");

    const char *html = cb_start_page_html();
    total++;
    if (html != nullptr && strstr(html, "<title>CBrowser</title>") != nullptr &&
        strstr(html, "haseeb-heaven/awesome-c-plus") != nullptr && strstr(html, "&#8984;F") != nullptr &&
        strstr(html, "private window") != nullptr && strlen(html) > 500) pass++;
    else printf("FAIL: start page\n");

    total++;
    if (cb_bookmarks_add("https://example.com", "Example") && cb_bookmarks_count() == 1 && cb_bookmark_contains("https://example.com")) pass++;
    else printf("FAIL: bookmark add\n");
    total++;
    if (cb_bookmarks_add("https://cplus.dev", "C+ language") && cb_bookmarks_count() == 2) pass++;
    else printf("FAIL: bookmark add 2\n");
    cb_state_init(dir);
    total++;
    char u[2048];
    char t[256];
    if (cb_bookmarks_count() == 2 && cb_bookmark_at(0, u, sizeof(u), t, sizeof(t)) &&
        strcmp(u, "https://example.com") == 0 && strcmp(t, "Example") == 0) pass++;
    else printf("FAIL: bookmark persistence -> %d %s %s\n", cb_bookmarks_count(), u, t);
    total++;
    if (cb_bookmarks_remove("https://example.com") && !cb_bookmark_contains("https://example.com") && cb_bookmarks_count() == 1) pass++;
    else printf("FAIL: bookmark remove\n");
    cb_state_init(dir);
    total++;
    if (cb_bookmarks_count() == 1 && cb_bookmark_contains("https://cplus.dev")) pass++;
    else printf("FAIL: bookmark remove persisted\n");
    total++;
    if (cb_bookmarks_toggle("https://example.com", "Example") == 1 && cb_bookmark_contains("https://example.com") &&
        cb_bookmarks_toggle("https://example.com", "Example") == 0 && !cb_bookmark_contains("https://example.com")) pass++;
    else printf("FAIL: bookmark toggle\n");

    total++;
    if (cb_zoom_get("https://example.com/page") == 100) pass++;
    else printf("FAIL: default zoom\n");
    total++;
    if (cb_zoom_set("https://example.com/page", 125) == 125 && cb_zoom_get("https://example.com/other") == 125 && cb_zoom_get("https://other.example.com/x") == 100) pass++;
    else printf("FAIL: zoom set/get\n");
    cb_state_init(dir);
    total++;
    if (cb_zoom_get("https://example.com/other") == 125 && cb_zoom_get("https://cplus.dev/") == 100) pass++;
    else printf("FAIL: zoom persisted / per site\n");
    total++;
    if (cb_zoom_set("https://example.com/", 500) == 300 && cb_zoom_set("https://example.com/", 100) == 100) pass++;
    else printf("FAIL: zoom clamp/reset\n");

    /* settings */
    cb_state_init(dir);
    total++;
    if (!cb_setting_get("homepage", out, sizeof(out))) pass++;
    else printf("FAIL: missing setting -> '%s'\n", out);
    cb_setting_set("homepage", "https://example.com/home");
    cb_setting_set("restore_session", "1");
    cb_setting_set("search_engine", "brave");
    cb_setting_set("download_dir", "/tmp/dl");
    cb_state_init(dir);
    total++;
    if (cb_setting_get("homepage", out, sizeof(out)) && strcmp(out, "https://example.com/home") == 0 &&
        cb_setting_get("search_engine", out, sizeof(out)) && strcmp(out, "brave") == 0 &&
        cb_setting_get("download_dir", out, sizeof(out)) && strcmp(out, "/tmp/dl") == 0 && cb_setting_int("restore_session", 0) == 1) pass++;
    else printf("FAIL: settings persisted -> '%s'\n", out);
    cb_setting_set("homepage", "");
    cb_setting_set("search_engine", "duckduckgo");
    cb_setting_set("restore_session", "1");
    cb_setting_set("download_dir", "");

    /* history */
    cb_state_init(dir);
    total++;
    if (cb_history_add("https://example.com/a", "Example A") && cb_history_add("https://example.com/b", "Example B") &&
        cb_history_count() == 2 && cb_history_at(0, u, sizeof(u), t, sizeof(t), nullptr) && strcmp(u, "https://example.com/b") == 0) pass++;
    else printf("FAIL: history add/recent-first\n");
    total++;
    if (cb_history_add("https://example.com/a", "Example A updated") && cb_history_count() == 2 &&
        cb_history_at(0, u, sizeof(u), t, sizeof(t), nullptr) && strcmp(u, "https://example.com/a") == 0 &&
        cb_history_at(1, u, sizeof(u), t, sizeof(t), nullptr) && strcmp(u, "https://example.com/b") == 0) pass++;
    else printf("FAIL: history dedupe/move-to-front\n");
    cb_state_init(dir);
    total++;
    long long visited = 0;
    if (cb_history_count() == 2 && cb_history_at(0, u, sizeof(u), t, sizeof(t), &visited) && visited > 0) pass++;
    else printf("FAIL: history persisted\n");
    total++;
    if (cb_history_search("updated", 0) == 0 && cb_history_search("example.com/b", 0) == 1 && cb_history_search("nope", 0) == -1) pass++;
    else printf("FAIL: history search\n");
    total++;
    if (cb_history_add("about:blank", "blank") == 0 && cb_history_add("javascript:void(0)", "") == 0 && cb_history_count() == 2) pass++;
    else printf("FAIL: history rejects non-web urls\n");
    total++;
    if (cb_history_remove("https://example.com/b") && cb_history_count() == 1) pass++;
    else printf("FAIL: history remove\n");
    total++;
    if (cb_history_clear() && cb_history_count() == 0) pass++;
    else printf("FAIL: history clear\n");
    cb_state_init(dir);
    total++;
    if (cb_history_count() == 0) pass++;
    else printf("FAIL: history clear persisted\n");

    /* session */
    const char *tabs[] = {"https://example.com/one", "https://example.com/two", "about:blank", ""};
    total++;
    if (cb_session_save(tabs, 4, 1) == 2) pass++;
    else printf("FAIL: session save count\n");
    char buf[8192];
    int active = -1;
    total++;
    if (cb_session_load(buf, sizeof(buf), &active) == 2 && active == 1 &&
        strstr(buf, "https://example.com/one") != nullptr && strstr(buf, "https://example.com/two") != nullptr) pass++;
    else printf("FAIL: session load -> %d active=%d '%s'\n", cb_session_load(buf, sizeof(buf), &active), active, buf);
    total++;
    if (cb_session_clear() && cb_session_load(buf, sizeof(buf), &active) == 0) pass++;
    else printf("FAIL: session clear\n");
    total++;
    if (cb_session_save(tabs, 2, 9) == 2 && cb_session_load(buf, sizeof(buf), &active) == 2 && active == 0) pass++;
    else printf("FAIL: session active clamp -> %d\n", active);
    cb_session_clear();

    /* downloads */
    cb_state_init(dir);
    total++;
    if (cb_download_add("https://example.com/f.bin", "f.bin", "/tmp/cb-dl-f.bin", 4000) == 0 && cb_download_count() == 1) pass++;
    else printf("FAIL: download add\n");
    total++;
    if (cb_download_update("/tmp/cb-dl-f.bin", 2000, 4000, "downloading") &&
        cb_download_update("/tmp/cb-dl-f.bin", 4000, 4000, "completed")) pass++;
    else printf("FAIL: download update\n");
    cb_state_init(dir);
    total++;
    char st[24];
    long long rec = 0, tot = 0;
    if (cb_download_count() == 1 && cb_download_at(0, u, sizeof(u), t, sizeof(t), buf, sizeof(buf), st, sizeof(st), &rec, &tot) &&
        strcmp(st, "completed") == 0 && rec == 4000 && tot == 4000 && strcmp(t, "f.bin") == 0 &&
        strcmp(buf, "/tmp/cb-dl-f.bin") == 0) pass++;
    else printf("FAIL: download persisted -> %s %lld/%lld\n", st, rec, tot);
    total++;
    if (cb_download_add("https://example.com/g.bin", "g.bin", "/tmp/cb-dl-g.bin", 0) == 1 &&
        cb_downloads_clear_finished() && cb_download_count() == 1) pass++;
    else printf("FAIL: downloads clear finished\n");
    total++;
    if (cb_download_remove("/tmp/cb-dl-g.bin") && cb_download_count() == 0) pass++;
    else printf("FAIL: download remove\n");

    char path[1200];
    snprintf(path, sizeof(path), "%s/bookmarks.json", dir); remove(path);
    snprintf(path, sizeof(path), "%s/zoom.json", dir); remove(path);
    snprintf(path, sizeof(path), "%s/settings.json", dir); remove(path);
    snprintf(path, sizeof(path), "%s/history.json", dir); remove(path);
    snprintf(path, sizeof(path), "%s/session.json", dir); remove(path);
    snprintf(path, sizeof(path), "%s/downloads.json", dir); remove(path);
    rmdir(dir);

    printf("cbrowser selftest: %d/%d checks\n", pass, total);
    if (pass == total) {
        printf("SELFTEST PASS %d/%d\n", pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d\n", pass, total);
    return 1;
}

/* Normalizer handed to the native engine: it calls back into this C+ logic
 * whenever the user submits the address bar. */
static int cb_bridge_normalize(const char *input, char *out, size_t cap) {
    return cb_normalize_url(input, out, cap);
}

static void cb_run_engine(const char *const *urls, int count, const CBOptions *opts) {
    cb_engine_set_normalizer(cb_bridge_normalize);
    char err[512];
    err[0] = '\0';
    if (cb_engine_run_ex("CBrowser", urls, count, cb_start_page_html(), opts, err, (int)sizeof err) != 0) {
        fprintf(stderr, "cbrowser: %s\n", err[0] ? err : "native engine failed to start");
    }
}

void cb_run(const char *const *urls, int count, const char *start_page_html) {
    (void)start_page_html;
    CBOptions opts;
    memset(&opts, 0, sizeof(opts));
    cb_run_engine(urls, count, &opts);
}

static int cb_render(const char *input, int timeout_ms) {
    char url[2048];
    if (!cb_normalize_url(input, url, sizeof(url))) {
        fprintf(stderr, "render: cannot normalize '%s'\n", input);
        return 1;
    }
    char out[1 << 20];
    out[0] = '\0';
    char err[512];
    err[0] = '\0';
    int rc = cb_engine_fetch(url, out, (int)(1u << 20), timeout_ms, err, (int)sizeof err);
    if (rc != 0) {
        fprintf(stderr, "render: %s\n", err[0] ? err : "failed");
        return 1;
    }
    fputs(out, stdout);
    if (out[0] != '\0' && out[strlen(out) - 1] != '\n') putchar('\n');
    return 0;
}

static int cb_dump_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f == nullptr) {
        printf("{}\n");
        return 0;
    }
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) fwrite(buf, 1, n, stdout);
    fclose(f);
    return 0;
}

static void cb_print_help(void) {
    printf("usage: cbrowser [options] [url ...]   open the browser (one tab per url)\n");
    printf("  Navigation\n");
    printf("    --private / --incognito     open a private window (ephemeral, no history/session)\n");
    printf("    --no-restore                do not restore the previous session\n");
    printf("    --show-history|--show-settings|--show-downloads  open with that panel visible\n");
    printf("    --snapshot <png> [--snapshot-panel main|find|history|settings|downloads]  render offscreen\n");
    printf("  Headless checks\n");
    printf("    --render <q> [--timeout ms] load in headless WebKit and print title + text\n");
    printf("    --engine-check              report whether WKWebView is available\n");
    printf("    --engine-autotest <url> [--autotest-tls <url>]  drive the real window end to end\n");
    printf("    --engine-autotest-restore   launch, restore the saved session and report the tabs\n");
    printf("    --selftest                  core URL/store checks (bookmarks, zoom, settings, history, session, downloads)\n");
    printf("  Address bar / pages\n");
    printf("    --normalize <q>             print the normalized URL\n");
    printf("    --dump-startpage            print the embedded start page HTML\n");
    printf("  Stores (all honour --state-dir <dir>)\n");
    printf("    --bookmark-add <url> [title]   --bookmark-remove <url>   --bookmark-toggle <url> [title]\n");
    printf("    --list-bookmarks            print bookmarks (title<TAB>url)\n");
    printf("    --dump-bookmarks            print bookmarks.json\n");
    printf("    --zoom-get <url>            --zoom-set <url> <percent>\n");
    printf("    --settings-get <key>        --settings-set <key> <value>  --dump-settings\n");
    printf("    --history-add <url> [title] --list-history [limit]  --search-history <q>\n");
    printf("    --history-remove <url>      --clear-history\n");
    printf("    --session-save <url> ...    --session-dump   --session-clear\n");
    printf("    --downloads-list            --downloads-clear\n");
    printf("    --version\n");
}

int main(int argc, char **argv) {
    const char *state_dir = nullptr;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--state-dir") == 0 && i + 1 < argc) {
            state_dir = argv[i + 1];
        }
    }
    cb_state_init(state_dir);

    char **args = argv;
    vector<const char *, arena> open_urls;
    int timeout_ms = 10000;
    CBOptions opts;
    memset(&opts, 0, sizeof(opts));
    const char *autotest_url = nullptr;
    const char *autotest_tls = nullptr;
    int autotest = 0;
    int autotest_restore = 0;
    int hold_ms = 0;
    const char *snapshot_path = nullptr;
    const char *snapshot_panel = nullptr;
    const char *snapshot_download = nullptr;

    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--state-dir") == 0 && i + 1 < argc) {
            i++;
            continue;
        } else if (strcmp(args[i], "--selftest") == 0) {
            return cb_selftest();
        } else if (strcmp(args[i], "--version") == 0) {
            printf("cbrowser %s (C+ / AppKit + WKWebView)\n", CB_VERSION);
            return 0;
        } else if (strcmp(args[i], "--engine-check") == 0) {
            int ok = cb_engine_available();
            printf("webkit: %s\n", ok ? "available" : "unavailable");
            return ok ? 0 : 1;
        } else if (strcmp(args[i], "--dump-startpage") == 0) {
            const char *html = cb_start_page_html();
            fputs(html, stdout);
            fputc('\n', stdout);
            return 0;
        } else if (strcmp(args[i], "--normalize") == 0 && i + 1 < argc) {
            char out[1024];
            if (cb_normalize_url(args[i + 1], out, sizeof(out))) {
                printf("%s\n", out);
                return 0;
            }
            return 1;
        } else if (strcmp(args[i], "--render") == 0 && i + 1 < argc) {
            return cb_render(args[i + 1], timeout_ms);
        } else if (strcmp(args[i], "--timeout") == 0 && i + 1 < argc) {
            timeout_ms = atoi(args[i + 1]);
            i++;
        } else if (strcmp(args[i], "--private") == 0 || strcmp(args[i], "--incognito") == 0) {
            opts.flags |= CB_RUN_PRIVATE;
        } else if (strcmp(args[i], "--no-restore") == 0) {
            opts.flags |= CB_RUN_NO_RESTORE;
        } else if (strcmp(args[i], "--show-history") == 0) {
            opts.panel = CB_PANEL_HISTORY;
        } else if (strcmp(args[i], "--show-settings") == 0) {
            opts.panel = CB_PANEL_SETTINGS;
        } else if (strcmp(args[i], "--show-downloads") == 0) {
            opts.panel = CB_PANEL_DOWNLOADS;
        } else if (strcmp(args[i], "--engine-autotest") == 0 && i + 1 < argc) {
            autotest = 1;
            autotest_url = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--engine-autotest-restore") == 0) {
            autotest_restore = 1;
        } else if (strcmp(args[i], "--autotest-tls") == 0 && i + 1 < argc) {
            autotest_tls = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--hold-ms") == 0 && i + 1 < argc) {
            hold_ms = atoi(args[i + 1]);
            i++;
        } else if (strcmp(args[i], "--snapshot") == 0 && i + 1 < argc) {
            snapshot_path = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--snapshot-panel") == 0 && i + 1 < argc) {
            snapshot_panel = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--snapshot-download") == 0 && i + 1 < argc) {
            snapshot_download = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--bookmark-add") == 0 && i + 1 < argc) {
            const char *url = args[i + 1];
            const char *title = (i + 2 < argc && args[i + 2][0] != '-') ? args[i + 2] : url;
            int ok = cb_bookmarks_add(url, title);
            printf("%s\n", ok ? "added" : "failed");
            if (i + 2 < argc && args[i + 2][0] != '-') i++;
            return ok ? 0 : 1;
        } else if (strcmp(args[i], "--bookmark-remove") == 0 && i + 1 < argc) {
            int ok = cb_bookmarks_remove(args[i + 1]);
            printf("%s\n", ok ? "removed" : "missing");
            return ok ? 0 : 1;
        } else if (strcmp(args[i], "--bookmark-toggle") == 0 && i + 1 < argc) {
            const char *url = args[i + 1];
            const char *title = (i + 2 < argc && args[i + 2][0] != '-') ? args[i + 2] : url;
            int r = cb_bookmarks_toggle(url, title);
            printf("%s\n", r == 1 ? "added" : (r == 0 ? "removed" : "failed"));
            if (i + 2 < argc && args[i + 2][0] != '-') i++;
            return r < 0 ? 1 : 0;
        } else if (strcmp(args[i], "--list-bookmarks") == 0) {
            int n = cb_bookmarks_count();
            for (int k = 0; k < n; k++) {
                char u[2048];
                char t[256];
                cb_bookmark_at(k, u, sizeof(u), t, sizeof(t));
                printf("%s\t%s\n", t, u);
            }
            return 0;
        } else if (strcmp(args[i], "--dump-bookmarks") == 0) {
            return cb_dump_file(g_paths.bookmark_file());
        } else if (strcmp(args[i], "--zoom-get") == 0 && i + 1 < argc) {
            printf("%d\n", cb_zoom_get(args[i + 1]));
            return 0;
        } else if (strcmp(args[i], "--zoom-set") == 0 && i + 2 < argc) {
            printf("%d\n", cb_zoom_set(args[i + 1], atoi(args[i + 2])));
            return 0;
        } else if (strcmp(args[i], "--settings-get") == 0 && i + 1 < argc) {
            char out[1024];
            out[0] = '\0';
            if (cb_setting_get(args[i + 1], out, sizeof(out))) {
                printf("%s\n", out);
                return 0;
            }
            return 1;
        } else if (strcmp(args[i], "--settings-set") == 0 && i + 2 < argc) {
            int ok = cb_setting_set(args[i + 1], args[i + 2]);
            printf("%s\n", ok ? "set" : "failed");
            return ok ? 0 : 1;
        } else if (strcmp(args[i], "--dump-settings") == 0) {
            return cb_dump_file(g_paths.settings_file());
        } else if (strcmp(args[i], "--history-add") == 0 && i + 1 < argc) {
            const char *url = args[i + 1];
            const char *title = (i + 2 < argc && args[i + 2][0] != '-') ? args[i + 2] : url;
            int ok = cb_history_add(url, title);
            printf("%s\n", ok ? "added" : "failed");
            if (i + 2 < argc && args[i + 2][0] != '-') i++;
            return ok ? 0 : 1;
        } else if (strcmp(args[i], "--history-remove") == 0 && i + 1 < argc) {
            int ok = cb_history_remove(args[i + 1]);
            printf("%s\n", ok ? "removed" : "missing");
            return ok ? 0 : 1;
        } else if (strcmp(args[i], "--list-history") == 0) {
            int limit = cb_history_count();
            if (i + 1 < argc && args[i + 1][0] >= '0' && args[i + 1][0] <= '9') {
                limit = atoi(args[i + 1]);
                if (limit > cb_history_count()) limit = cb_history_count();
            }
            for (int k = 0; k < limit; k++) {
                char u[2048];
                char t[256];
                cb_history_at(k, u, sizeof(u), t, sizeof(t), nullptr);
                printf("%s\t%s\n", t, u);
            }
            return 0;
        } else if (strcmp(args[i], "--search-history") == 0 && i + 1 < argc) {
            for (int k = 0; ; k++) {
                int idx = cb_history_search(args[i + 1], k);
                if (idx < 0) break;
                char u[2048];
                char t[256];
                cb_history_at(idx, u, sizeof(u), t, sizeof(t), nullptr);
                printf("%s\t%s\n", t, u);
            }
            return 0;
        } else if (strcmp(args[i], "--clear-history") == 0) {
            cb_history_clear();
            printf("cleared\n");
            return 0;
        } else if (strcmp(args[i], "--session-save") == 0) {
            const char *tabs[32];
            int n = 0;
            while (i + 1 < argc && args[i + 1][0] != '-') {
                if (n < 32) tabs[n++] = args[i + 1];
                i++;
            }
            printf("%d\n", cb_session_save(tabs, n, 0));
            return 0;
        } else if (strcmp(args[i], "--session-dump") == 0) {
            char buf[65536];
            int active = 0;
            int n = cb_session_load(buf, sizeof(buf), &active);
            printf("active=%d\n", active);
            const char *p = buf;
            for (int k = 0; k < n; k++) {
                const char *nl = strchr(p, '\n');
                if (nl == nullptr) {
                    if (p[0] != '\0') printf("%s\n", p);
                    break;
                }
                size_t len = (size_t)(nl - p);
                if (len > 0 && len < 2048) {
                    char url[2048];
                    memcpy(url, p, len);
                    url[len] = '\0';
                    printf("%s\n", url);
                }
                p = nl + 1;
            }
            return 0;
        } else if (strcmp(args[i], "--session-clear") == 0) {
            cb_session_clear();
            printf("cleared\n");
            return 0;
        } else if (strcmp(args[i], "--downloads-list") == 0) {
            int n = cb_download_count();
            for (int k = 0; k < n; k++) {
                char u[2048], fn[256], p[1024], st[24];
                long long rec = 0, tot = 0;
                cb_download_at(k, u, sizeof(u), fn, sizeof(fn), p, sizeof(p), st, sizeof(st), &rec, &tot);
                printf("%s\t%s\t%lld\t%lld\t%s\t%s\n", st, fn, rec, tot, p, u);
            }
            return 0;
        } else if (strcmp(args[i], "--downloads-clear") == 0) {
            if (cb_downloads_clear_finished()) printf("cleared\n");
            return 0;
        } else if (strcmp(args[i], "--help") == 0 || strcmp(args[i], "-h") == 0) {
            cb_print_help();
            return 0;
        } else if (args[i][0] != '-') {
            if ((int)open_urls.len() < 32) open_urls.push(args[i]);
        }
    }

    if (snapshot_path != nullptr) {
        char su[2048];
        su[0] = '\0';
        if (open_urls.len() > 0) {
            const char *u = open_urls.at(0u);
            if (!cb_normalize_url(u, su, sizeof(su))) su[0] = '\0';
        }
        char serr[512];
        serr[0] = '\0';
        int srt = cb_engine_snapshot(su[0] ? su : nullptr, snapshot_panel, snapshot_download, snapshot_path, serr, (int)sizeof(serr));
        if (srt != 0) {
            fprintf(stderr, "snapshot: %s\n", serr[0] ? serr : "failed");
            return 1;
        }
        return 0;
    }

    if (autotest || autotest_restore) {
        char res[65536];
        char err[512];
        res[0] = '\0';
        err[0] = '\0';
        int rc = cb_engine_autotest(autotest_url, autotest_tls, autotest_restore, hold_ms, res, (int)sizeof(res), err, (int)sizeof(err));
        if (res[0] != '\0') fputs(res, stdout);
        if (rc != 0 && err[0] != '\0') fprintf(stderr, "autotest: %s\n", err);
        return rc;
    }

    char normalized[32][2048];
    const char *go[32];
    int n = 0;
    if (open_urls.len() > 0) {
        for (int i = 0; i < (int)open_urls.len(); i++) {
            const char *u = open_urls.at((size_t)i);
            if (cb_normalize_url(u, normalized[i], sizeof(normalized[i]))) go[n++] = normalized[i];
        }
    }
    cb_run_engine(n > 0 ? go : nullptr, n, &opts);
    return 0;
}
