/* red-browser — native macOS browser (AppKit + WKWebView) whose CLI, URL
 * normalization and start page are Modern C+.
 *
 * C+ owns: argument parsing, the address-bar normalizer, the embedded start
 * page, tab-list assembly and the headless `--render` command.
 * bridge.m owns only the Apple framework calls: the NSWindow, toolbar,
 * tab pills, WKWebView instances and WebKit rendering.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cplus/cplus.h"
#include "red_browser.h"
#include "bridge.h"

#define RED_VERSION "2.0.0"

static const char *START_PAGE_HEAD =
    "<!doctype html><html><head><meta charset='utf-8'><title>Red Browser</title>"
    "<style>"
    "html,body{margin:0;height:100%;font-family:-apple-system,BlinkMacSystemFont,'Helvetica Neue',Arial,sans-serif;}"
    "body{background:#fff7f5;color:#2a1414;display:flex;flex-direction:column;align-items:center;justify-content:center;}"
    ".card{max-width:680px;padding:48px 56px;background:#fff;border-radius:18px;box-shadow:0 18px 50px rgba(190,30,35,.16);border:1px solid #ffdcd8;}"
    ".mark{width:64px;height:64px;border-radius:16px;background:linear-gradient(135deg,#ff5a4e,#c81e2b);display:flex;align-items:center;justify-content:center;font-weight:800;font-size:34px;color:#fff;margin-bottom:18px;}"
    "h1{margin:0 0 6px;font-size:34px;letter-spacing:-.5px;}"
    "p.sub{margin:0 0 26px;color:#8a5552;font-size:15px;}"
    ".links{display:grid;grid-template-columns:1fr 1fr;gap:12px;}"
    ".links a{display:block;padding:14px 16px;border-radius:12px;background:#fff0ee;color:#b81f2b;text-decoration:none;font-weight:600;font-size:14px;border:1px solid #ffd9d4;}"
    ".links a:hover{background:#ffe2de;}"
    ".hint{margin-top:24px;font-size:12px;color:#a27572;}"
    "</style></head><body><div class='card'>"
    "<div class='mark'>R</div><h1>Red Browser</h1>"
    "<p class='sub'>A native AppKit + WebKit browser written in C+ &middot; tabs, address bar, no Electron, no Chromium.</p>"
    "<div class='links'>";

static const char *START_PAGE_LINKS =
    "<a href='https://github.com/haseeb-heaven/c-plus'>C+ language &rarr;</a>"
    "<a href='https://github.com/haseeb-heaven/c-plus-showcase'>C+ Showcase &rarr;</a>"
    "<a href='https://www.apple.com/safari/'>Safari &rarr;</a>"
    "<a href='https://en.wikipedia.org/wiki/Web_browser'>Browser history &rarr;</a>"
    "</div><p class='hint'>Type a URL or search term in the address bar and press Return. &larr;/&rarr; go back and forward, &#8984;T opens a tab.</p>"
    "</div></body></html>";

const char *rb_start_page_html(void) {
    size_t n = strlen(START_PAGE_HEAD) + strlen(START_PAGE_LINKS) + 1;
    char *out = (char *)malloc(n);
    if (out == NULL) return START_PAGE_HEAD;
    strcpy(out, START_PAGE_HEAD);
    strcat(out, START_PAGE_LINKS);
    return out;
}

static int rb_has_scheme(const char *s) {
    static const char *schemes[] = {"http://", "https://", "file://", "about:", "data:", "view-source:", "javascript:", NULL};
    for (int i = 0; schemes[i] != NULL; i++) {
        size_t n = strlen(schemes[i]);
        if (strncmp(s, schemes[i], n) == 0) return 1;
    }
    return 0;
}

static int rb_url_encode_spaces(const char *in, char *out, size_t cap) {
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
int rb_normalize_url(const char *input, char *out, size_t cap) {
    if (input == NULL || out == NULL || cap < 16) return 0;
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
    if (rb_has_scheme(trimmed)) {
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
    if (looks_host && strchr(trimmed, ' ') == NULL) {
        snprintf(out, cap, "https://%s", trimmed);
        return 1;
    }
    if (trimmed[0] == '/' || trimmed[0] == '.') {
        snprintf(out, cap, "file://%s", trimmed);
        return 1;
    }
    char enc[2048];
    if (!rb_url_encode_spaces(trimmed, enc, sizeof(enc))) return 0;
    snprintf(out, cap, "https://duckduckgo.com/?q=%s", enc);
    return 1;
}

static int rb_selftest(void) {
    int pass = 0, total = 0;
    char out[256];
    total++;
    if (rb_normalize_url("example.com", out, sizeof(out)) && strcmp(out, "https://example.com") == 0) pass++;
    else printf("FAIL: host -> '%s'\n", out);
    total++;
    if (rb_normalize_url("https://example.com/a?b=1", out, sizeof(out)) && strcmp(out, "https://example.com/a?b=1") == 0) pass++;
    else printf("FAIL: scheme kept -> '%s'\n", out);
    total++;
    if (rb_normalize_url("  about:blank  ", out, sizeof(out)) && strcmp(out, "about:blank") == 0) pass++;
    else printf("FAIL: about:blank -> '%s'\n", out);
    total++;
    if (rb_normalize_url("c plus browser", out, sizeof(out)) && strcmp(out, "https://duckduckgo.com/?q=c+plus+browser") == 0) pass++;
    else printf("FAIL: search -> '%s'\n", out);
    total++;
    if (rb_normalize_url("file:///tmp/a.html", out, sizeof(out)) && strcmp(out, "file:///tmp/a.html") == 0) pass++;
    else printf("FAIL: file url -> '%s'\n", out);
    total++;
    if (rb_normalize_url("", out, sizeof(out)) && strcmp(out, "about:blank") == 0) pass++;
    else printf("FAIL: empty -> '%s'\n", out);
    total++;
    if (rb_normalize_url("localhost:8080", out, sizeof(out)) && strcmp(out, "https://localhost:8080") == 0) pass++;
    else printf("FAIL: localhost -> '%s'\n", out);
    const char *html = rb_start_page_html();
    total++;
    if (html != NULL && strstr(html, "<title>Red Browser</title>") != NULL &&
        strstr(html, "haseeb-heaven/c-plus-showcase") != NULL && strlen(html) > 500) pass++;
    else printf("FAIL: start page\n");
    if (html != START_PAGE_HEAD) free((void *)html);
    printf("red-browser selftest: %d/%d checks\n", pass, total);
    if (pass == total) {
        printf("SELFTEST PASS %d/%d\n", pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d\n", pass, total);
    return 1;
}

/* Normalizer handed to the native engine: it calls back into this C+ logic
 * whenever the user submits the address bar. */
static int rb_bridge_normalize(const char *input, char *out, size_t cap) {
    return rb_normalize_url(input, out, cap);
}

void rb_run(const char *const *urls, int count, const char *start_page_html) {
    rb_engine_set_normalizer(rb_bridge_normalize);
    char err[512];
    err[0] = '\0';
    if (rb_engine_run("red-browser", urls, count, start_page_html, err, (int)sizeof err) != 0) {
        fprintf(stderr, "red-browser: %s\n", err[0] ? err : "native engine failed to start");
    }
}

static int rb_render(const char *input, int timeout_ms) {
    char url[2048];
    if (!rb_normalize_url(input, url, sizeof(url))) {
        fprintf(stderr, "render: cannot normalize '%s'\n", input);
        return 1;
    }
    char *out = (char *)malloc(1u << 20);
    if (out == NULL) return 1;
    out[0] = '\0';
    char err[512];
    err[0] = '\0';
    int rc = rb_engine_fetch(url, out, (int)(1u << 20), timeout_ms, err, (int)sizeof err);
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

int main(int argc, char **argv) {
    char **args = argv;
    const char *open_urls[32];
    int open_count = 0;
    int timeout_ms = 10000;
    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--selftest") == 0) {
            return rb_selftest();
        } else if (strcmp(args[i], "--version") == 0) {
            printf("red-browser %s (C+ / AppKit + WKWebView)\n", RED_VERSION);
            return 0;
        } else if (strcmp(args[i], "--engine-check") == 0) {
            int ok = rb_engine_available();
            printf("webkit: %s\n", ok ? "available" : "unavailable");
            return ok ? 0 : 1;
        } else if (strcmp(args[i], "--dump-startpage") == 0) {
            const char *html = rb_start_page_html();
            fputs(html, stdout);
            fputc('\n', stdout);
            if (html != START_PAGE_HEAD) free((void *)html);
            return 0;
        } else if (strcmp(args[i], "--normalize") == 0 && i + 1 < argc) {
            char out[1024];
            if (rb_normalize_url(args[i + 1], out, sizeof(out))) {
                printf("%s\n", out);
                return 0;
            }
            return 1;
        } else if (strcmp(args[i], "--render") == 0 && i + 1 < argc) {
            return rb_render(args[i + 1], timeout_ms);
        } else if (strcmp(args[i], "--timeout") == 0 && i + 1 < argc) {
            timeout_ms = atoi(args[i + 1]);
            i++;
        } else if (strcmp(args[i], "--help") == 0 || strcmp(args[i], "-h") == 0) {
            printf("usage: red-browser [url ...]      open the browser (one tab per url)\n");
            printf("       red-browser --render <q>   load in headless WebKit and print the rendered text\n");
            printf("       red-browser --selftest     headless URL/start-page tests\n");
            printf("       red-browser --engine-check report whether WKWebView is available\n");
            printf("       red-browser --normalize <q>    print the normalized URL\n");
            printf("       red-browser --dump-startpage   print the embedded start page HTML\n");
            printf("       red-browser --version\n");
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
            if (rb_normalize_url(open_urls[i], normalized[i], sizeof(normalized[i]))) go[n++] = normalized[i];
        }
    }
    rb_run(n > 0 ? go : NULL, n, rb_start_page_html());
    return 0;
}
