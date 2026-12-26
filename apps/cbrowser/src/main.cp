/* cbrowser — a native macOS browser (AppKit + WKWebView) whose CLI, URL
 * normalization, start page, bookmarks store and per-site zoom store are
 * Modern C+.
 *
 * C+ owns: argument parsing, the address-bar normalizer, the embedded start
 * page, the bookmarks.json / zoom.json stores and the headless `--render`
 * command. bridge.m owns only the Apple framework calls: the NSWindow,
 * toolbar, bookmarks bar, tab pills, find bar, WKWebView instances and WebKit
 * rendering.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#include "cplus/cplus.h"
#include "cbrowser.h"
#include "bridge.h"

#define CB_VERSION "3.0.0"
#define CB_MAX_BOOKMARKS 64
#define CB_MAX_ZOOMS 128

static const char *START_PAGE_HEAD =
    "<!doctype html><html><head><meta charset='utf-8'><title>CBrowser</title>"
    "<style>"
    "html,body{margin:0;height:100%;font-family:-apple-system,BlinkMacSystemFont,'Helvetica Neue',Arial,sans-serif;}"
    "body{background:#fff7f5;color:#2a1414;display:flex;flex-direction:column;align-items:center;justify-content:center;}"
    ".card{max-width:720px;padding:48px 56px;background:#fff;border-radius:18px;box-shadow:0 18px 50px rgba(190,30,35,.16);border:1px solid #ffdcd8;}"
    ".mark{width:64px;height:64px;border-radius:16px;background:linear-gradient(135deg,#ff5a4e,#c81e2b);display:flex;align-items:center;justify-content:center;font-weight:800;font-size:34px;color:#fff;margin-bottom:18px;}"
    "h1{margin:0 0 6px;font-size:34px;letter-spacing:-.5px;}"
    "p.sub{margin:0 0 26px;color:#8a5552;font-size:15px;}"
    ".links{display:grid;grid-template-columns:1fr 1fr;gap:12px;}"
    ".links a{display:block;padding:14px 16px;border-radius:12px;background:#fff0ee;color:#b81f2b;text-decoration:none;font-weight:600;font-size:14px;border:1px solid #ffd9d4;}"
    ".links a:hover{background:#ffe2de;}"
    ".keys{display:grid;grid-template-columns:1fr 1fr;gap:6px 18px;margin-top:24px;font-size:12px;color:#7a4d4a;}"
    ".keys b{color:#b81f2b;}"
    ".hint{margin-top:20px;font-size:12px;color:#a27572;}"
    "</style></head><body><div class='card'>"
    "<div class='mark'>C</div><h1>CBrowser</h1>"
    "<p class='sub'>A native AppKit + WebKit browser written in C+ &middot; tabs, address bar, bookmarks, find and zoom. No Electron, no Chromium.</p>"
    "<div class='links'>";

static const char *START_PAGE_LINKS =
    "<a href='https://github.com/haseeb-heaven/c-plus'>C+ language &rarr;</a>"
    "<a href='https://github.com/haseeb-heaven/awesome-c-plus'>C+ Showcase &rarr;</a>"
    "<a href='https://www.apple.com/safari/'>Safari &rarr;</a>"
    "<a href='https://en.wikipedia.org/wiki/Web_browser'>Browser history &rarr;</a>"
    "</div><div class='keys'>"
    "<div><b>&#8984;L</b> address bar</div><div><b>&#8984;T / &#8984;W</b> new / close tab</div>"
    "<div><b>&#8984;[ / &#8984;]</b> back / forward</div><div><b>&#8984;1..9</b> switch tab</div>"
    "<div><b>&#8984;F</b> find in page</div><div><b>&#8984;+ / &#8984;- / &#8984;0</b> zoom</div>"
    "<div><b>&#8984;D</b> bookmark this page</div><div><b>&#8984;R</b> reload</div>"
    "</div><p class='hint'>Type a URL or search term in the address bar and press Return.</p>"
    "</div></body></html>";

const char *cb_start_page_html(void) {
    size_t n = strlen(START_PAGE_HEAD) + strlen(START_PAGE_LINKS) + 1;
    char *out = (char *)malloc(n);
    if (out == nullptr) return START_PAGE_HEAD;
    strcpy(out, START_PAGE_HEAD);
    strcat(out, START_PAGE_LINKS);
    return out;
}

static int cb_has_scheme(const char *s) {
    static const char *schemes[] = {"http://", "https://", "file://", "about:", "data:", "view-source:", "javascript:", nullptr};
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
        snprintf(out, cap, "https://%s", trimmed);
        return 1;
    }
    if (trimmed[0] == '/' || trimmed[0] == '.') {
        snprintf(out, cap, "file://%s", trimmed);
        return 1;
    }
    char enc[2048];
    if (!cb_url_encode_spaces(trimmed, enc, sizeof(enc))) return 0;
    snprintf(out, cap, "https://duckduckgo.com/?q=%s", enc);
    return 1;
}

/* ----------------------------------------------------- persisted JSON state */

static char g_state_dir[1024] = "";
static char g_bookmark_path[1200] = "";
static char g_zoom_path[1200] = "";
static int g_bookmarks_loaded = 0;
static int g_zoom_loaded = 0;
static int g_bookmark_count = 0;
static char g_bookmark_urls[CB_MAX_BOOKMARKS][2048];
static char g_bookmark_titles[CB_MAX_BOOKMARKS][256];
static int g_zoom_count = 0;
static char g_zoom_sites[CB_MAX_ZOOMS][256];
static int g_zoom_percents[CB_MAX_ZOOMS];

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
    g_bookmarks_loaded = 0;
    g_zoom_loaded = 0;
    g_bookmark_count = 0;
    g_zoom_count = 0;
}

static char *cb_read_text_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (f == nullptr) return nullptr;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0 || sz > (1 << 20)) sz = 0;
    rewind(f);
    size_t alloc = (size_t)sz + 1;
    char *buf = (char *)malloc(alloc);
    if (buf == nullptr) {
        return nullptr;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    buf[got] = '\0';
    fclose(f);
    if (out_len != nullptr) *out_len = got;
    return buf;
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

/* Read the JSON string that follows `"key"` and unescape it. Returns 1 when
 * found; after points past the closing quote. */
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
        /* numeric value */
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

static void cb_save_bookmarks(void) {
    FILE *f = fopen(g_bookmark_path, "w");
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
    fclose(f);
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

static void cb_save_zoom(void) {
    FILE *f = fopen(g_zoom_path, "w");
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
    fclose(f);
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

/* -------------------------------------------------------------- selftest */

static int cb_selftest(void) {
    int pass = 0;
    int total = 0;
    char out[256];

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
    if (cb_normalize_url("localhost:8080", out, sizeof(out)) && strcmp(out, "https://localhost:8080") == 0) pass++;
    else printf("FAIL: localhost -> '%s'\n", out);

    const char *html = cb_start_page_html();
    total++;
    if (html != nullptr && strstr(html, "<title>CBrowser</title>") != nullptr &&
        strstr(html, "haseeb-heaven/awesome-c-plus") != nullptr && strstr(html, "&#8984;F") != nullptr && strlen(html) > 500) pass++;
    else printf("FAIL: start page\n");
    if (html != START_PAGE_HEAD) free((void *)html);

    char tmpl[128];
    snprintf(tmpl, sizeof(tmpl), "/tmp/cbrowser-selftest-%d", (int)getpid());
    mkdir(tmpl, 0700);
    char *dir = tmpl;
    cb_state_init(dir);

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

    char path[1200];
    snprintf(path, sizeof(path), "%s/bookmarks.json", dir);
    remove(path);
    snprintf(path, sizeof(path), "%s/zoom.json", dir);
    remove(path);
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

void cb_run(const char *const *urls, int count, const char *start_page_html) {
    cb_engine_set_normalizer(cb_bridge_normalize);
    char err[512];
    err[0] = '\0';
    if (cb_engine_run("CBrowser", urls, count, start_page_html, err, (int)sizeof err) != 0) {
        fprintf(stderr, "cbrowser: %s\n", err[0] ? err : "native engine failed to start");
    }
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
        } else if (strcmp(args[i], "--help") == 0 || strcmp(args[i], "-h") == 0) {
            printf("usage: cbrowser [url ...]      open the browser (one tab per url)\n");
            printf("       cbrowser --render <q>   load in headless WebKit and print the rendered text\n");
            printf("       cbrowser --selftest     headless URL/start-page/bookmark/zoom tests\n");
            printf("       cbrowser --engine-check report whether WKWebView is available\n");
            printf("       cbrowser --normalize <q>    print the normalized URL\n");
            printf("       cbrowser --dump-startpage   print the embedded start page HTML\n");
            printf("       cbrowser --state-dir <dir>  override the JSON state directory\n");
            printf("       cbrowser --bookmark-add <url> [title]\n");
            printf("       cbrowser --bookmark-remove <url>\n");
            printf("       cbrowser --bookmark-toggle <url> [title]\n");
            printf("       cbrowser --list-bookmarks   print saved bookmarks (title<TAB>url)\n");
            printf("       cbrowser --dump-bookmarks   print bookmarks.json\n");
            printf("       cbrowser --zoom-get <url>   print the stored zoom for a site\n");
            printf("       cbrowser --zoom-set <url> <percent>\n");
            printf("       cbrowser --version\n");
            return 0;
        } else if (args[i][0] != '-') {
            if (open_count < 32) open_urls[open_count++] = args[i];
        }
    }
    char normalized[32][2048];
    const char *go[32];
    int n = 0;
    if (open_count > 0) {
        for (int i = 0; i < open_count; i++) {
            if (cb_normalize_url(open_urls[i], normalized[i], sizeof(normalized[i]))) go[n++] = normalized[i];
        }
    }
    cb_run(n > 0 ? go : nullptr, n, cb_start_page_html());
    return 0;
}
