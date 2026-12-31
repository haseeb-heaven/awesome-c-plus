/* fc_subres.cp — per-page subresource loading for cplus-browser.
 *
 * Resolves and fetches the external pieces a page needs before layout:
 *   - <link rel="stylesheet" href="..."> (document order, media attribute)
 *   - @import url(...) inside inline <style> and fetched stylesheets
 *   - <img src>, <img srcset>, <picture><source srcset>, CSS url(...)
 *     (background-image), data: URIs and @font-face url(...) sources
 *
 * Relative URLs are resolved against the document base URL (or <base href>)
 * and, inside an external stylesheet, against that stylesheet's own URL.
 * Every fetched stylesheet has its url(...) references rewritten to absolute
 * so the cascade and paint stage see the same resources.
 *
 * A per-page budget (request count, per-request timeout, total deadline)
 * bounds a page with many subresources; skipped loads are reported on the
 * console.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include "../include/fc_base.hp"
#include "../include/fc_dom.hp"
#include "../include/fc_css.hp"
#include "../include/fc_net.hp"
#include "../include/fc_image.hp"
#include "../include/fc_fonts.hp"
#include "../image/fc_image_ext.hp"
#include "../fonts/fc_fonts_ext.hp"
#include "fc_subres.hp"

static void *fc_subres_mem_alloc(size_t n) { return malloc(n); }
static void *fc_subres_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_subres_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_subres_mem_free(void *p) { free(p); }

#define FC_SUBRES_DEFAULT_MAX 96
#define FC_SUBRES_DEFAULT_TIMEOUT_MS 5000
#define FC_SUBRES_DEFAULT_DEADLINE_MS 20000
#define FC_SUBRES_MAX_DEPTH 8
#define FC_SUBRES_MAX_URL 2048

class SrBuf {
    char *data;
    uint32_t len;
    uint32_t cap;

    SrBuf(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    int reserve(uint32_t extra) {
        uint32_t need;
        char *grown;
        uint32_t ncap;
        need = this->len + extra + 1u;
        if (need <= this->cap)
            return 0;
        ncap = this->cap > 0u ? this->cap : 256u;
        while (ncap < need)
            ncap *= 2u;
        grown = (char *)fc_subres_mem_realloc(this->data, ncap);
        if (grown == (char *)0)
            return -1;
        this->data = grown;
        this->cap = ncap;
        return 0;
    }

    void put(const char *s, uint32_t n) {
        if (n == 0u || s == (const char *)0)
            return;
        if (this->reserve(n) != 0)
            return;
        memcpy(this->data + this->len, s, n);
        this->len += n;
        this->data[this->len] = '\0';
    }

    void byte(char c) {
        if (this->reserve(1u) != 0)
            return;
        this->data[this->len++] = c;
        this->data[this->len] = '\0';
    }

    void str(const char *s) {
        if (s == (const char *)0)
            return;
        this->put(s, (uint32_t)strlen(s));
    }

    void drop(void) {
        if (this->data != (char *)0)
            fc_subres_mem_free(this->data);
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    char *detach(void) {
        char *p = this->data;
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
        return p;
    }
};

typedef struct sr_font_alias {
    char *family;
    char *path;
} sr_font_alias;

struct fc_subres_ctx {
    uint32_t vw;
    uint32_t vh;
    char base_url[FC_SUBRES_MAX_URL];
    int max_requests;
    int timeout_ms;
    int requests;
    int64_t deadline_ms;
    fc_image_cache *images;
    sr_font_alias *fonts;
    int font_count;
    int font_cap;
    char visited[FC_SUBRES_MAX_DEPTH][FC_SUBRES_MAX_URL];
    int visited_count;
    int font_seq;
};

/* Temp font files written for @font-face sources (cleaned at exit). */
#define SR_TMP_FONTS_MAX 64
static char *sr_tmp_fonts[SR_TMP_FONTS_MAX];
static int sr_tmp_font_count = 0;
static int sr_tmp_cleanup_registered = 0;

static void sr_tmp_cleanup(void) {
    int i;
    for (i = 0; i < sr_tmp_font_count; i++) {
        if (sr_tmp_fonts[i] != (char *)0) {
            unlink(sr_tmp_fonts[i]);
            free(sr_tmp_fonts[i]);
        }
    }
    sr_tmp_font_count = 0;
}

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */

static int64_t sr_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static int sr_ci_prefix(const char *s, uint32_t len, const char *lit) {
    uint32_t i;
    uint32_t n;
    if (s == (const char *)0 || lit == (const char *)0)
        return 0;
    n = (uint32_t)strlen(lit);
    if (len < n)
        return 0;
    for (i = 0; i < n; i++) {
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)lit[i]))
            return 0;
    }
    return 1;
}

static int sr_ci_eq(const char *a, const char *b) {
    if (a == (const char *)0 || b == (const char *)0)
        return 0;
    return strcasecmp(a, b) == 0;
}

static int sr_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static int sr_is_ident(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_';
}

static void sr_trim_span(const char *s, uint32_t len, uint32_t *out_start, uint32_t *out_len) {
    uint32_t a = 0u;
    uint32_t b = len;
    while (a < b && sr_is_ws(s[a]))
        a++;
    while (b > a && sr_is_ws(s[b - 1u]))
        b--;
    *out_start = a;
    *out_len = b - a;
}

/* Resolve rel against base into out (always NUL terminated on success). */
static int sr_resolve(const char *base, const char *rel, char *out, uint32_t cap) {
    size_t n;
    if (out == (char *)0 || cap == 0u || rel == (const char *)0)
        return -1;
    out[0] = '\0';
    if (fc_net_resolve_url(base, rel, out, cap) == 0 && out[0] != '\0')
        return 0;
    n = strlen(rel);
    if (n + 1u > cap)
        return -1;
    memcpy(out, rel, n + 1u);
    return 0;
}

int fc_subres_base_from_input(const char *input, char *out, uint32_t cap) {
    char abs_path[4096];
    char resolved[4096];
    if (input == (const char *)0 || out == (char *)0 || cap == 0u)
        return -1;
    out[0] = '\0';
    if (fc_net_is_url(input)) {
        snprintf(out, cap, "%s", input);
        return 0;
    }
    if (realpath(input, resolved) != (char *)0) {
        snprintf(abs_path, sizeof(abs_path), "%s", resolved);
    } else if (input[0] == '/') {
        snprintf(abs_path, sizeof(abs_path), "%s", input);
    } else {
        char cwd[2048];
        if (getcwd(cwd, sizeof(cwd)) == (char *)0)
            snprintf(abs_path, sizeof(abs_path), "/%s", input);
        else
            snprintf(abs_path, sizeof(abs_path), "%s/%s", cwd, input);
    }
    snprintf(out, cap, "file://%s", abs_path);
    return 0;
}

/* ------------------------------------------------------------------ */
/* context + budget                                                   */
/* ------------------------------------------------------------------ */

fc_subres_ctx *fc_subres_create(uint32_t vw, uint32_t vh) {
    fc_subres_ctx *ctx;
    const char *env;
    int64_t now;
    ctx = (fc_subres_ctx *)calloc(1u, sizeof(fc_subres_ctx));
    if (ctx == (fc_subres_ctx *)0)
        return (fc_subres_ctx *)0;
    ctx->vw = vw;
    ctx->vh = vh;
    ctx->max_requests = FC_SUBRES_DEFAULT_MAX;
    ctx->timeout_ms = FC_SUBRES_DEFAULT_TIMEOUT_MS;
    env = getenv("CPLUS_BROWSER_MAX_SUBRES");
    if (env != (const char *)0 && env[0] != '\0') {
        int v = atoi(env);
        if (v >= 0)
            ctx->max_requests = v;
    }
    env = getenv("CPLUS_BROWSER_SUBRES_TIMEOUT_MS");
    if (env != (const char *)0 && env[0] != '\0') {
        int v = atoi(env);
        if (v > 0)
            ctx->timeout_ms = v;
    }
    now = sr_now_ms();
    ctx->deadline_ms = now + FC_SUBRES_DEFAULT_DEADLINE_MS;
    env = getenv("CPLUS_BROWSER_SUBRES_DEADLINE_MS");
    if (env != (const char *)0 && env[0] != '\0') {
        int v = atoi(env);
        if (v > 0)
            ctx->deadline_ms = now + v;
    }
    ctx->images = fc_image_cache_new();
    return ctx;
}

void fc_subres_drop(fc_subres_ctx *ctx) {
    int i;
    if (ctx == (fc_subres_ctx *)0)
        return;
    if (ctx->images != (fc_image_cache *)0)
        fc_image_cache_drop(ctx->images);
    for (i = 0; i < ctx->font_count; i++) {
        if (ctx->fonts[i].family != (char *)0)
            free(ctx->fonts[i].family);
        if (ctx->fonts[i].path != (char *)0)
            free(ctx->fonts[i].path);
    }
    if (ctx->fonts != (sr_font_alias *)0)
        free(ctx->fonts);
    free(ctx);
}

fc_image_cache *fc_subres_image_cache(fc_subres_ctx *ctx) {
    if (ctx == (fc_subres_ctx *)0)
        return (fc_image_cache *)0;
    return ctx->images;
}

const char *fc_subres_base_url(const fc_subres_ctx *ctx) {
    if (ctx == (fc_subres_ctx *)0)
        return "";
    return ctx->base_url;
}

int fc_subres_request_count(const fc_subres_ctx *ctx) {
    if (ctx == (fc_subres_ctx *)0)
        return 0;
    return ctx->requests;
}

static int sr_take_slot(fc_subres_ctx *ctx, const char *url) {
    if (ctx == (fc_subres_ctx *)0)
        return 0;
    if (ctx->requests >= ctx->max_requests) {
        fprintf(stderr, "[cplus-browser] subresource skipped (budget %d exhausted): %s\n",
                ctx->max_requests, url != (const char *)0 ? url : "");
        return 0;
    }
    if (ctx->deadline_ms > 0 && sr_now_ms() > ctx->deadline_ms) {
        fprintf(stderr, "[cplus-browser] subresource skipped (page deadline exceeded): %s\n",
                url != (const char *)0 ? url : "");
        return 0;
    }
    ctx->requests++;
    return 1;
}

/* Fetch a subresource; returns a malloc'd buffer (NUL terminated) or NULL.
 * final_url receives the post-redirect URL (or the requested URL). */
static unsigned char * CPLUS_NULLABLE sr_fetch(fc_subres_ctx *ctx, const char *url,
                               uint32_t *out_len, char *final_url, uint32_t fcap) {
    fc_net_opts opts;
    fc_http_response resp;
    int rc;
    unsigned char *copy;
    uint32_t blen;
    if (out_len != (uint32_t *)0)
        *out_len = 0u;
    if (final_url != (char *)0 && fcap > 0u)
        final_url[0] = '\0';
    if (url == (const char *)0 || url[0] == '\0')
        return (unsigned char * CPLUS_NULLABLE)0;
    if (url[0] == 'd' || url[0] == 'D') {
        /* data: URLs are decoded in memory and do not consume budget. */
    } else if (!sr_take_slot(ctx, url)) {
        return (unsigned char * CPLUS_NULLABLE)0;
    }
    memset(&resp, 0, sizeof(resp));
    fc_net_opts_default(&opts);
    opts.timeout_ms = ctx->timeout_ms;
    opts.follow_redirects = 1;
    opts.decompress = 1;
    opts.use_cache = 1;
    rc = fc_net_fetch(url, &opts, (fc_cookie_jar *)0, &resp);
    if (rc != 0 || resp.status < 200 || resp.status >= 300 ||
        resp.body == (unsigned char *)0) {
        if (rc != 0)
            fprintf(stderr, "[cplus-browser] subresource failed: %s (network error)\n", url);
        else
            fprintf(stderr, "[cplus-browser] subresource failed: %s (HTTP %d)\n", url, resp.status);
        fc_net_response_drop(&resp);
        return (unsigned char * CPLUS_NULLABLE)0;
    }
    blen = resp.body_len;
    copy = (unsigned char *)malloc((size_t)blen + 1u);
    if (copy == (unsigned char *)0) {
        fc_net_response_drop(&resp);
        return (unsigned char * CPLUS_NULLABLE)0;
    }
    if (blen > 0u)
        memcpy(copy, resp.body, blen);
    copy[blen] = '\0';
    if (out_len != (uint32_t *)0)
        *out_len = blen;
    if (final_url != (char *)0 && fcap > 0u) {
        if (resp.final_url[0] != '\0')
            snprintf(final_url, fcap, "%s", resp.final_url);
        else
            snprintf(final_url, fcap, "%s", url);
    }
    fc_net_response_drop(&resp);
    return copy;
}

/* ------------------------------------------------------------------ */
/* CSS url() rewriting + @import expansion                            */
/* ------------------------------------------------------------------ */

/* Parse the inner token of url(...) starting at the char after '('.
 * Sets out span of the (unquoted) URL and the offset just past ')'. */
static int sr_parse_url_token(const char *s, uint32_t len, uint32_t pos,
                              uint32_t *start, uint32_t *tlen, uint32_t *next) {
    uint32_t i = pos;
    uint32_t a;
    while (i < len && sr_is_ws(s[i]))
        i++;
    if (i >= len)
        return -1;
    if (s[i] == '"' || s[i] == '\'') {
        char q = s[i++];
        a = i;
        while (i < len) {
            if (s[i] == '\\' && i + 1u < len) {
                i += 2u;
                continue;
            }
            if (s[i] == q)
                break;
            i++;
        }
        if (i >= len)
            return -1;
        *start = a;
        *tlen = i - a;
        i++;
        while (i < len && sr_is_ws(s[i]))
            i++;
        if (i >= len || s[i] != ')')
            return -1;
        *next = i + 1u;
        return 0;
    }
    a = i;
    while (i < len && s[i] != ')') {
        if (s[i] == '\\' && i + 1u < len)
            i += 2u;
        else
            i++;
    }
    if (i >= len)
        return -1;
    {
        uint32_t b = i;
        while (b > a && sr_is_ws(s[b - 1u]))
            b--;
        *start = a;
        *tlen = b - a;
    }
    *next = i + 1u;
    return 0;
}

static void sr_rewrite_urls(const char *css, uint32_t len, const char *base, SrBuf *out) {
    uint32_t i = 0u;
    uint32_t seg = 0u;
    while (i < len) {
        char c = css[i];
        if (c == '/' && i + 1u < len && css[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < len && !(css[i] == '*' && css[i + 1u] == '/'))
                i++;
            i = (i + 1u < len) ? i + 2u : len;
            continue;
        }
        if (c == '"' || c == '\'') {
            i++;
            while (i < len) {
                if (css[i] == '\\' && i + 1u < len) {
                    i += 2u;
                    continue;
                }
                if (css[i] == c) {
                    i++;
                    break;
                }
                i++;
            }
            continue;
        }
        if ((c == 'u' || c == 'U') && sr_ci_prefix(css + i, len - i, "url(")) {
            uint32_t ustart = 0u;
            uint32_t ulen = 0u;
            uint32_t next = 0u;
            if (sr_parse_url_token(css, len, i + 4u, &ustart, &ulen, &next) == 0) {
                char raw[2048];
                char abs[2048];
                if (ulen < sizeof(raw)) {
                    memcpy(raw, css + ustart, ulen);
                    raw[ulen] = '\0';
                    out->put( css + seg, i - seg);
                    if (raw[0] == '#' || sr_ci_prefix(raw, ulen, "data:") ||
                        sr_ci_prefix(raw, ulen, "about:") || sr_ci_prefix(raw, ulen, "blob:")) {
                        out->put( css + i, next - i);
                    } else {
                        if (sr_resolve(base, raw, abs, (uint32_t)sizeof(abs)) == 0 && abs[0] != '\0') {
                            out->str( "url(\"");
                            out->str( abs);
                            out->str( "\")");
                        } else {
                            out->put( css + i, next - i);
                        }
                    }
                    seg = next;
                    i = next;
                    continue;
                }
            }
        }
        i++;
    }
    out->put( css + seg, len - seg);
}

static void sr_expand_css(fc_subres_ctx *ctx, const char *css, uint32_t len,
                          const char *base, int depth, SrBuf *out);

static void sr_visit_push(fc_subres_ctx *ctx, const char *url) {
    if (ctx->visited_count >= FC_SUBRES_MAX_DEPTH)
        return;
    snprintf(ctx->visited[ctx->visited_count], FC_SUBRES_MAX_URL, "%s", url);
    ctx->visited_count++;
}

static void sr_visit_pop(fc_subres_ctx *ctx) {
    if (ctx->visited_count > 0)
        ctx->visited_count--;
}

static int sr_visit_has(fc_subres_ctx *ctx, const char *url) {
    int i;
    for (i = 0; i < ctx->visited_count; i++) {
        if (strcmp(ctx->visited[i], url) == 0)
            return 1;
    }
    return 0;
}

/* Skip whitespace + comments starting at *pos. */
static void sr_skip_ws_comments(const char *s, uint32_t len, uint32_t *pos) {
    uint32_t i = *pos;
    for (;;) {
        while (i < len && sr_is_ws(s[i]))
            i++;
        if (i + 1u < len && s[i] == '/' && s[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < len && !(s[i] == '*' && s[i + 1u] == '/'))
                i++;
            i = (i + 1u < len) ? i + 2u : len;
            continue;
        }
        break;
    }
    *pos = i;
}

static void sr_expand_css(fc_subres_ctx *ctx, const char *css, uint32_t len,
                          const char *base, int depth, SrBuf *out) {
    uint32_t i = 0u;
    uint32_t seg = 0u;
    int brace = 0;
    if (css == (const char *)0)
        return;
    while (i < len) {
        char c = css[i];
        if (c == '/' && i + 1u < len && css[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < len && !(css[i] == '*' && css[i + 1u] == '/'))
                i++;
            i = (i + 1u < len) ? i + 2u : len;
            continue;
        }
        if (c == '"' || c == '\'') {
            i++;
            while (i < len) {
                if (css[i] == '\\' && i + 1u < len) {
                    i += 2u;
                    continue;
                }
                if (css[i] == c) {
                    i++;
                    break;
                }
                i++;
            }
            continue;
        }
        if (c == '{') {
            brace++;
            i++;
            continue;
        }
        if (c == '}') {
            if (brace > 0)
                brace--;
            i++;
            continue;
        }
        if (c == '@' && brace == 0 && sr_ci_prefix(css + i, len - i, "@import") &&
            (i + 7u >= len || !sr_is_ident(css[i + 7u]))) {
            uint32_t j = i + 7u;
            uint32_t ustart = 0u;
            uint32_t ulen = 0u;
            char url[2048];
            int have_url = 0;
            sr_skip_ws_comments(css, len, &j);
            if (j < len && (css[j] == '"' || css[j] == '\'')) {
                char q = css[j++];
                ustart = j;
                while (j < len) {
                    if (css[j] == '\\' && j + 1u < len) {
                        j += 2u;
                        continue;
                    }
                    if (css[j] == q)
                        break;
                    j++;
                }
                if (j < len) {
                    ulen = j - ustart;
                    j++;
                    have_url = 1;
                }
            } else if (sr_ci_prefix(css + j, len - j, "url(")) {
                if (sr_parse_url_token(css, len, j + 4u, &ustart, &ulen, &j) == 0)
                    have_url = 1;
            }
            if (have_url && ulen < sizeof(url)) {
                uint32_t mstart = 0u;
                uint32_t mlen = 0u;
                uint32_t semi;
                memcpy(url, css + ustart, ulen);
                url[ulen] = '\0';
                sr_skip_ws_comments(css, len, &j);
                mstart = j;
                semi = j;
                while (semi < len && css[semi] != ';')
                    semi++;
                if (semi < len) {
                    uint32_t ta = 0u;
                    uint32_t tl = 0u;
                    sr_trim_span(css + mstart, semi - mstart, &ta, &tl);
                    mlen = tl;
                    mstart += ta;
                    {
                        char abs[2048];
                        char final_url[2048];
                        char media[512];
                        int media_ok = 1;
                        sr_resolve(base, url, abs, (uint32_t)sizeof(abs));
                        if (mlen >= sizeof(media))
                            mlen = (uint32_t)sizeof(media) - 1u;
                        memcpy(media, css + mstart, mlen);
                        media[mlen] = '\0';
                        if (mlen > 0u && !fc_css_media_matches(media, mlen, ctx->vw, ctx->vh))
                            media_ok = 0;
                        sr_rewrite_urls(css + seg, i - seg, base, out);
                        if (media_ok && depth < FC_SUBRES_MAX_DEPTH && abs[0] != '\0' &&
                            !sr_visit_has(ctx, abs)) {
                            uint32_t blen = 0u;
                            unsigned char * CPLUS_NULLABLE bytes = sr_fetch(ctx, abs, &blen, final_url,
                                                            (uint32_t)sizeof(final_url));
                            if (bytes != (unsigned char *)0) {
                                SrBuf inner;
                                int wrap = media[0] != '\0' && !sr_ci_eq(media, "all") &&
                                           !sr_ci_eq(media, "screen");
                                memset(&inner, 0, sizeof(inner));
                                sr_visit_push(ctx, abs);
                                sr_expand_css(ctx, (const char *)bytes, blen,
                                              final_url[0] != '\0' ? final_url : abs,
                                              depth + 1, &inner);
                                sr_visit_pop(ctx);
                                if (wrap) {
                                    out->str( "@media ");
                                    out->str( media);
                                    out->str( " {\n");
                                }
                                out->put( inner.data != (char *)0 ? inner.data : "", inner.len);
                                if (wrap)
                                    out->str( "\n}\n");
                                inner.drop();
                                free(bytes);
                            }
                        }
                    }
                    i = semi + 1u;
                    seg = i;
                    continue;
                }
            }
        }
        i++;
    }
    sr_rewrite_urls(css + seg, len - seg, base, out);
}

/* ------------------------------------------------------------------ */
/* DOM stylesheet collection                                          */
/* ------------------------------------------------------------------ */

static int sr_attr_has_token(const char *val, const char *tok) {
    size_t tl;
    const char *p = val;
    if (val == (const char *)0 || tok == (const char *)0)
        return 0;
    tl = strlen(tok);
    while (*p != '\0') {
        while (*p != '\0' && (sr_is_ws(*p) || *p == ','))
            p++;
        if (*p == '\0')
            break;
        if (strncasecmp(p, tok, tl) == 0 && (p[tl] == '\0' || sr_is_ws(p[tl]) || p[tl] == ','))
            return 1;
        while (*p != '\0' && !sr_is_ws(*p) && *p != ',')
            p++;
    }
    return 0;
}

static void sr_collect_style_text(const fc_document *doc, fc_node_id id, SrBuf *b) {
    const fc_node *n = fc_dom_node(doc, id);
    fc_node_id cur;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_TEXT) {
        uint32_t len = 0u;
        const char *txt = fc_dom_text(doc, id, &len);
        if (txt != (const char *)0 && len > 0u)
            b->put( txt, len);
        return;
    }
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        fc_node_id next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        sr_collect_style_text(doc, cur, b);
        cur = next;
    }
}

static void sr_find_base_walk(const fc_document *doc, fc_node_id id, const char *doc_base,
                              char *out, uint32_t cap, int *found) {
    const fc_node *n = fc_dom_node(doc, id);
    fc_node_id cur;
    if (n == (const fc_node *)0 || *found)
        return;
    if (n->kind == FC_NODE_ELEMENT) {
        const char *tag = fc_dom_tag(doc, id);
        if (tag != (const char *)0 && strcasecmp(tag, "base") == 0) {
            const char *href = fc_dom_get_attr(doc, id, "href");
            if (href != (const char *)0 && href[0] != '\0') {
                if (sr_resolve(doc_base, href, out, cap) == 0 && out[0] != '\0') {
                    *found = 1;
                    return;
                }
            }
        }
    }
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        fc_node_id next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        sr_find_base_walk(doc, cur, doc_base, out, cap, found);
        if (*found)
            return;
        cur = next;
    }
}

static void sr_walk_css(fc_subres_ctx *ctx, const fc_document *doc, fc_node_id id,
                        SrBuf *out, int *chunks) {
    const fc_node *n = fc_dom_node(doc, id);
    fc_node_id cur;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_ELEMENT) {
        const char *tag = fc_dom_tag(doc, id);
        if (tag != (const char *)0 && strcasecmp(tag, "style") == 0) {
            SrBuf text;
            memset(&text, 0, sizeof(text));
            sr_collect_style_text(doc, n->first_child, &text);
            if (*chunks > 0)
                out->byte( '\n');
            (*chunks)++;
            sr_expand_css(ctx, text.data != (char *)0 ? text.data : "", text.len,
                          ctx->base_url, 0, out);
            text.drop();
            return;
        }
        if (tag != (const char *)0 && strcasecmp(tag, "link") == 0) {
            const char *rel = fc_dom_get_attr(doc, id, "rel");
            const char *href = fc_dom_get_attr(doc, id, "href");
            if (rel != (const char *)0 && href != (const char *)0 && href[0] != '\0' &&
                sr_attr_has_token(rel, "stylesheet")) {
                const char *media = fc_dom_get_attr(doc, id, "media");
                int media_ok = 1;
                if (media != (const char *)0 && media[0] != '\0') {
                    media_ok = fc_css_media_matches(media, (uint32_t)strlen(media), ctx->vw, ctx->vh);
                }
                if (!media_ok) {
                    fprintf(stderr, "[cplus-browser] subresource skipped (media %s): %s\n", media, href);
                } else {
                    char abs[2048];
                    char final_url[2048];
                    uint32_t blen = 0u;
                    unsigned char * CPLUS_NULLABLE bytes;
                    sr_resolve(ctx->base_url, href, abs, (uint32_t)sizeof(abs));
                    bytes = sr_fetch(ctx, abs, &blen, final_url, (uint32_t)sizeof(final_url));
                    if (bytes != (unsigned char *)0) {
                        SrBuf tmp;
                        int wrap = media != (const char *)0 && media[0] != '\0' &&
                                   !sr_ci_eq(media, "all") && !sr_ci_eq(media, "screen");
                        memset(&tmp, 0, sizeof(tmp));
                        if (*chunks > 0)
                            out->byte( '\n');
                        (*chunks)++;
                        if (wrap) {
                            tmp.str( "@media ");
                            tmp.str( media);
                            tmp.str( " {\n");
                        }
                        sr_expand_css(ctx, (const char *)bytes, blen,
                                      final_url[0] != '\0' ? final_url : abs, 0, &tmp);
                        if (wrap)
                            tmp.str( "\n}\n");
                        out->put( tmp.data != (char *)0 ? tmp.data : "", tmp.len);
                        tmp.drop();
                        free(bytes);
                    }
                }
            }
        }
        if (tag != (const char *)0 &&
            (strcasecmp(tag, "style") == 0 || strcasecmp(tag, "link") == 0))
            return;
    }
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        fc_node_id next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        sr_walk_css(ctx, doc, cur, out, chunks);
        cur = next;
    }
}

int fc_subres_collect_css(fc_subres_ctx *ctx, const fc_document *doc, const char *doc_url,
                          char **out_css, uint32_t *out_len) {
    SrBuf css_buf;
    int chunks = 0;
    char base[2048];
    if (ctx == (fc_subres_ctx *)0 || doc == (const fc_document *)0 ||
        out_css == (char **)0 || out_len == (uint32_t *)0)
        return -1;
    if (doc_url != (const char *)0 && doc_url[0] != '\0') {
        if (fc_subres_base_from_input(doc_url, base, (uint32_t)sizeof(base)) == 0)
            snprintf(ctx->base_url, sizeof(ctx->base_url), "%s", base);
    }
    if (ctx->base_url[0] == '\0')
        snprintf(ctx->base_url, sizeof(ctx->base_url), "%s", "");
    {
        char base_override[2048];
        int found = 0;
        base_override[0] = '\0';
        sr_find_base_walk(doc, 0u, ctx->base_url, base_override,
                          (uint32_t)sizeof(base_override), &found);
        if (found && base_override[0] != '\0')
            snprintf(ctx->base_url, sizeof(ctx->base_url), "%s", base_override);
    }
    fc_image_set_base_url(ctx->base_url);
    css_buf.data = (char *)0;
    css_buf.len = 0u;
    css_buf.cap = 0u;
    sr_walk_css(ctx, doc, 0u, &css_buf, &chunks);
    {
        uint32_t n = css_buf.len;
        char *p = css_buf.detach();
        if (p == (char *)0) {
            p = (char *)malloc(1u);
            if (p == (char *)0)
                return -1;
            p[0] = '\0';
            n = 0u;
        }
        *out_css = p;
        *out_len = n;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* images                                                             */
/* ------------------------------------------------------------------ */

static void sr_srcset_first(const char *srcset, char *out, uint32_t cap) {
    const char *p;
    size_t n;
    if (out == (char *)0 || cap == 0u)
        return;
    out[0] = '\0';
    if (srcset == (const char *)0)
        return;
    p = srcset;
    while (*p != '\0' && sr_is_ws(*p))
        p++;
    if (*p == '\0')
        return;
    if (strncasecmp(p, "data:", 5u) == 0) {
        n = 0;
        while (p[n] != '\0' && !sr_is_ws(p[n]))
            n++;
    } else {
        n = 0;
        while (p[n] != '\0' && p[n] != ',' && !sr_is_ws(p[n]))
            n++;
    }
    if (n >= cap)
        n = cap - 1u;
    memcpy(out, p, n);
    out[n] = '\0';
}

static int sr_ancestor_is_picture(const fc_document *doc, fc_node_id node) {
    const fc_node *n = fc_dom_node(doc, node);
    while (n != (const fc_node *)0 && n->parent != FC_NONE_ID && n->parent != 0u) {
        const fc_node *p = fc_dom_node(doc, n->parent);
        const char *tag;
        if (p == (const fc_node *)0)
            break;
        tag = fc_dom_tag(doc, n->parent);
        if (tag != (const char *)0 && strcasecmp(tag, "picture") == 0)
            return 1;
        n = p;
    }
    return 0;
}

static void sr_picture_source_extract(fc_subres_ctx *ctx, const fc_document *doc,
                                      fc_node_id img_node, char *out, uint32_t cap) {
    const fc_node *n = fc_dom_node(doc, img_node);
    const fc_node *p;
    fc_node_id cur;
    (void)ctx;
    out[0] = '\0';
    if (n == (const fc_node *)0)
        return;
    p = fc_dom_node(doc, n->parent);
    if (p == (const fc_node *)0)
        return;
    {
        const char *tag = fc_dom_tag(doc, n->parent);
        if (tag == (const char *)0 || strcasecmp(tag, "picture") != 0)
            return;
    }
    cur = ((const fc_node *)p)->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        fc_node_id next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        {
            const char *tag = fc_dom_tag(doc, cur);
            if (tag != (const char *)0 && strcasecmp(tag, "source") == 0) {
                const char *ss = fc_dom_get_attr(doc, cur, "srcset");
                if (ss != (const char *)0 && ss[0] != '\0') {
                    char tmp[1024];
                    sr_srcset_first(ss, tmp, (uint32_t)sizeof(tmp));
                    if (tmp[0] != '\0') {
                        snprintf(out, cap, "%s", tmp);
                        return;
                    }
                }
            }
        }
        cur = next;
    }
}

static int sr_prefetch_image(fc_subres_ctx *ctx, const char *url, fc_bitmap *out_bmp) {
    fc_bitmap bmp;
    if (ctx == (fc_subres_ctx *)0 || url == (const char *)0 || url[0] == '\0')
        return -1;
    if (out_bmp != (fc_bitmap *)0)
        memset(out_bmp, 0, sizeof(*out_bmp));
    if (strncasecmp(url, "data:", 5u) != 0) {
        if (!sr_take_slot(ctx, url))
            return -1;
    }
    memset(&bmp, 0, sizeof(bmp));
    if (fc_image_load(ctx->images, url, ctx->base_url, &bmp) != 0 ||
        bmp.width == 0u || bmp.height == 0u) {
        fprintf(stderr, "[cplus-browser] image failed: %s\n", url);
        fc_image_bitmap_drop(&bmp);
        return -1;
    }
    if (out_bmp != (fc_bitmap *)0) {
        *out_bmp = bmp;
    } else {
        fc_image_bitmap_drop(&bmp);
    }
    return 0;
}

static void sr_walk_images(fc_subres_ctx *ctx, fc_document *doc, fc_node_id id) {
    const fc_node *n = fc_dom_node(doc, id);
    fc_node_id cur;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_ELEMENT) {
        const char *tag = fc_dom_tag(doc, id);
        if (tag != (const char *)0 && strcasecmp(tag, "img") == 0) {
            char chosen[1024];
            const char *src = fc_dom_get_attr(doc, id, "src");
            const char *srcset = fc_dom_get_attr(doc, id, "srcset");
            chosen[0] = '\0';
            if (sr_ancestor_is_picture(doc, id))
                sr_picture_source_extract(ctx, doc, id, chosen, (uint32_t)sizeof(chosen));
            if (chosen[0] == '\0' && srcset != (const char *)0 && srcset[0] != '\0')
                sr_srcset_first(srcset, chosen, (uint32_t)sizeof(chosen));
            if (chosen[0] == '\0' && src != (const char *)0)
                snprintf(chosen, sizeof(chosen), "%s", src);
            if (chosen[0] != '\0') {
                char abs[2048];
                fc_bitmap bmp;
                memset(&bmp, 0, sizeof(bmp));
                sr_resolve(ctx->base_url, chosen, abs, (uint32_t)sizeof(abs));
                fc_dom_set_attr(doc, id, "src", abs);
                if (sr_prefetch_image(ctx, abs, &bmp) == 0) {
                    if (fc_dom_get_attr(doc, id, "width") == (const char *)0) {
                        char wbuf[32];
                        snprintf(wbuf, sizeof(wbuf), "%u", bmp.width);
                        fc_dom_set_attr(doc, id, "width", wbuf);
                    }
                    if (fc_dom_get_attr(doc, id, "height") == (const char *)0) {
                        char hbuf[32];
                        snprintf(hbuf, sizeof(hbuf), "%u", bmp.height);
                        fc_dom_set_attr(doc, id, "height", hbuf);
                    }
                    fc_image_bitmap_drop(&bmp);
                }
            }
        }
    }
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        fc_node_id next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        sr_walk_images(ctx, doc, cur);
        cur = next;
    }
}

static void sr_scan_css_images(fc_subres_ctx *ctx, const char *css, uint32_t len) {
    uint32_t i = 0u;
    if (css == (const char *)0)
        return;
    while (i < len) {
        char c = css[i];
        if (c == '/' && i + 1u < len && css[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < len && !(css[i] == '*' && css[i + 1u] == '/'))
                i++;
            i = (i + 1u < len) ? i + 2u : len;
            continue;
        }
        if (c == '"' || c == '\'') {
            i++;
            while (i < len) {
                if (css[i] == '\\' && i + 1u < len) {
                    i += 2u;
                    continue;
                }
                if (css[i] == c) {
                    i++;
                    break;
                }
                i++;
            }
            continue;
        }
        if (c == '@' && sr_ci_prefix(css + i, len - i, "@font-face") &&
            (i + 10u >= len || !sr_is_ident(css[i + 10u]))) {
            uint32_t j = i + 10u;
            int depth;
            sr_skip_ws_comments(css, len, &j);
            if (j < len && css[j] == '{') {
                j++;
                depth = 1;
                while (j < len && depth > 0) {
                    char ch = css[j];
                    if (ch == '"' || ch == '\'') {
                        char q = ch;
                        j++;
                        while (j < len) {
                            if (css[j] == '\\' && j + 1u < len) {
                                j += 2u;
                                continue;
                            }
                            if (css[j] == q) {
                                j++;
                                break;
                            }
                            j++;
                        }
                        continue;
                    }
                    if (ch == '{')
                        depth++;
                    else if (ch == '}')
                        depth--;
                    j++;
                }
                i = j;
                continue;
            }
        }
        if ((c == 'u' || c == 'U') && sr_ci_prefix(css + i, len - i, "url(")) {
            uint32_t ustart = 0u;
            uint32_t ulen = 0u;
            uint32_t next = 0u;
            if (sr_parse_url_token(css, len, i + 4u, &ustart, &ulen, &next) == 0) {
                if (ulen > 0u && ulen < 1900u) {
                    char url[2048];
                    char abs[2048];
                    memcpy(url, css + ustart, ulen);
                    url[ulen] = '\0';
                    if (url[0] != '#' && strncasecmp(url, "data:", 5u) != 0 &&
                        strncasecmp(url, "about:", 6u) != 0 &&
                        strncasecmp(url, "blob:", 5u) != 0) {
                        sr_resolve(ctx->base_url, url, abs, (uint32_t)sizeof(abs));
                        sr_prefetch_image(ctx, abs, (fc_bitmap *)0);
                    }
                }
                i = next;
                continue;
            }
        }
        i++;
    }
}

int fc_subres_prepare_images(fc_subres_ctx *ctx, fc_document *doc,
                             const char *css, uint32_t css_len) {
    if (ctx == (fc_subres_ctx *)0 || doc == (fc_document *)0)
        return -1;
    if (ctx->base_url[0] != '\0')
        fc_image_set_base_url(ctx->base_url);
    fc_image_set_network_enabled(1);
    sr_walk_images(ctx, doc, 0u);
    sr_scan_css_images(ctx, css, css_len);
    fc_image_set_network_enabled(0);
    return 0;
}

/* ------------------------------------------------------------------ */
/* @font-face                                                         */
/* ------------------------------------------------------------------ */

static int sr_font_add_alias(fc_subres_ctx *ctx, const char *family, const char *path) {
    int i;
    for (i = 0; i < ctx->font_count; i++) {
        if (ctx->fonts[i].family != (char *)0 && strcmp(ctx->fonts[i].family, family) == 0) {
            char *copy = (char *)malloc(strlen(path) + 1u);
            if (copy == (char *)0)
                return -1;
            strcpy(copy, path);
            free(ctx->fonts[i].path);
            ctx->fonts[i].path = copy;
            return 0;
        }
    }
    if (ctx->font_count == ctx->font_cap) {
        int ncap = ctx->font_cap > 0 ? ctx->font_cap * 2 : 8;
        sr_font_alias *grown = (sr_font_alias *)realloc(ctx->fonts, (size_t)ncap * sizeof(sr_font_alias));
        if (grown == (sr_font_alias *)0)
            return -1;
        ctx->fonts = grown;
        ctx->font_cap = ncap;
    }
    ctx->fonts[ctx->font_count].family = (char *)malloc(strlen(family) + 1u);
    ctx->fonts[ctx->font_count].path = (char *)malloc(strlen(path) + 1u);
    if (ctx->fonts[ctx->font_count].family == (char *)0 ||
        ctx->fonts[ctx->font_count].path == (char *)0) {
        free(ctx->fonts[ctx->font_count].family);
        free(ctx->fonts[ctx->font_count].path);
        return -1;
    }
    strcpy(ctx->fonts[ctx->font_count].family, family);
    strcpy(ctx->fonts[ctx->font_count].path, path);
    ctx->font_count++;
    return 0;
}

void fc_subres_apply_fonts(fc_subres_ctx *ctx, fc_font_db *db) {
    int i;
    if (ctx == (fc_subres_ctx *)0 || db == (fc_font_db *)0)
        return;
    for (i = 0; i < ctx->font_count; i++) {
        if (ctx->fonts[i].family != (char *)0 && ctx->fonts[i].path != (char *)0)
            fc_fonts_add_alias(ctx->fonts[i].family, ctx->fonts[i].path);
    }
}

static void sr_strip_quotes(const char *s, uint32_t len, char *out, uint32_t cap) {
    uint32_t a = 0u;
    uint32_t b = len;
    uint32_t i;
    uint32_t o = 0u;
    sr_trim_span(s, len, &a, &b);
    while (a < b && (s[a] == '"' || s[a] == '\''))
        a++;
    while (b > a && (s[b - 1u] == '"' || s[b - 1u] == '\''))
        b--;
    while (a < b && sr_is_ws(s[a]))
        a++;
    while (b > a && sr_is_ws(s[b - 1u]))
        b--;
    for (i = a; i < b && o + 1u < cap; i++)
        out[o++] = s[i];
    out[o] = '\0';
}

static int sr_is_woff_url(const char *url) {
    const char *q;
    size_t n;
    const char *dot;
    q = strchr(url, '?');
    if (q == (const char *)0)
        q = strchr(url, '#');
    n = q != (const char *)0 ? (size_t)(q - url) : strlen(url);
    if (n >= 5u && strncasecmp(url + n - 5u, ".woff", 5u) == 0)
        return 1;
    if (n >= 6u && strncasecmp(url + n - 6u, ".woff2", 6u) == 0)
        return 1;
    dot = strrchr(url, '.');
    (void)dot;
    return 0;
}

static int sr_font_magic_ok(const unsigned char *b, uint32_t len) {
    if (len < 4u)
        return 0;
    if (b[0] == 0x00 && b[1] == 0x01 && b[2] == 0x00 && b[3] == 0x00)
        return 1;
    if (b[0] == 'O' && b[1] == 'T' && b[2] == 'T' && b[3] == 'O')
        return 1;
    if (b[0] == 't' && b[1] == 't' && b[2] == 'c' && b[3] == 'f')
        return 1;
    if (b[0] == 't' && b[1] == 'r' && b[2] == 'u' && b[3] == 'e')
        return 1;
    return 0;
}

static void sr_scan_font_faces(fc_subres_ctx *ctx, const char *css, uint32_t len) {
    uint32_t i = 0u;
    if (css == (const char *)0)
        return;
    while (i < len) {
        char c = css[i];
        if (c == '/' && i + 1u < len && css[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < len && !(css[i] == '*' && css[i + 1u] == '/'))
                i++;
            i = (i + 1u < len) ? i + 2u : len;
            continue;
        }
        if (c == '"' || c == '\'') {
            i++;
            while (i < len) {
                if (css[i] == '\\' && i + 1u < len) {
                    i += 2u;
                    continue;
                }
                if (css[i] == c) {
                    i++;
                    break;
                }
                i++;
            }
            continue;
        }
        if (c == '@' && sr_ci_prefix(css + i, len - i, "@font-face") &&
            (i + 10u >= len || !sr_is_ident(css[i + 10u]))) {
            uint32_t j = i + 10u;
            uint32_t bstart;
            uint32_t bend;
            int depth = 0;
            sr_skip_ws_comments(css, len, &j);
            if (j >= len || css[j] != '{') {
                i++;
                continue;
            }
            j++;
            bstart = j;
            depth = 1;
            while (j < len && depth > 0) {
                char ch = css[j];
                if (ch == '"' || ch == '\'') {
                    char q = ch;
                    j++;
                    while (j < len) {
                        if (css[j] == '\\' && j + 1u < len) {
                            j += 2u;
                            continue;
                        }
                        if (css[j] == q) {
                            j++;
                            break;
                        }
                        j++;
                    }
                    continue;
                }
                if (ch == '{')
                    depth++;
                else if (ch == '}')
                    depth--;
                j++;
            }
            if (depth == 0) {
                bend = j - 1u;
                {
                    char family[256];
                    char furl[2048];
                    uint32_t k;
                    int have_family = 0;
                    int have_url = 0;
                    family[0] = '\0';
                    furl[0] = '\0';
                    k = bstart;
                    while (k < bend) {
                        uint32_t p;
                        sr_skip_ws_comments(css, bend, &k);
                        p = k;
                        while (p < bend && (sr_is_ident(css[p]) || css[p] == ' '))
                            p++;
                        {
                            uint32_t plen = p - k;
                            uint32_t q;
                            while (p < bend && sr_is_ws(css[p]))
                                p++;
                            if (p >= bend || css[p] != ':') {
                                while (p < bend && css[p] != ';')
                                    p++;
                                k = p + 1u;
                                continue;
                            }
                            p++;
                            {
                                uint32_t vstart = p;
                                uint32_t vend;
                                while (p < bend && css[p] != ';')
                                    p++;
                                vend = p;
                                if (plen == 11u && strncasecmp(css + k, "font-family", 11u) == 0) {
                                    sr_strip_quotes(css + vstart, vend - vstart, family,
                                                    (uint32_t)sizeof(family));
                                    if (family[0] != '\0')
                                        have_family = 1;
                                } else if (plen == 3u && strncasecmp(css + k, "src", 3u) == 0) {
                                    q = vstart;
                                    while (q + 4u <= vend) {
                                        if ((css[q] == 'u' || css[q] == 'U') &&
                                            sr_ci_prefix(css + q, vend - q, "url(")) {
                                            uint32_t us = 0u;
                                            uint32_t ul = 0u;
                                            uint32_t nx = 0u;
                                            if (sr_parse_url_token(css, vend, q + 4u, &us, &ul, &nx) == 0) {
                                                if (ul < sizeof(furl)) {
                                                    memcpy(furl, css + us, ul);
                                                    furl[ul] = '\0';
                                                    have_url = 1;
                                                }
                                                break;
                                            }
                                        }
                                        q++;
                                    }
                                }
                                k = p + 1u;
                            }
                        }
                    }
                    if (have_family && have_url && furl[0] != '\0') {
                        if (sr_is_woff_url(furl)) {
                            fprintf(stderr, "[cplus-browser] font skipped (unsupported format): %s\n", furl);
                        } else {
                            uint32_t blen = 0u;
                            char final_url[2048];
                            unsigned char * CPLUS_NULLABLE bytes = sr_fetch(ctx, furl, &blen, final_url,
                                                            (uint32_t)sizeof(final_url));
                            if (bytes != (unsigned char *)0) {
                                if (!sr_font_magic_ok(bytes, blen)) {
                                    fprintf(stderr, "[cplus-browser] font failed (unsupported sfnt): %s\n", furl);
                                } else {
                                    char path[256];
                                    FILE *fp;
                                    snprintf(path, sizeof(path), "/tmp/cplus-browser-font-%ld-%d.ttf",
                                             (long)getpid(), ctx->font_seq++);
                                    fp = fopen(path, "wb");
                                    if (fp != (FILE *)0) {
                                        if (blen > 0u)
                                            fwrite(bytes, 1u, blen, fp);
                                        fclose(fp);
                                        if (!sr_tmp_cleanup_registered) {
                                            atexit(sr_tmp_cleanup);
                                            sr_tmp_cleanup_registered = 1;
                                        }
                                        if (sr_tmp_font_count < SR_TMP_FONTS_MAX) {
                                            char *dup = (char *)malloc(strlen(path) + 1u);
                                            if (dup != (char *)0) {
                                                strcpy(dup, path);
                                                sr_tmp_fonts[sr_tmp_font_count++] = dup;
                                            }
                                        }
                                        sr_font_add_alias(ctx, family, path);
                                        fprintf(stderr, "[cplus-browser] font loaded: %s (%u bytes)\n", family, blen);
                                    }
                                }
                                free(bytes);
                            }
                        }
                    }
                }
                i = j;
                continue;
            }
        }
        i++;
    }
}

int fc_subres_prepare_fonts(fc_subres_ctx *ctx, const char *css, uint32_t css_len) {
    if (ctx == (fc_subres_ctx *)0)
        return -1;
    sr_scan_font_faces(ctx, css, css_len);
    return 0;
}
