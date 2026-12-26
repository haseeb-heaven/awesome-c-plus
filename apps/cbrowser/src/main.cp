/* cbrowser — a native macOS browser (AppKit + WKWebView) whose CLI, URL
 * normalization, start page and persisted stores (bookmarks, per-site zoom,
 * settings, history, session and downloads ledger) are Modern C+.
 *
 * C+ owns: argument parsing, the address-bar normalizer, the embedded start
 * page, all JSON stores and the headless `--render` command. bridge.m owns
 * only the Apple framework calls: windows, toolbar, tabs, find bar, dialogs,
 * downloads, WKWebView instances and WebKit rendering.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include "cplus/cplus.h"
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

const char *cb_start_page_html(void) {
    size_t n = strlen(START_PAGE_HEAD) + strlen(START_PAGE_LINKS) + 1;
    char *out = (char *)malloc(n);
    if (out == nullptr) return START_PAGE_HEAD;
    strcpy(out, START_PAGE_HEAD);
    strcat(out, START_PAGE_LINKS);
    return out;
}

/* ------------------------------------------------------ URL normalization */

static int cb_has_scheme(const char *s) {
    static const char *schemes[] = {"http://", "https://", "file://", "about:", "data:", "view-source:", "javascript:", "cbrowser-cert:", nullptr};
    for (int i = 0; schemes[i] != nullptr; i++) {
        size_t n = strlen(schemes[i]);
        if (strncmp(s, schemes[i], n) == 0) return 1;
    }
    return 0;
}

static int cb_url_encode_spaces(const char *in, char *out, size_t cap) {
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

static int cb_is_local_host(const char *s) {
    if (strncmp(s, "localhost", 9) == 0 && (s[9] == '\0' || s[9] == ':' || s[9] == '/')) return 1;
    if (strncmp(s, "127.0.0.1", 9) == 0 && (s[9] == '\0' || s[9] == ':' || s[9] == '/')) return 1;
    if (strncmp(s, "[::1]", 5) == 0 && (s[5] == '\0' || s[5] == ':' || s[5] == '/')) return 1;
    if (strncmp(s, "0.0.0.0", 7) == 0 && (s[7] == '\0' || s[7] == ':' || s[7] == '/')) return 1;
    return 0;
}

/* Search engine query prefix from settings.json (default DuckDuckGo). */
static const char *cb_search_prefix(void) {
    char eng[32];
    eng[0] = '\0';
    if (cb_setting_get("search_engine", eng, sizeof(eng))) {
        if (strcmp(eng, "google") == 0) return "https://www.google.com/search?q=";
        if (strcmp(eng, "bing") == 0) return "https://www.bing.com/search?q=";
        if (strcmp(eng, "brave") == 0) return "https://search.brave.com/search?q=";
        if (strcmp(eng, "startpage") == 0) return "https://www.startpage.com/sp/search?query=";
    }
    return "https://duckduckgo.com/?q=";
}

/* Normalize a user-typed address bar entry to a loadable URL string. */
int cb_normalize_url(const char *input, char *out, size_t cap) {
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
    if (cb_has_scheme(trimmed)) {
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
        snprintf(out, cap, "%s%s", cb_is_local_host(trimmed) ? "http://" : "https://", trimmed);
        return 1;
    }
    if (trimmed[0] == '/' || trimmed[0] == '.') {
        snprintf(out, cap, "file://%s", trimmed);
        return 1;
    }
    char enc[2048];
    if (!cb_url_encode_spaces(trimmed, enc, sizeof(enc))) return 0;
    snprintf(out, cap, "%s%s", cb_search_prefix(), enc);
    return 1;
}

/* ----------------------------------------------------- persisted JSON state */

static char g_state_dir[1024] = "";
static char g_bookmark_path[1200] = "";
static char g_zoom_path[1200] = "";
static char g_settings_path[1200] = "";
static char g_history_path[1200] = "";
static char g_session_path[1200] = "";
static char g_downloads_path[1200] = "";

const char *cb_state_dir(void) { return g_state_dir; }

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

void cb_state_init(const char *dir) {
    g_state_dir[0] = '\0';
    if (dir != nullptr && dir[0] != '\0') {
        snprintf(g_state_dir, sizeof(g_state_dir), "%s", dir);
    } else {
        const char *env = getenv("CBROWSER_STATE_DIR");
        if (env != nullptr && env[0] != '\0') {
            snprintf(g_state_dir, sizeof(g_state_dir), "%s", env);
        } else {
            const char *home = getenv("HOME");
            if (home == nullptr) home = ".";
            snprintf(g_state_dir, sizeof(g_state_dir), "%s/Library/Application Support/CBrowser", home);
        }
    }
    cb_mkdir_p(g_state_dir);
    snprintf(g_bookmark_path, sizeof(g_bookmark_path), "%s/bookmarks.json", g_state_dir);
    snprintf(g_zoom_path, sizeof(g_zoom_path), "%s/zoom.json", g_state_dir);
    snprintf(g_settings_path, sizeof(g_settings_path), "%s/settings.json", g_state_dir);
    snprintf(g_history_path, sizeof(g_history_path), "%s/history.json", g_state_dir);
    snprintf(g_session_path, sizeof(g_session_path), "%s/session.json", g_state_dir);
    snprintf(g_downloads_path, sizeof(g_downloads_path), "%s/downloads.json", g_state_dir);
}

static char *cb_read_text_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (f == nullptr) return nullptr;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0 || sz > (8 << 20)) sz = 0;
    rewind(f);
    size_t alloc = (size_t)sz + 1;
    char *buf = (char *)malloc(alloc);
    size_t got = 0;
    if (buf != nullptr) {
        got = fread(buf, 1, (size_t)sz, f);
        buf[got] = '\0';
    }
    fclose(f);
    if (buf == nullptr) return nullptr;
    if (out_len != nullptr) *out_len = got;
    return buf;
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

/* ---------------------------------------------------------------- bookmarks */

static int g_bookmarks_loaded = 0;
static int g_bookmark_count = 0;
static char g_bookmark_urls[CB_MAX_BOOKMARKS][2048];
static char g_bookmark_titles[CB_MAX_BOOKMARKS][256];

static void cb_save_bookmarks(void) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_bookmark_path, tmp, sizeof(tmp));
    if (f == nullptr) return;
    fputs("{\n  \"bookmarks\": [\n", f);
    for (int i = 0; i < g_bookmark_count; i++) {
        char esc_title[1024];
        char esc_url[8192];
        size_t w = 0;
        esc_title[0] = '\0';
        cb_append_escaped(esc_title, sizeof(esc_title), &w, g_bookmark_titles[i]);
        w = 0;
        esc_url[0] = '\0';
        cb_append_escaped(esc_url, sizeof(esc_url), &w, g_bookmark_urls[i]);
        fprintf(f, "    {\"title\": \"%s\", \"url\": \"%s\"}%s\n", esc_title, esc_url,
                i + 1 < g_bookmark_count ? "," : "");
    }
    fputs("  ]\n}\n", f);
    cb_commit_tmp(f, tmp, g_bookmark_path);
}

static void cb_ensure_bookmarks(void) {
    if (g_bookmarks_loaded) return;
    g_bookmarks_loaded = 1;
    g_bookmark_count = 0;
    size_t len = 0;
    char *buf = cb_read_text_file(g_bookmark_path, &len);
    if (buf == nullptr) return;
    const char *p = buf;
    while (g_bookmark_count < CB_MAX_BOOKMARKS) {
        char title[256];
        char url[2048];
        const char *after_title = nullptr;
        if (!cb_json_read_key(p, "title", title, sizeof(title), &after_title)) break;
        const char *after_url = nullptr;
        if (!cb_json_read_key(after_title, "url", url, sizeof(url), &after_url)) break;
        if (url[0] != '\0') {
            snprintf(g_bookmark_titles[g_bookmark_count], sizeof(g_bookmark_titles[0]), "%s", title[0] ? title : url);
            snprintf(g_bookmark_urls[g_bookmark_count], sizeof(g_bookmark_urls[0]), "%s", url);
            g_bookmark_count++;
        }
        p = after_url;
    }
    free(buf);
}

int cb_bookmarks_count(void) {
    cb_ensure_bookmarks();
    return g_bookmark_count;
}

int cb_bookmark_at(int index, char *url, size_t urlcap, char *title, size_t titlecap) {
    cb_ensure_bookmarks();
    if (index < 0 || index >= g_bookmark_count) return 0;
    if (url != nullptr && urlcap > 0) snprintf(url, urlcap, "%s", g_bookmark_urls[index]);
    if (title != nullptr && titlecap > 0) snprintf(title, titlecap, "%s", g_bookmark_titles[index]);
    return 1;
}

int cb_bookmark_contains(const char *url) {
    cb_ensure_bookmarks();
    if (url == nullptr) return 0;
    for (int i = 0; i < g_bookmark_count; i++) {
        if (strcmp(g_bookmark_urls[i], url) == 0) return 1;
    }
    return 0;
}

int cb_bookmarks_add(const char *url, const char *title) {
    cb_ensure_bookmarks();
    if (url == nullptr || url[0] == '\0') return 0;
    const char *safe_title = (title != nullptr && title[0] != '\0') ? title : url;
    for (int i = 0; i < g_bookmark_count; i++) {
        if (strcmp(g_bookmark_urls[i], url) == 0) {
            snprintf(g_bookmark_titles[i], sizeof(g_bookmark_titles[0]), "%s", safe_title);
            cb_save_bookmarks();
            return 1;
        }
    }
    if (g_bookmark_count >= CB_MAX_BOOKMARKS) return 0;
    snprintf(g_bookmark_titles[g_bookmark_count], sizeof(g_bookmark_titles[0]), "%s", safe_title);
    snprintf(g_bookmark_urls[g_bookmark_count], sizeof(g_bookmark_urls[0]), "%s", url);
    g_bookmark_count++;
    cb_save_bookmarks();
    return 1;
}

int cb_bookmarks_remove(const char *url) {
    cb_ensure_bookmarks();
    if (url == nullptr) return 0;
    for (int i = 0; i < g_bookmark_count; i++) {
        if (strcmp(g_bookmark_urls[i], url) == 0) {
            for (int j = i; j + 1 < g_bookmark_count; j++) {
                snprintf(g_bookmark_titles[j], sizeof(g_bookmark_titles[0]), "%s", g_bookmark_titles[j + 1]);
                snprintf(g_bookmark_urls[j], sizeof(g_bookmark_urls[0]), "%s", g_bookmark_urls[j + 1]);
            }
            g_bookmark_count--;
            cb_save_bookmarks();
            return 1;
        }
    }
    return 0;
}

int cb_bookmarks_toggle(const char *url, const char *title) {
    cb_ensure_bookmarks();
    if (url == nullptr || url[0] == '\0') return -1;
    if (cb_bookmark_contains(url)) {
        cb_bookmarks_remove(url);
        return 0;
    }
    cb_bookmarks_add(url, title);
    return 1;
}

/* ---------------------------------------------------------- per-site zoom */

static int g_zoom_loaded = 0;
static int g_zoom_count = 0;
static char g_zoom_sites[CB_MAX_ZOOMS][256];
static int g_zoom_percents[CB_MAX_ZOOMS];

static void cb_save_zoom(void) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_zoom_path, tmp, sizeof(tmp));
    if (f == nullptr) return;
    fputs("{\n  \"zoom\": [\n", f);
    for (int i = 0; i < g_zoom_count; i++) {
        char esc_site[1024];
        size_t w = 0;
        esc_site[0] = '\0';
        cb_append_escaped(esc_site, sizeof(esc_site), &w, g_zoom_sites[i]);
        fprintf(f, "    {\"site\": \"%s\", \"percent\": %d}%s\n", esc_site, g_zoom_percents[i],
                i + 1 < g_zoom_count ? "," : "");
    }
    fputs("  ]\n}\n", f);
    cb_commit_tmp(f, tmp, g_zoom_path);
}

static void cb_ensure_zoom(void) {
    if (g_zoom_loaded) return;
    g_zoom_loaded = 1;
    g_zoom_count = 0;
    size_t len = 0;
    char *buf = cb_read_text_file(g_zoom_path, &len);
    if (buf == nullptr) return;
    const char *p = buf;
    while (g_zoom_count < CB_MAX_ZOOMS) {
        char site[256];
        char pct[16];
        const char *after_site = nullptr;
        if (!cb_json_read_key(p, "site", site, sizeof(site), &after_site)) break;
        const char *after_pct = nullptr;
        if (!cb_json_read_key(after_site, "percent", pct, sizeof(pct), &after_pct)) break;
        int v = atoi(pct);
        if (v < 50) v = 50;
        if (v > 300) v = 300;
        snprintf(g_zoom_sites[g_zoom_count], sizeof(g_zoom_sites[0]), "%s", site);
        g_zoom_percents[g_zoom_count] = v;
        g_zoom_count++;
        p = after_pct;
    }
    free(buf);
}

int cb_zoom_site(const char *url, char *out, size_t cap) {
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

int cb_zoom_get(const char *url) {
    cb_ensure_zoom();
    char site[256];
    if (!cb_zoom_site(url, site, sizeof(site))) return 100;
    for (int i = 0; i < g_zoom_count; i++) {
        if (strcmp(g_zoom_sites[i], site) == 0) return g_zoom_percents[i];
    }
    return 100;
}

int cb_zoom_set(const char *url, int percent) {
    cb_ensure_zoom();
    if (percent < 50) percent = 50;
    if (percent > 300) percent = 300;
    char site[256];
    if (!cb_zoom_site(url, site, sizeof(site))) return percent;
    for (int i = 0; i < g_zoom_count; i++) {
        if (strcmp(g_zoom_sites[i], site) == 0) {
            g_zoom_percents[i] = percent;
            cb_save_zoom();
            return percent;
        }
    }
    if (g_zoom_count < CB_MAX_ZOOMS) {
        snprintf(g_zoom_sites[g_zoom_count], sizeof(g_zoom_sites[0]), "%s", site);
        g_zoom_percents[g_zoom_count] = percent;
        g_zoom_count++;
    }
    cb_save_zoom();
    return percent;
}

/* ---------------------------------------------------------------- settings */

static int g_settings_loaded = 0;
static int g_settings_count = 0;
static char g_setting_keys[CB_MAX_SETTINGS][64];
static char g_setting_vals[CB_MAX_SETTINGS][1024];

static void cb_save_settings(void) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_settings_path, tmp, sizeof(tmp));
    if (f == nullptr) return;
    fputs("{\n  \"settings\": [\n", f);
    for (int i = 0; i < g_settings_count; i++) {
        char esc_k[256];
        char esc_v[4096];
        size_t w = 0;
        esc_k[0] = '\0';
        cb_append_escaped(esc_k, sizeof(esc_k), &w, g_setting_keys[i]);
        w = 0;
        esc_v[0] = '\0';
        cb_append_escaped(esc_v, sizeof(esc_v), &w, g_setting_vals[i]);
        fprintf(f, "    {\"key\": \"%s\", \"value\": \"%s\"}%s\n", esc_k, esc_v,
                i + 1 < g_settings_count ? "," : "");
    }
    fputs("  ]\n}\n", f);
    cb_commit_tmp(f, tmp, g_settings_path);
}

static void cb_ensure_settings(void) {
    if (g_settings_loaded) return;
    g_settings_loaded = 1;
    g_settings_count = 0;
    size_t len = 0;
    char *buf = cb_read_text_file(g_settings_path, &len);
    if (buf == nullptr) return;
    const char *p = buf;
    while (g_settings_count < CB_MAX_SETTINGS) {
        char key[64];
        char val[1024];
        const char *after_key = nullptr;
        if (!cb_json_read_key(p, "key", key, sizeof(key), &after_key)) break;
        const char *after_val = nullptr;
        if (!cb_json_read_key(after_key, "value", val, sizeof(val), &after_val)) break;
        if (key[0] != '\0') {
            snprintf(g_setting_keys[g_settings_count], sizeof(g_setting_keys[0]), "%s", key);
            snprintf(g_setting_vals[g_settings_count], sizeof(g_setting_vals[0]), "%s", val);
            g_settings_count++;
        }
        p = after_val;
    }
    free(buf);
}

int cb_setting_get(const char *key, char *out, size_t cap) {
    cb_ensure_settings();
    if (key == nullptr) return 0;
    if (out != nullptr && cap > 0) out[0] = '\0';
    for (int i = 0; i < g_settings_count; i++) {
        if (strcmp(g_setting_keys[i], key) == 0) {
            if (out != nullptr && cap > 0) snprintf(out, cap, "%s", g_setting_vals[i]);
            return 1;
        }
    }
    return 0;
}

int cb_setting_set(const char *key, const char *value) {
    cb_ensure_settings();
    if (key == nullptr || key[0] == '\0') return 0;
    const char *val = value != nullptr ? value : "";
    for (int i = 0; i < g_settings_count; i++) {
        if (strcmp(g_setting_keys[i], key) == 0) {
            snprintf(g_setting_vals[i], sizeof(g_setting_vals[0]), "%s", val);
            cb_save_settings();
            return 1;
        }
    }
    if (g_settings_count >= CB_MAX_SETTINGS) return 0;
    snprintf(g_setting_keys[g_settings_count], sizeof(g_setting_keys[0]), "%s", key);
    snprintf(g_setting_vals[g_settings_count], sizeof(g_setting_vals[0]), "%s", val);
    g_settings_count++;
    cb_save_settings();
    return 1;
}

int cb_setting_int(const char *key, int fallback) {
    char v[32];
    if (!cb_setting_get(key, v, sizeof(v))) return fallback;
    if (v[0] == '\0') return fallback;
    return atoi(v);
}

/* ----------------------------------------------------------------- history */

static int g_history_loaded = 0;
static int g_history_count = 0;
static char g_history_urls[CB_MAX_HISTORY][2048];
static char g_history_titles[CB_MAX_HISTORY][256];
static long long g_history_visited[CB_MAX_HISTORY];

static void cb_save_history(void) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_history_path, tmp, sizeof(tmp));
    if (f == nullptr) return;
    fputs("{\n  \"history\": [\n", f);
    for (int i = 0; i < g_history_count; i++) {
        char esc_t[1024];
        char esc_u[8192];
        size_t w = 0;
        esc_t[0] = '\0';
        cb_append_escaped(esc_t, sizeof(esc_t), &w, g_history_titles[i]);
        w = 0;
        esc_u[0] = '\0';
        cb_append_escaped(esc_u, sizeof(esc_u), &w, g_history_urls[i]);
        fprintf(f, "    {\"url\": \"%s\", \"title\": \"%s\", \"visited\": %lld}%s\n", esc_u, esc_t,
                g_history_visited[i], i + 1 < g_history_count ? "," : "");
    }
    fputs("  ]\n}\n", f);
    cb_commit_tmp(f, tmp, g_history_path);
}

static void cb_ensure_history(void) {
    if (g_history_loaded) return;
    g_history_loaded = 1;
    g_history_count = 0;
    size_t len = 0;
    char *buf = cb_read_text_file(g_history_path, &len);
    if (buf == nullptr) return;
    const char *p = buf;
    while (g_history_count < CB_MAX_HISTORY) {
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
            snprintf(g_history_urls[g_history_count], sizeof(g_history_urls[0]), "%s", url);
            snprintf(g_history_titles[g_history_count], sizeof(g_history_titles[0]), "%s", title[0] ? title : url);
            g_history_visited[g_history_count] = atoll(visited);
            g_history_count++;
        }
        p = after_v;
    }
    free(buf);
}

int cb_history_count(void) {
    cb_ensure_history();
    return g_history_count;
}

int cb_history_at(int index, char *url, size_t urlcap, char *title, size_t titlecap, long long *visited) {
    cb_ensure_history();
    if (index < 0 || index >= g_history_count) return 0;
    if (url != nullptr && urlcap > 0) snprintf(url, urlcap, "%s", g_history_urls[index]);
    if (title != nullptr && titlecap > 0) snprintf(title, titlecap, "%s", g_history_titles[index]);
    if (visited != nullptr) *visited = g_history_visited[index];
    return 1;
}

static int cb_history_index_of(const char *url) {
    if (url == nullptr) return -1;
    for (int i = 0; i < g_history_count; i++) {
        if (strcmp(g_history_urls[i], url) == 0) return i;
    }
    return -1;
}

static int cb_recordable_url(const char *url) {
    if (url == nullptr || url[0] == '\0') return 0;
    return strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0 || strncmp(url, "file://", 7) == 0;
}

int cb_history_add(const char *url, const char *title) {
    cb_ensure_history();
    if (!cb_recordable_url(url)) return 0;
    int existing = cb_history_index_of(url);
    int move = existing >= 0 ? existing : (g_history_count < CB_MAX_HISTORY ? g_history_count : CB_MAX_HISTORY - 1);
    for (int k = 0; k < move; k++) {
        int dst = move - k;
        int src = dst - 1;
        if (dst >= 1 && dst < CB_MAX_HISTORY && src >= 0 && src < CB_MAX_HISTORY) {
            snprintf(g_history_urls[dst], sizeof(g_history_urls[0]), "%s", g_history_urls[src]);
            snprintf(g_history_titles[dst], sizeof(g_history_titles[0]), "%s", g_history_titles[src]);
            g_history_visited[dst] = g_history_visited[src];
        }
    }
    if (existing < 0 && g_history_count < CB_MAX_HISTORY) g_history_count++;
    const char *safe_title = (title != nullptr && title[0] != '\0') ? title : url;
    snprintf(g_history_urls[0], sizeof(g_history_urls[0]), "%s", url);
    snprintf(g_history_titles[0], sizeof(g_history_titles[0]), "%s", safe_title);
    g_history_visited[0] = (long long)time(nullptr);
    cb_save_history();
    return 1;
}

int cb_history_remove(const char *url) {
    cb_ensure_history();
    if (url == nullptr) return 0;
    int removed = 0;
    for (int i = 0; i < g_history_count;) {
        if (strcmp(g_history_urls[i], url) == 0) {
            for (int j = i; j + 1 < g_history_count; j++) {
                snprintf(g_history_urls[j], sizeof(g_history_urls[0]), "%s", g_history_urls[j + 1]);
                snprintf(g_history_titles[j], sizeof(g_history_titles[0]), "%s", g_history_titles[j + 1]);
                g_history_visited[j] = g_history_visited[j + 1];
            }
            g_history_count--;
            removed = 1;
        } else {
            i++;
        }
    }
    if (removed) cb_save_history();
    return removed;
}

int cb_history_clear(void) {
    cb_ensure_history();
    g_history_count = 0;
    cb_save_history();
    return 1;
}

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

/* Index of the nth (0-based) history entry matching query, or -1. */
int cb_history_search(const char *query, int nth) {
    cb_ensure_history();
    int seen = 0;
    for (int i = 0; i < g_history_count; i++) {
        if (cb_contains_nocase(g_history_urls[i], query) || cb_contains_nocase(g_history_titles[i], query)) {
            if (seen == nth) return i;
            seen++;
        }
    }
    return -1;
}

/* ----------------------------------------------------------------- session */

int cb_session_save(const char *const *urls, int count, int active) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_session_path, tmp, sizeof(tmp));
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
    cb_commit_tmp(f, tmp, g_session_path);
    return saved;
}

int cb_session_load(char *out, size_t outcap, int *active) {
    if (active != nullptr) *active = 0;
    if (out == nullptr || outcap == 0) return 0;
    out[0] = '\0';
    size_t len = 0;
    char *buf = cb_read_text_file(g_session_path, &len);
    if (buf == nullptr) return 0;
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
    free(buf);
    return count;
}

int cb_session_clear(void) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_session_path, tmp, sizeof(tmp));
    if (f == nullptr) return 0;
    fputs("{\n  \"active\": 0,\n  \"tabs\": []\n}\n", f);
    cb_commit_tmp(f, tmp, g_session_path);
    return 1;
}

/* --------------------------------------------------------------- downloads */

static int g_downloads_loaded = 0;
static int g_download_count = 0;
static char g_dl_ids[CB_MAX_DOWNLOADS][48];
static char g_dl_urls[CB_MAX_DOWNLOADS][2048];
static char g_dl_names[CB_MAX_DOWNLOADS][256];
static char g_dl_paths[CB_MAX_DOWNLOADS][1024];
static char g_dl_states[CB_MAX_DOWNLOADS][24];
static long long g_dl_received[CB_MAX_DOWNLOADS];
static long long g_dl_total[CB_MAX_DOWNLOADS];
static long long g_dl_started[CB_MAX_DOWNLOADS];

static void cb_save_downloads(void) {
    char tmp[1300];
    FILE *f = cb_open_tmp(g_downloads_path, tmp, sizeof(tmp));
    if (f == nullptr) return;
    fputs("{\n  \"downloads\": [\n", f);
    for (int i = 0; i < g_download_count; i++) {
        char esc_id[128];
        char esc_url[8192];
        char esc_name[1024];
        char esc_path[4096];
        char esc_state[128];
        size_t w = 0;
        esc_id[0] = '\0'; cb_append_escaped(esc_id, sizeof(esc_id), &w, g_dl_ids[i]);
        w = 0; esc_url[0] = '\0'; cb_append_escaped(esc_url, sizeof(esc_url), &w, g_dl_urls[i]);
        w = 0; esc_name[0] = '\0'; cb_append_escaped(esc_name, sizeof(esc_name), &w, g_dl_names[i]);
        w = 0; esc_path[0] = '\0'; cb_append_escaped(esc_path, sizeof(esc_path), &w, g_dl_paths[i]);
        w = 0; esc_state[0] = '\0'; cb_append_escaped(esc_state, sizeof(esc_state), &w, g_dl_states[i]);
        fprintf(f, "    {\"id\": \"%s\", \"url\": \"%s\", \"filename\": \"%s\", \"path\": \"%s\", \"state\": \"%s\", \"received\": %lld, \"total\": %lld, \"started\": %lld}%s\n",
                esc_id, esc_url, esc_name, esc_path, esc_state,
                g_dl_received[i], g_dl_total[i], g_dl_started[i],
                i + 1 < g_download_count ? "," : "");
    }
    fputs("  ]\n}\n", f);
    cb_commit_tmp(f, tmp, g_downloads_path);
}

static void cb_ensure_downloads(void) {
    if (g_downloads_loaded) return;
    g_downloads_loaded = 1;
    g_download_count = 0;
    size_t len = 0;
    char *buf = cb_read_text_file(g_downloads_path, &len);
    if (buf == nullptr) return;
    const char *p = buf;
    while (g_download_count < CB_MAX_DOWNLOADS) {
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
        snprintf(g_dl_ids[g_download_count], sizeof(g_dl_ids[0]), "%s", id);
        snprintf(g_dl_urls[g_download_count], sizeof(g_dl_urls[0]), "%s", url);
        snprintf(g_dl_names[g_download_count], sizeof(g_dl_names[0]), "%s", name);
        snprintf(g_dl_paths[g_download_count], sizeof(g_dl_paths[0]), "%s", path);
        snprintf(g_dl_states[g_download_count], sizeof(g_dl_states[0]), "%s", state[0] ? state : "completed");
        g_dl_received[g_download_count] = atoll(rec);
        g_dl_total[g_download_count] = atoll(tot);
        g_dl_started[g_download_count] = atoll(st);
        g_download_count++;
        p = after_started;
    }
    free(buf);
}

static int cb_download_index_of_path(const char *path) {
    if (path == nullptr) return -1;
    for (int i = 0; i < g_download_count; i++) {
        if (strcmp(g_dl_paths[i], path) == 0) return i;
    }
    return -1;
}

int cb_download_add(const char *url, const char *filename, const char *path, long long total) {
    cb_ensure_downloads();
    if (path == nullptr || path[0] == '\0') return -1;
    int idx = cb_download_index_of_path(path);
    if (idx < 0) {
        if (g_download_count >= CB_MAX_DOWNLOADS) {
            cb_downloads_clear_finished();
            if (g_download_count >= CB_MAX_DOWNLOADS) return -1;
        }
        idx = g_download_count++;
        snprintf(g_dl_ids[idx], sizeof(g_dl_ids[0]), "dl-%lld-%d", (long long)time(nullptr), idx);
        snprintf(g_dl_urls[idx], sizeof(g_dl_urls[0]), "%s", url != nullptr ? url : "");
        snprintf(g_dl_names[idx], sizeof(g_dl_names[0]), "%s", filename != nullptr && filename[0] ? filename : "download");
        snprintf(g_dl_paths[idx], sizeof(g_dl_paths[0]), "%s", path);
        snprintf(g_dl_states[idx], sizeof(g_dl_states[0]), "downloading");
        g_dl_received[idx] = 0;
        g_dl_total[idx] = total > 0 ? total : 0;
        g_dl_started[idx] = (long long)time(nullptr);
    } else {
        if (url != nullptr && url[0] != '\0') snprintf(g_dl_urls[idx], sizeof(g_dl_urls[0]), "%s", url);
        if (filename != nullptr && filename[0] != '\0') snprintf(g_dl_names[idx], sizeof(g_dl_names[0]), "%s", filename);
        if (total > 0) g_dl_total[idx] = total;
        snprintf(g_dl_states[idx], sizeof(g_dl_states[0]), "downloading");
        g_dl_received[idx] = 0;
    }
    cb_save_downloads();
    return idx;
}

int cb_download_update(const char *path, long long received, long long total, const char *state) {
    cb_ensure_downloads();
    int idx = cb_download_index_of_path(path);
    if (idx < 0) return 0;
    if (received >= 0) g_dl_received[idx] = received;
    if (total > 0) g_dl_total[idx] = total;
    if (state != nullptr && state[0] != '\0') snprintf(g_dl_states[idx], sizeof(g_dl_states[0]), "%s", state);
    cb_save_downloads();
    return 1;
}

int cb_download_remove(const char *path) {
    cb_ensure_downloads();
    int idx = cb_download_index_of_path(path);
    if (idx < 0) return 0;
    for (int j = idx; j + 1 < g_download_count; j++) {
        snprintf(g_dl_ids[j], sizeof(g_dl_ids[0]), "%s", g_dl_ids[j + 1]);
        snprintf(g_dl_urls[j], sizeof(g_dl_urls[0]), "%s", g_dl_urls[j + 1]);
        snprintf(g_dl_names[j], sizeof(g_dl_names[0]), "%s", g_dl_names[j + 1]);
        snprintf(g_dl_paths[j], sizeof(g_dl_paths[0]), "%s", g_dl_paths[j + 1]);
        snprintf(g_dl_states[j], sizeof(g_dl_states[0]), "%s", g_dl_states[j + 1]);
        g_dl_received[j] = g_dl_received[j + 1];
        g_dl_total[j] = g_dl_total[j + 1];
        g_dl_started[j] = g_dl_started[j + 1];
    }
    g_download_count--;
    cb_save_downloads();
    return 1;
}

int cb_downloads_clear_finished(void) {
    cb_ensure_downloads();
    int kept = 0;
    for (int i = 0; i < g_download_count; i++) {
        if (strcmp(g_dl_states[i], "downloading") == 0) {
            if (kept != i) {
                snprintf(g_dl_ids[kept], sizeof(g_dl_ids[0]), "%s", g_dl_ids[i]);
                snprintf(g_dl_urls[kept], sizeof(g_dl_urls[0]), "%s", g_dl_urls[i]);
                snprintf(g_dl_names[kept], sizeof(g_dl_names[0]), "%s", g_dl_names[i]);
                snprintf(g_dl_paths[kept], sizeof(g_dl_paths[0]), "%s", g_dl_paths[i]);
                snprintf(g_dl_states[kept], sizeof(g_dl_states[0]), "%s", g_dl_states[i]);
                g_dl_received[kept] = g_dl_received[i];
                g_dl_total[kept] = g_dl_total[i];
                g_dl_started[kept] = g_dl_started[i];
            }
            kept++;
        }
    }
    g_download_count = kept;
    cb_save_downloads();
    return 1;
}

int cb_download_count(void) {
    cb_ensure_downloads();
    return g_download_count;
}

int cb_download_at(int index, char *url, size_t urlcap, char *filename, size_t fncap,
                   char *path, size_t pathcap, char *state, size_t statecap,
                   long long *received, long long *total) {
    cb_ensure_downloads();
    if (index < 0 || index >= g_download_count) return 0;
    if (url != nullptr && urlcap > 0) snprintf(url, urlcap, "%s", g_dl_urls[index]);
    if (filename != nullptr && fncap > 0) snprintf(filename, fncap, "%s", g_dl_names[index]);
    if (path != nullptr && pathcap > 0) snprintf(path, pathcap, "%s", g_dl_paths[index]);
    if (state != nullptr && statecap > 0) snprintf(state, statecap, "%s", g_dl_states[index]);
    if (received != nullptr) *received = g_dl_received[index];
    if (total != nullptr) *total = g_dl_total[index];
    return 1;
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
    if (html != START_PAGE_HEAD) free((void *)html);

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
    char *out = (char *)malloc(1u << 20);
    if (out == nullptr) return 1;
    out[0] = '\0';
    char err[512];
    err[0] = '\0';
    int rc = cb_engine_fetch(url, out, (int)(1u << 20), timeout_ms, err, (int)sizeof err);
    if (rc != 0) {
        fprintf(stderr, "render: %s\n", err[0] ? err : "failed");
        free(out);
        return 1;
    }
    fputs(out, stdout);
    if (out[0] != '\0' && out[strlen(out) - 1] != '\n') putchar('\n');
    free(out);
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
    const char *open_urls[32];
    int open_count = 0;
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
            if (html != START_PAGE_HEAD) free((void *)html);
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
            return cb_dump_file(g_bookmark_path);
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
            return cb_dump_file(g_settings_path);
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
            if (open_count < 32) open_urls[open_count++] = args[i];
        }
    }

    if (snapshot_path != nullptr) {
        char su[2048];
        su[0] = '\0';
        if (open_count > 0) {
            if (!cb_normalize_url(open_urls[0], su, sizeof(su))) su[0] = '\0';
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
    if (open_count > 0) {
        for (int i = 0; i < open_count; i++) {
            if (cb_normalize_url(open_urls[i], normalized[i], sizeof(normalized[i]))) go[n++] = normalized[i];
        }
    }
    cb_run_engine(n > 0 ? go : nullptr, n, &opts);
    return 0;
}
