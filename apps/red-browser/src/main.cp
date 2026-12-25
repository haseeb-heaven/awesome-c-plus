/* red-browser - tiny native browser (Modern C+ SDL3 window/UI)
 * C+ side: CLI parsing, URL normalization, embedded start page.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cplus/cplus.h"
#include "red_browser.h"
#include "stdlib/gfx_sdl3.hp"
#include "stdlib/input.hp"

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
    "<p class='sub'>A tiny native browser written in C+ &middot; SDL3 window, built-in start page, near-zero idle CPU.</p>"
    "<div class='links'>";

static const char *START_PAGE_LINKS =
    "<a href='https://github.com/haseeb-heaven/c-plus'>C+ language &rarr;</a>"
    "<a href='https://github.com/haseeb-heaven/c-plus-showcase'>C+ Showcase &rarr;</a>"
    "<a href='https://github.com/libsdl-org/SDL'>SDL3 &rarr;</a>"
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


/* ---------- Modern C+ SDL3 window layer ---------- */

static void rb_html_to_text(const char *html, CPLUS_NULLABLE char *out, size_t cap) {
    const char *h = html;
    size_t w = 0;
    int in_tag = 0;
    for (size_t i = 0; h[i] != '\0'; i++) {
        char c = h[i];
        if (c == '<') { in_tag = 1; continue; }
        if (c == '>') {
            in_tag = 0;
            if (w + 1 < cap) out[w++] = ' ';
            continue;
        }
        if (!in_tag) {
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
            if (w + 1 < cap) out[w++] = c;
        }
    }
    out[w] = '\0';
}

static int rb_read_local_file(const char *path, CPLUS_NULLABLE char *out, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) return 0;
    size_t got = fread(out, 1, cap - 1, f);
    fclose(f);
    out[got] = '\0';
    return 1;
}

static void rb_show_page(const char *address, CPLUS_NULLABLE const char *page, char *out, size_t cap) {
    if (page != NULL && page[0] != '\0') {
        rb_html_to_text(page, out, cap);
        return;
    }
    if (address != NULL && strncmp(address, "file://", 7) == 0) {
        if (rb_read_local_file(address + 7, out, cap)) return;
    }
    if (address != NULL && address[0] != '\0') {
        snprintf(out, cap, "Red Browser\\n\\n%s\\n\\n(remote pages are shown as plain text in this SDL3 build)", address);
    } else {
        snprintf(out, cap, "Red Browser");
    }
}

void rb_run(CPLUS_NULLABLE const char *start_url, const char *start_page_html) {
    cplus_gfx_window g = {0};
    if (!cplus_gfx_open(&g, "Red Browser", 960, 640)) return;
    SDL_StartTextInput(g.window);
    char address[1024];
    if (start_url != NULL) snprintf(address, sizeof(address), "%s", start_url);
    else address[0] = '\0';
    CPLUS_NULLABLE char *page_buf = (CPLUS_NULLABLE char *)malloc(262144);
    CPLUS_NULLABLE char *text_buf = (CPLUS_NULLABLE char *)malloc(262144);
    if (page_buf == NULL || text_buf == NULL) {
        free(page_buf); free(text_buf);
        cplus_gfx_close(&g);
        return;
    }
    rb_show_page(address, start_page_html, text_buf, 262144);
    int running = 1;
    for (int frame = 0; running; frame++) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                const char *t = ev.text.text;
                if (t != NULL) {
                    size_t al = strlen(address);
                    size_t tl = strlen(t);
                    if (al + tl < sizeof(address) - 1) strcat(address, t);
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                if (key == SDLK_ESCAPE) running = 0;
                else if (key == SDLK_BACKSPACE) {
                    size_t al = strlen(address);
                    if (al > 0) address[al - 1] = '\0';
                } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                    char normalized[2048];
                    if (rb_normalize_url(address, normalized, sizeof(normalized))) {
                        snprintf(address, sizeof(address), "%s", normalized);
                        char content[262144];
                        content[0] = '\0';
                        if (strncmp(normalized, "file://", 7) == 0) {
                            rb_read_local_file(normalized + 7, content, sizeof(content));
                        }
                        if (content[0] != '\0') rb_html_to_text(content, text_buf, 262144);
                        else rb_show_page(normalized, NULL, text_buf, 262144);
                    }
                }
            }
        }
        cplus_gfx_clear(&g, 255, 247, 245);
        cplus_gfx_rect(&g, 0, 0, 960, 44, 255, 255, 255);
        cplus_gfx_rect(&g, 12, 8, 936, 28, 255, 240, 238);
        cplus_gfx_color(&g, 136, 30, 35);
        cplus_gfx_text(&g, 18, 16, address[0] ? address : "Type a URL or search term and press Return");
        cplus_gfx_color(&g, 42, 20, 20);
        int row = 0;
        size_t pos = 0;
        size_t full = strlen(text_buf);
        char line[130];
        while (pos < full && row < 34) {
            size_t n = full - pos;
            if (n > 110) n = 110;
            memcpy(line, text_buf + pos, n);
            line[n] = '\0';
            cplus_gfx_text(&g, 16, 60 + row * 15, line);
            pos += n;
            row++;
        }
        cplus_gfx_present(&g);
        SDL_Delay(16);
    }
    free(page_buf);
    free(text_buf);
    cplus_gfx_close(&g);
}

int main(int argc, char **argv) {
    char **args = argv;
    CPLUS_NULLABLE const char *url = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--selftest") == 0) {
            return rb_selftest();
        } else if (strcmp(args[i], "--version") == 0) {
            printf("red-browser 1.0.0 (C+ / SDL3)\n");
            return 0;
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
        } else if (strcmp(args[i], "--help") == 0 || strcmp(args[i], "-h") == 0) {
            printf("usage: red-browser [url]\n");
            printf("       red-browser --selftest         headless URL/start-page tests\n");
            printf("       red-browser --normalize <q>    print the normalized URL\n");
            printf("       red-browser --dump-startpage   print the embedded start page HTML\n");
            printf("       red-browser --version\n");
            return 0;
        } else if (args[i][0] != '-') {
            url = args[i];
        }
    }
    char normalized[2048];
    CPLUS_NULLABLE const char *go = NULL;
    if (url != NULL && rb_normalize_url(url, normalized, sizeof(normalized))) go = normalized;
    rb_run(go, rb_start_page_html());
    return 0;
}
