/* red-browser - tiny native browser (AppKit + WKWebView)
 * C+ side: CLI parsing, URL normalization, embedded start page.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

extern void rb_run(const char *start_url, const char *start_page_html);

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
    "<p class='sub'>A tiny native browser written in C+ &middot; AppKit window, WKWebView engine, zero idle CPU.</p>"
    "<div class='links'>";

static const char *START_PAGE_LINKS =
    "<a href='https://github.com/haseeb-heaven/c-plus'>C+ language &rarr;</a>"
    "<a href='https://github.com/haseeb-heaven/c-plus-showcase'>C+ Showcase &rarr;</a>"
    "<a href='https://developer.apple.com/documentation/webkit/wkwebview'>WKWebView docs &rarr;</a>"
    "<a href='https://en.wikipedia.org/wiki/Web_browser'>Browser history &rarr;</a>"
    "</div><p class='hint'>Type a URL or search term in the address bar and press Return.</p>"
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
    size_t w = 0;
    for (size_t i = 0; in[i] != '\0'; i++) {
        unsigned char c = (unsigned char)in[i];
        const char *rep = NULL;
        char tmp[4];
        if (c == ' ') rep = "+";
        else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                 c == '-' || c == '_' || c == '.' || c == '~') {
            tmp[0] = (char)c; tmp[1] = '\0'; rep = tmp;
        } else {
            snprintf(tmp, sizeof(tmp), "%%%02X", c);
            rep = tmp;
        }
        size_t rn = strlen(rep);
        if (w + rn + 1 >= cap) return 0;
        memcpy(out + w, rep, rn);
        w += rn;
    }
    out[w] = '\0';
    return 1;
}

/* Normalize a user-typed address bar entry to a loadable URL string. */
int rb_normalize_url(const char *input, char *out, size_t cap) {
    if (input == NULL || out == NULL || cap < 16) return 0;
    while (*input == ' ' || *input == '\t' || *input == '\n') input++;
    size_t len = strlen(input);
    while (len > 0 && (input[len - 1] == ' ' || input[len - 1] == '\t' || input[len - 1] == '\n' || input[len - 1] == '\r')) len--;
    if (len == 0) {
        snprintf(out, cap, "about:blank");
        return 1;
    }
    if (len >= cap) return 0;
    char trimmed[2048];
    if (len >= sizeof(trimmed)) len = sizeof(trimmed) - 1;
    memcpy(trimmed, input, len);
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

int main(int argc, char **argv) {
    const char *url = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) {
            return rb_selftest();
        } else if (strcmp(argv[i], "--version") == 0) {
            printf("red-browser 1.0.0 (C+ / AppKit + WKWebView)\n");
            return 0;
        } else if (strcmp(argv[i], "--dump-startpage") == 0) {
            const char *html = rb_start_page_html();
            fputs(html, stdout);
            fputc('\n', stdout);
            if (html != START_PAGE_HEAD) free((void *)html);
            return 0;
        } else if (strcmp(argv[i], "--normalize") == 0 && i + 1 < argc) {
            char out[1024];
            if (rb_normalize_url(argv[i + 1], out, sizeof(out))) {
                printf("%s\n", out);
                return 0;
            }
            return 1;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("usage: red-browser [url]\n");
            printf("       red-browser --selftest         headless URL/start-page tests\n");
            printf("       red-browser --normalize <q>    print the normalized URL\n");
            printf("       red-browser --dump-startpage   print the embedded start page HTML\n");
            printf("       red-browser --version\n");
            return 0;
        } else if (argv[i][0] != '-') {
            url = argv[i];
        }
    }
    char normalized[2048];
    const char *go = NULL;
    if (url != NULL && rb_normalize_url(url, normalized, sizeof(normalized))) go = normalized;
    rb_run(go, rb_start_page_html());
    return 0;
}
