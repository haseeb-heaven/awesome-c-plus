/* fc_window.cp — Wave 2 interactive SDL3 window (implements fc_window.hp).
 *
 * Opens a real SDL3 window with browser chrome:
 *   ┌──────────────────────────────────────────────────────────────┐
 *   │ [Back] [Forward] [Reload] [Home] [ URL / file path .......... ] │
 *   ├──────────────────────────────────────────────────────────────┤
 *   │ page viewport (Wave 1 pipeline: DOM → CSS → layout → paint)   │
 *   ├──────────────────────────────────────────────────────────────┤
 *   │ status bar: hovered link URL / hint / current URL            │
 *   └──────────────────────────────────────────────────────────────┘
 *
 * The page is rendered by the Wave 1 pipeline into an offscreen fc_canvas at
 * window width and full document height; the visible slice is blitted into a
 * window-sized UI canvas and the chrome is drawn over it with fc_canvas +
 * fc_fonts.  SDL3 itself is isolated behind shims/fc_window_sdl.c.
 *
 * Controls:
 *   Up / Down            scroll one line (48 px)
 *   PageUp / PageDown    scroll one page
 *   Space / Shift+Space  page down / up
 *   Home / End           jump to top / bottom
 *   mouse wheel          scroll
 *   click on a link      navigate (relative hrefs resolved against the page)
 *   Back/Forward/Reload/Home buttons
 *   click the URL bar    edit the address (Enter navigates, Esc cancels)
 *   Cmd/Ctrl+L or F6     focus the URL bar (select all)
 *   Alt+Left / Alt+Right back / forward in history (Cmd+Left/Right too)
 *   r / F5               reload the current page
 *   Esc / Cmd+W / Cmd+Q  quit
 *
 * Window resize re-runs style/layout/paint at the new viewport width.
 *
 * Test hook: CPLUS_BROWSER_MAX_FRAMES=N stops the event loop after N
 * presented frames (used by the headless SDL_VIDEODRIVER=dummy smoke test).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_window.hp"
#include "../include/fc_html.hp"
#include "../include/fc_css.hp"
#include "../css/fc_css_internal.hp"
#include "../include/fc_style.hp"
#include "../style/fc_style_ext.hp"
#include "../include/fc_layout.hp"
#include "../layout/fc_layout_extra.hp"
#include "../include/fc_paint.hp"
#include "../include/fc_fonts.hp"
#include "../include/fc_canvas.hp"
#include "../canvas/fc_canvas_ext.hp"
#include "../include/fc_net.hp"
#include "../net/fc_net_ext.hp"
#include "../include/fc_png.hp"
#include "../forms/fc_forms_internal.hp"
#ifdef FC_HAVE_BINDINGS
#include "../include/fc_bindings.hp"
#include "../include/fc_js.hp"
#endif
#include "../subres/fc_subres.hp"
#include "../fonts/fc_fonts_ext.hp"

#ifdef FC_HAVE_BINDINGS
int fc_bindings_dispatch_click(fc_binding_ctx *ctx, int node_id, float x, float y);
int fc_bindings_take_dom_dirty(fc_binding_ctx *ctx);
void fc_bindings_tick(fc_binding_ctx *ctx, int budget_ms);
int fc_bindings_take_navigation(fc_binding_ctx *ctx, char *out, uint32_t cap);
#endif

#define FC_WIN_URL_CAP 2048
#define FC_WIN_MAX_CANVAS_H 32768u
#define FC_WIN_TOOLBAR_H 38
#define FC_WIN_STATUS_H 22
#define FC_WIN_MIN_VIEWPORT_H 32

/* ------------------------------------------------------------------ */
/* SDL3 shim (shims/fc_window_sdl.c)                                  */
/* ------------------------------------------------------------------ */

enum {
    FC_WEV_NONE = 0,
    FC_WEV_QUIT = 1,
    FC_WEV_KEY = 2,
    FC_WEV_MOUSE_DOWN = 3,
    FC_WEV_WHEEL = 4,
    FC_WEV_RESIZE = 5,
    FC_WEV_MOUSE_MOVE = 6,
    FC_WEV_TEXT = 7
};

enum {
    FC_WK_UNKNOWN = 0,
    FC_WK_UP = 1,
    FC_WK_DOWN,
    FC_WK_LEFT,
    FC_WK_RIGHT,
    FC_WK_PAGEUP,
    FC_WK_PAGEDOWN,
    FC_WK_HOME,
    FC_WK_END,
    FC_WK_SPACE,
    FC_WK_ESCAPE,
    FC_WK_R,
    FC_WK_L,
    FC_WK_W,
    FC_WK_Q,
    FC_WK_BACKSPACE,
    FC_WK_TAB,
    FC_WK_ENTER,
    FC_WK_F5,
    FC_WK_F6,
    FC_WK_A
};

enum {
    FC_WMOD_SHIFT = 1,
    FC_WMOD_CTRL = 2,
    FC_WMOD_ALT = 4,
    FC_WMOD_GUI = 8
};

enum {
    FC_WB_BACK = 0,
    FC_WB_FORWARD = 1,
    FC_WB_RELOAD = 2,
    FC_WB_HOME = 3,
    FC_WB_URL = 4,
    FC_WB_COUNT = 5
};

typedef struct fc_win_sdl_event {
    int type;
    int key;
    int mods;
    int repeat;
    int button;
    float x;
    float y;
    int width;
    int height;
    char text[32];
} fc_win_sdl_event;

extern int fc_sdl_display_available(void);
extern void *fc_sdl_window_create(const char *title, int width, int height);
extern void fc_sdl_window_destroy(void *handle);
extern int fc_sdl_window_size(void *handle, int *out_w, int *out_h);
extern void fc_sdl_window_set_title(void *handle, const char *title);
extern void fc_sdl_window_set_cursor(void *handle, int kind);
extern void fc_sdl_window_text_input(void *handle, int on);
extern int fc_sdl_window_present(void *handle, const unsigned char *rgba, int width, int height);
extern int fc_sdl_window_pending(void *handle);
extern void fc_sdl_window_wait(void *handle, int timeout_ms);
extern int fc_sdl_window_poll(void *handle, fc_win_sdl_event *out);
static void fc_win_apply_forms_action(fc_window *win);
static void fc_win_run_script(fc_window *win, const char *script);
static int fc_win_repaint_page(fc_window *win);
static void fc_win_draw_form_overlay(fc_window *win);

/* ------------------------------------------------------------------ */
/* window state                                                       */
/* ------------------------------------------------------------------ */

typedef struct fc_win_link {
    float x;
    float y;
    float w;
    float h;
    char href[FC_WIN_URL_CAP];
} fc_win_link;

typedef struct fc_win_history {
    char **items;
    int count;
    int cap;
    int index;
} fc_win_history;

struct fc_window {
    void *sdl;
    int win_w;
    int win_h;
    int toolbar_h;
    int status_h;
    int scroll_y;
    int quit;
    int dirty;
    int frames;

    int pending_load;
    int pending_reload;
    int pending_back;
    int pending_forward;
    char pending_url[FC_WIN_URL_CAP];

    uint32_t background_rgba;
    fc_color bg;
    unsigned char bg_px[4];

    char url[FC_WIN_URL_CAP];
    char home_url[FC_WIN_URL_CAP];
    char initial_title[256];
    unsigned char *src;
    uint32_t src_len;

    /* URL bar editing state */
    char url_text[FC_WIN_URL_CAP];
    int url_cursor;
    int url_edit;
    int url_select_all;
    int hover_button;
    int hover_link;
    int cursor_kind;

    /* Wave 1 pipeline objects for the current page */
    FCIntern intern;
    int intern_ready;
    fc_document doc;
    int dom_ready;
    fc_stylesheet sheet;
    int sheet_ready;
    fc_style_set styles;
    int styles_ready;
    fc_layout layout;
    int layout_ready;
    fc_canvas canvas;
    int canvas_ready;
    fc_font_db fonts;
    int fonts_ready;
    fc_font_id ui_font;
    fc_subres_ctx *subres;

    fc_form_state *forms;

#ifdef FC_HAVE_BINDINGS
    fc_binding_ctx bctx;
    fc_js_vm *jsvm;
    int js_ready;
#endif

    fc_win_link *links;
    int link_count;
    int link_cap;

    /* window-sized composite (page viewport + chrome) */
    fc_canvas ui;
    int ui_ready;

    fc_win_history history;
};

/* ------------------------------------------------------------------ */
/* pure helpers (covered by fc_window_selftest)                       */
/* ------------------------------------------------------------------ */

static int fc_win_viewport_h(const fc_window *win) {
    int h = win->win_h - win->toolbar_h - win->status_h;
    if (h < FC_WIN_MIN_VIEWPORT_H)
        h = FC_WIN_MIN_VIEWPORT_H;
    return h;
}

static int fc_win_clamp_scroll(int y, int content_h, int win_h) {
    int max = content_h - win_h;
    if (max < 0)
        max = 0;
    if (y < 0)
        y = 0;
    if (y > max)
        y = max;
    return y;
}

static int fc_win_hit_links(const fc_win_link *links, int count, float x, float y) {
    int i;
    for (i = count - 1; i >= 0; i--) {
        const fc_win_link *l = &links[i];
        if (x >= l->x && x < l->x + l->w && y >= l->y && y < l->y + l->h)
            return i;
    }
    return -1;
}

static void fc_win_hist_free(fc_win_history *h) {
    int i;
    if (h->items != (char **)0) {
        for (i = 0; i < h->count; i++)
            free(h->items[i]);
        free(h->items);
    }
    h->items = (char **)0;
    h->count = 0;
    h->cap = 0;
    h->index = -1;
}

static int fc_win_hist_push(fc_win_history *h, const char *url) {
    char *copy;
    char **grown;
    int i;
    int ncap;
    if (url == (const char *)0)
        return -1;
    copy = (char *)malloc(strlen(url) + 1u);
    if (copy == (char *)0)
        return -1;
    strcpy(copy, url);
    /* Drop any forward entries when navigating from the middle of history. */
    for (i = h->index + 1; i < h->count; i++)
        free(h->items[i]);
    if (h->index >= 0 && h->index + 1 < h->count)
        h->count = h->index + 1;
    if (h->count == h->cap) {
        ncap = h->cap > 0 ? h->cap * 2 : 16;
        grown = (char **)realloc(h->items, (size_t)ncap * sizeof(char *));
        if (grown == (char **)0) {
            free(copy);
            return -1;
        }
        h->items = grown;
        h->cap = ncap;
    }
    h->items[h->count++] = copy;
    h->index = h->count - 1;
    return 0;
}

static int fc_win_hist_back(fc_win_history *h) {
    if (h->index > 0) {
        h->index--;
        return 0;
    }
    return -1;
}

static int fc_win_hist_forward(fc_win_history *h) {
    if (h->index + 1 < h->count) {
        h->index++;
        return 0;
    }
    return -1;
}

static int fc_win_has_scheme(const char *s) {
    const char *p = s;
    if (p == (const char *)0 || *p == '\0')
        return 0;
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')))
        return 0;
    p++;
    while (*p != '\0') {
        if (*p == ':')
            return 1;
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.'))
            return 0;
        p++;
    }
    return 0;
}

/* Fold "." and ".." path segments; output is rooted at "/". */
static void fc_win_normalize_path(const char *in, char *out, uint32_t cap) {
    const char *starts[256];
    int lens[256];
    int n = 0;
    const char *p = in;
    int i;
    uint32_t pos = 0;
    while (*p != '\0') {
        const char *s;
        int len;
        while (*p == '/')
            p++;
        if (*p == '\0')
            break;
        s = p;
        while (*p != '\0' && *p != '/')
            p++;
        len = (int)(p - s);
        if (len == 1 && s[0] == '.')
            continue;
        if (len == 2 && s[0] == '.' && s[1] == '.') {
            if (n > 0)
                n--;
            continue;
        }
        if (n < 256) {
            starts[n] = s;
            lens[n] = len;
            n++;
        }
    }
    if (cap == 0u)
        return;
    out[0] = '\0';
    if (n == 0) {
        if (cap > 1u) {
            out[0] = '/';
            out[1] = '\0';
        }
        return;
    }
    for (i = 0; i < n; i++) {
        if (pos + 1u + (uint32_t)lens[i] + 1u > cap)
            break;
        out[pos++] = '/';
        memcpy(out + pos, starts[i], (size_t)lens[i]);
        pos += (uint32_t)lens[i];
    }
    out[pos] = '\0';
}

/* Resolve an href against the current page URL (remote URL or local file
 * path).  Returns 0 on success. */
static int fc_win_resolve_href(const char *base, const char *href, char *out, uint32_t cap) {
    char joined[4096];
    const char *slash;
    const char *hash;
    size_t dlen;
    size_t blen;
    if (out == (char *)0 || cap == 0u || href == (const char *)0)
        return -1;
    out[0] = '\0';
    if (href[0] == '\0') {
        if (base == (const char *)0)
            return -1;
        if (strlen(base) + 1u > cap)
            return -1;
        strcpy(out, base);
        return 0;
    }
    if (href[0] == '#') {
        if (base == (const char *)0)
            return -1;
        hash = strchr(base, '#');
        blen = hash != (const char *)0 ? (size_t)(hash - base) : strlen(base);
        if (blen + 1u > cap)
            return -1;
        memcpy(out, base, blen);
        out[blen] = '\0';
        return 0;
    }
    if (fc_win_has_scheme(href)) {
        if (base != (const char *)0 && fc_net_resolve_url(base, href, out, cap) == 0)
            return 0;
        if (strlen(href) + 1u > cap)
            return -1;
        strcpy(out, href);
        return 0;
    }
    if (base != (const char *)0 && fc_net_is_url(base)) {
        if (fc_net_resolve_url(base, href, out, cap) == 0)
            return 0;
    }
    if (href[0] == '/') {
        fc_win_normalize_path(href, out, cap);
        return 0;
    }
    slash = base != (const char *)0 ? strrchr(base, '/') : (const char *)0;
    if (slash == (const char *)0) {
        if (strlen(href) + 1u > cap)
            return -1;
        strcpy(out, href);
        return 0;
    }
    dlen = (size_t)(slash - base) + 1u;
    if (dlen + strlen(href) + 1u > sizeof(joined))
        return -1;
    memcpy(joined, base, dlen);
    strcpy(joined + dlen, href);
    joined[dlen + strlen(href)] = '\0';
    fc_win_normalize_path(joined, out, cap);
    return 0;
}

static int fc_win_link_allowed(const char *href) {
    const char *p;
    if (href == (const char *)0 || href[0] == '\0' || href[0] == '#')
        return 0;
    p = href;
    while (*p != '\0' && *p != ':')
        p++;
    if (*p != ':')
        return 1;
    {
        size_t n = (size_t)(p - href);
        if (n == 10 && strncmp(href, "javascript", 10) == 0)
            return 0;
        if (n == 6 && strncmp(href, "mailto", 6) == 0)
            return 0;
        if (n == 3 && strncmp(href, "tel", 3) == 0)
            return 0;
    }
    return 1;
}

/* Toolbar geometry: Back, Forward, Reload, Home buttons then the URL bar. */
static void fc_win_chrome_layout(int win_w, int toolbar_h, fc_rect *out) {
    float y = 7.0f;
    float h = (float)(toolbar_h - 14);
    float x = 8.0f;
    float gap = 6.0f;
    float uw;
    if (h < 16.0f)
        h = 16.0f;
    out[FC_WB_BACK] = fc_rect_make(x, y, 50.0f, h);
    x += 50.0f + gap;
    out[FC_WB_FORWARD] = fc_rect_make(x, y, 64.0f, h);
    x += 64.0f + gap;
    out[FC_WB_RELOAD] = fc_rect_make(x, y, 60.0f, h);
    x += 60.0f + gap;
    out[FC_WB_HOME] = fc_rect_make(x, y, 50.0f, h);
    x += 50.0f + 8.0f;
    uw = (float)win_w - x - 8.0f;
    if (uw < 40.0f)
        uw = 40.0f;
    out[FC_WB_URL] = fc_rect_make(x, y, uw, h);
}

static int fc_win_chrome_hit(const fc_rect *rects, float x, float y) {
    int i;
    for (i = 0; i < FC_WB_COUNT; i++) {
        if (fc_rect_contains(&rects[i], x, y))
            return i;
    }
    return -1;
}

/* URL bar text editing helpers. */
static void fc_win_edit_insert(char *buf, uint32_t cap, int *cursor, int *select_all,
                               const char *text) {
    size_t l;
    size_t tl;
    if (buf == (char *)0 || cursor == (int *)0 || select_all == (int *)0 || text == (const char *)0)
        return;
    if (*select_all != 0) {
        buf[0] = '\0';
        *cursor = 0;
        *select_all = 0;
    }
    l = strlen(buf);
    if (*cursor > (int)l)
        *cursor = (int)l;
    if (*cursor < 0)
        *cursor = 0;
    tl = strlen(text);
    if (tl == 0u)
        return;
    if (l + tl + 1u > cap)
        tl = cap - 1u - l;
    if (tl == 0u)
        return;
    memmove(buf + *cursor + tl, buf + *cursor, l - (size_t)*cursor + 1u);
    memcpy(buf + *cursor, text, tl);
    *cursor += (int)tl;
}

static void fc_win_edit_backspace(char *buf, int *cursor, int select_all) {
    int i;
    size_t l;
    if (buf == (char *)0 || cursor == (int *)0)
        return;
    if (select_all != 0) {
        buf[0] = '\0';
        *cursor = 0;
        return;
    }
    l = strlen(buf);
    if (*cursor <= 0) {
        *cursor = 0;
        return;
    }
    if (*cursor > (int)l)
        *cursor = (int)l;
    i = *cursor - 1;
    while (i > 0 && ((unsigned char)buf[i] & 0xC0u) == 0x80u)
        i--;
    memmove(buf + i, buf + *cursor, l - (size_t)*cursor + 1u);
    *cursor = i;
}

static void fc_win_edit_left(const char *buf, int *cursor) {
    int i;
    if (buf == (const char *)0 || cursor == (int *)0)
        return;
    i = *cursor;
    if (i <= 0)
        return;
    i--;
    while (i > 0 && ((unsigned char)buf[i] & 0xC0u) == 0x80u)
        i--;
    *cursor = i;
}

static void fc_win_edit_right(const char *buf, int *cursor) {
    int i;
    size_t l;
    if (buf == (const char *)0 || cursor == (int *)0)
        return;
    l = strlen(buf);
    i = *cursor;
    if (i < 0)
        i = 0;
    if ((size_t)i >= l)
        return;
    i++;
    while ((size_t)i < l && ((unsigned char)buf[i] & 0xC0u) == 0x80u)
        i++;
    *cursor = i;
}

/* ------------------------------------------------------------------ */
/* page fetch + build                                                 */
/* ------------------------------------------------------------------ */

static int fc_win_fetch_method(const char *url, const char * CPLUS_NULLABLE method,
                               const unsigned char * CPLUS_NULLABLE body, uint32_t body_len,
                               unsigned char **out, uint32_t *out_len) {
    unsigned char * CPLUS_NULLABLE result = (unsigned char * CPLUS_NULLABLE)0;
    uint32_t result_len = 0u;
    *out = (unsigned char *)0;
    *out_len = 0u;
    if (url == (const char *)0 || url[0] == '\0')
        return -1;
    if (fc_net_is_url(url)) {
        fc_net_opts nopts;
        fc_http_response resp;
        unsigned char *copy;
        int frc;
        fc_net_opts_default(&nopts);
        memset(&resp, 0, sizeof(resp));
        if (method != (const char *)0 && strcmp(method, "GET") != 0 && body != (const unsigned char *)0)
            frc = fc_net_fetch_method(url, &nopts, (fc_cookie_jar *)0, method, body, body_len, &resp);
        else
            frc = fc_net_fetch(url, &nopts, (fc_cookie_jar *)0, &resp);
        if (frc != 0) {
            fprintf(stderr, "cplus-browser: failed to fetch %s\n", url);
            return -1;
        }
        if (resp.status >= 400 || resp.status == 0) {
            fprintf(stderr, "cplus-browser: failed to fetch %s (HTTP %d)\n", url, resp.status);
            fc_net_response_drop(&resp);
            return -1;
        }
        if (resp.body == (unsigned char *)0 || resp.body_len == 0u) {
            fprintf(stderr, "cplus-browser: empty response from %s (HTTP %d)\n", url, resp.status);
            fc_net_response_drop(&resp);
            return -1;
        }
        {
            uint32_t body_len = resp.body_len;
            copy = (unsigned char *)malloc((size_t)body_len);
            if (copy == (unsigned char *)0) {
                fc_net_response_drop(&resp);
                return -1;
            }
            memcpy(copy, resp.body, (size_t)body_len);
            fc_net_response_drop(&resp);
            *out = copy;
            *out_len = body_len;
        }
        return 0;
    }
    if (fc_net_read_file(url, &result, &result_len) != 0 || result == (unsigned char *)0) {
        fprintf(stderr, "error: failed to read %s\n", url);
        return -1;
    }
    if (result_len == 0u) {
        fprintf(stderr, "error: empty input file %s\n", url);
        free(result);
        return -1;
    }
    *out = result;
    *out_len = result_len;
    return 0;
}

static int fc_win_fetch(const char *url, unsigned char **out, uint32_t *out_len) {
    return fc_win_fetch_method(url, "GET", (const unsigned char *)0, 0u, out, out_len);
}

static int fc_win_is_svg(const unsigned char *bytes, uint32_t len) {
    uint32_t i = 0u;
    uint32_t n;
    while (i < len && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' ||
                       bytes[i] == '\n' || bytes[i] == 0xEF || bytes[i] == 0xBB ||
                       bytes[i] == 0xBF))
        i++;
    n = len - i;
    if (n >= 5u && memcmp(bytes + i, "<?xml", 5u) == 0)
        return 1;
    if (n >= 4u && bytes[i] == '<' && (bytes[i + 1] == 's' || bytes[i + 1] == 'S') &&
        (bytes[i + 2] == 'v' || bytes[i + 2] == 'V') &&
        (bytes[i + 3] == 'g' || bytes[i + 3] == 'G'))
        return 1;
    return 0;
}

/* Wrap a standalone SVG document in an HTML shell so the normal pipeline
 * (which paints inline <svg> boxes) renders it. */
static unsigned char * CPLUS_NULLABLE fc_win_svg_wrap(const unsigned char *bytes, uint32_t len, uint32_t *out_len) {
    const char *pre = "<!doctype html><html><body>";
    const char *post = "</body></html>";
    uint32_t start = 0u;
    uint32_t i = 0u;
    uint32_t plen = (uint32_t)strlen(pre);
    uint32_t slen = (uint32_t)strlen(post);
    unsigned char * CPLUS_NULLABLE buf;
    while (i < len && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n'))
        i++;
    if (i + 5u <= len && memcmp(bytes + i, "<?xml", 5u) == 0) {
        uint32_t j = i;
        while (j + 1u < len && !(bytes[j] == '?' && bytes[j + 1u] == '>'))
            j++;
        if (j + 1u < len)
            start = j + 2u;
    } else {
        start = i;
    }
    buf = (unsigned char *)malloc((size_t)plen + (size_t)(len - start) + (size_t)slen + 1u);
    if (buf == (unsigned char *)0)
        return (unsigned char *)0;
    memcpy(buf, pre, plen);
    if (len > start)
        memcpy(buf + plen, bytes + start, (size_t)(len - start));
    memcpy(buf + plen + (len - start), post, slen);
    buf[plen + (len - start) + slen] = '\0';
    *out_len = plen + (len - start) + slen;
    return buf;
}

static void fc_win_drop_page(fc_window *win) {
    FCIntern *fc_ref_0 = &win->intern;
    if (win->forms != (fc_form_state *)0) {
        fc_forms_drop(win->forms);
        win->forms = (fc_form_state *)0;
    }
    if (win->subres != (fc_subres_ctx *)0) {
        fc_fonts_flush_aliases();
        fc_subres_drop(cplus_move(win->subres));
        win->subres = (fc_subres_ctx *)0;
    }
    if (win->canvas_ready) {
        fc_canvas_drop(&win->canvas);
        win->canvas_ready = 0;
    }
    if (win->layout_ready) {
        fc_layout_drop(&win->layout);
        win->layout_ready = 0;
    }
    if (win->styles_ready) {
        fc_style_drop(&win->styles);
        win->styles_ready = 0;
    }
    if (win->sheet_ready) {
        fc_css_drop(&win->sheet);
        win->sheet_ready = 0;
    }
#ifdef FC_HAVE_BINDINGS
    if (win->js_ready) {
        fc_bindings_detach(&win->bctx);
        if (win->jsvm != (fc_js_vm *)0)
            fc_js_vm_drop(win->jsvm);
        win->jsvm = (fc_js_vm *)0;
        win->js_ready = 0;
    }
#endif
    if (win->dom_ready) {
        fc_dom_drop(&win->doc);
        win->dom_ready = 0;
    }
    if (win->intern_ready) {
        fc_ref_0->drop();
        win->intern_ready = 0;
    }
    win->link_count = 0;
}

static void fc_win_add_link(fc_window *win, float x, float y, float w, float h, const char *href) {
    fc_win_link *grown;
    fc_win_link *l;
    int ncap;
    if (win->link_count == win->link_cap) {
        ncap = win->link_cap > 0 ? win->link_cap * 2 : 16;
        grown = (fc_win_link *)realloc(win->links, (size_t)ncap * sizeof(fc_win_link));
        if (grown == (fc_win_link *)0)
            return;
        win->links = grown;
        win->link_cap = ncap;
    }
    l = &win->links[win->link_count++];
    l->x = x;
    l->y = y;
    l->w = w;
    l->h = h;
    snprintf(l->href, sizeof(l->href), "%s", href);
    l->href[sizeof(l->href) - 1u] = '\0';
}

static void fc_win_walk_links(fc_window *win, fc_box_id id) {
    const fc_box *b;
    fc_box_id child;
    if (id == FC_NONE_ID)
        return;
    b = fc_layout_box(&win->layout, id);
    if (b == (const fc_box *)0)
        return;
    if (b->node != FC_NONE_ID) {
        const char *tag = fc_dom_tag(&win->doc, b->node);
        if (tag != (const char *)0 && strcmp(tag, "a") == 0 && b->w > 0.0f && b->h > 0.0f) {
            const char *href = fc_dom_get_attr(&win->doc, b->node, "href");
            if (fc_win_link_allowed(href)) {
                char resolved[FC_WIN_URL_CAP];
                if (fc_win_resolve_href(win->url, href, resolved, sizeof(resolved)) == 0 &&
                    resolved[0] != '\0')
                    fc_win_add_link(win, b->x, b->y, b->w, b->h, resolved);
            }
        }
    }
    child = b->first_child;
    while (child != FC_NONE_ID) {
        const fc_box *cb = fc_layout_box(&win->layout, child);
        fc_box_id next;
        if (cb == (const fc_box *)0)
            break;
        next = cb->next_sibling;
        fc_win_walk_links(win, child);
        child = next;
    }
}

static void fc_win_collect_links(fc_window *win) {
    win->link_count = 0;
    if (!win->layout_ready || win->layout.root == FC_NONE_ID)
        return;
    fc_win_walk_links(win, win->layout.root);
}

static int fc_win_render_pipeline(fc_window *win) {
    int vp_h = fc_win_viewport_h(win);
    char * CPLUS_NULLABLE css = (char *)0;
    uint32_t css_len = 0u;
    uint32_t sub_len = 0u;
    char * CPLUS_NULLABLE sub_css = (char *)0;
    uint32_t cap;
    uint32_t n;
    float content_h;
    uint32_t canvas_h;
    fc_paint_ctx pctx;
    int standards = 0;
    if (win->subres != (fc_subres_ctx *)0) {
        fc_fonts_flush_aliases();
        fc_subres_drop(cplus_move(win->subres));
        win->subres = (fc_subres_ctx *)0;
    }
    if (win->canvas_ready) { fc_canvas_drop(&win->canvas); win->canvas_ready = 0; }
    if (win->layout_ready) { fc_layout_drop(&win->layout); win->layout_ready = 0; }
    if (win->styles_ready) { fc_style_drop(&win->styles); win->styles_ready = 0; }
    if (win->sheet_ready) { fc_css_drop(&win->sheet); win->sheet_ready = 0; }
#ifdef FC_HAVE_SUBRES
    win->subres = fc_subres_create((uint32_t)win->win_w, (uint32_t)vp_h);
    if (win->subres == (fc_subres_ctx *)0)
        return -1;
    if (fc_subres_collect_css(win->subres, &win->doc, win->url, &sub_css, &sub_len) != 0 ||
        sub_css == (char *)0)
        return -1;
    css = sub_css;
    css_len = sub_len;
    cap = sub_len + 1u;
    n = sub_len;
#else
    cap = 4096u;
    css = (char *)malloc(cap);
    if (css == (char *)0)
        return -1;
    n = fc_html_collect_style(&win->doc, css, cap);
    if (n >= cap) {
        free(css);
        cap = n + 1u;
        css = (char *)malloc(cap);
        if (css == (char *)0)
            return -1;
        n = fc_html_collect_style(&win->doc, css, cap);
        if (n >= cap)
            n = cap - 1u;
    }
    css[n] = '\0';
    css_len = n;
#endif
    standards = fc_style_doc_prefers_standards(&win->doc);
#ifdef FC_HAVE_SUBRES
    if (win->subres != (fc_subres_ctx *)0 && fc_subres_request_count(win->subres) > 0)
        standards = 1;
#endif
    memset(&win->sheet, 0, sizeof(win->sheet));
    memset(&win->styles, 0, sizeof(win->styles));
    memset(&win->layout, 0, sizeof(win->layout));
    fc_style_set_standards(standards);
    fc_css_set_debug_fidelity(standards == 0 ? 1 : 0);
    win->sheet_ready = 1;
    if (fc_css_parse(&win->sheet, &win->intern, css, css_len,
                     (uint32_t)win->win_w, (uint32_t)vp_h) != 0) {
        fprintf(stderr, "cplus-browser: CSS parse failed\n");
        free(css);
        return -1;
    }
    win->styles_ready = 1;
    if (fc_style_compute(&win->styles, &win->doc, &win->sheet, (const char *)0,
                         (uint32_t)win->win_w, (uint32_t)vp_h) != 0) {
        fprintf(stderr, "cplus-browser: style computation failed\n");
        free(css);
        return -1;
    }
#ifdef FC_HAVE_SUBRES
    if (win->subres != (fc_subres_ctx *)0) {
        fc_subres_prepare_images(win->subres, &win->doc,
                                 css != (char *)0 ? css : "", css_len);
        fc_subres_prepare_fonts(win->subres, css != (char *)0 ? css : "", css_len);
        if (win->fonts_ready)
            fc_subres_apply_fonts(win->subres, &win->fonts);
    }
#endif
    fc_layout_set_debug_fidelity(standards == 0 ? 1 : 0);
    fc_layout_set_standards(standards);
    win->layout_ready = 1;
    if (fc_layout_run(&win->layout, &win->doc, &win->styles,
                      (uint32_t)win->win_w, (uint32_t)vp_h, &win->intern) != 0) {
        fprintf(stderr, "cplus-browser: layout failed\n");
        free(css);
        return -1;
    }
    if (win->forms != (fc_form_state *)0)
        fc_forms_set_layout(win->forms, &win->layout);
    content_h = fc_layout_content_height(&win->layout);
    canvas_h = (uint32_t)vp_h;
    if (content_h > 0.0f) {
        uint32_t need = (uint32_t)(content_h + 0.5f);
        if (need > canvas_h)
            canvas_h = need;
    }
    if (canvas_h < 1u)
        canvas_h = 1u;
    if (canvas_h > FC_WIN_MAX_CANVAS_H)
        canvas_h = FC_WIN_MAX_CANVAS_H;
    memset(&win->canvas, 0, sizeof(win->canvas));
    if (fc_canvas_init(&win->canvas, (uint32_t)win->win_w, canvas_h, win->bg) != 0) {
        fprintf(stderr, "cplus-browser: failed to allocate %dx%u canvas\n", win->win_w, canvas_h);
        free(css);
        return -1;
    }
    win->canvas_ready = 1;
    memset(&pctx, 0, sizeof(pctx));
    pctx.doc = &win->doc;
    pctx.styles = &win->styles;
    pctx.layout = &win->layout;
    pctx.fonts = win->fonts_ready ? &win->fonts : (fc_font_db *)0;
#ifdef FC_HAVE_SUBRES
    pctx.images = win->subres != (fc_subres_ctx *)0 ? fc_subres_image_cache(win->subres) : (fc_image_cache *)0;
#else
    pctx.images = (fc_image_cache *)0;
#endif
    pctx.canvas = &win->canvas;
    if (fc_paint_render(&pctx) != 0)
        fprintf(stderr, "cplus-browser: paint failed\n");
    fc_win_collect_links(win);
#ifdef FC_HAVE_SUBRES
    if (sub_css != (char *)0)
        free(sub_css);
#else
    free(css);
#endif
    return 0;
}

static int fc_win_build(fc_window *win) {
    FCIntern *fc_ref_0 = &win->intern;
    const unsigned char *html_bytes = win->src;
    uint32_t html_len = win->src_len;
    unsigned char * CPLUS_NULLABLE wrapped = (unsigned char * CPLUS_NULLABLE)0;
    char * CPLUS_NULLABLE utf8 = (char * CPLUS_NULLABLE)0;
    uint32_t utf8_len = 0u;
    fc_html_error herr;
    int rc = -1;

    fc_win_drop_page(win);
    win->hover_link = -1;
    if (win->src == (unsigned char *)0 || win->src_len == 0u)
        return -1;
    if (fc_win_is_svg(win->src, win->src_len)) {
        wrapped = fc_win_svg_wrap(win->src, win->src_len, &html_len);
        if (wrapped == (unsigned char *)0)
            return -1;
        html_bytes = wrapped;
    }
    if (fc_ref_0->init() != 0) {
        fprintf(stderr, "cplus-browser: failed to initialise string intern table\n");
        goto done;
    }
    win->intern_ready = 1;
    if (fc_dom_init(&win->doc, &win->intern) != 0) {
        fprintf(stderr, "cplus-browser: failed to initialise DOM\n");
        goto done;
    }
    win->dom_ready = 1;
    if (fc_html_decode(html_bytes, html_len, (const char *)0, &utf8, &utf8_len) != 0) {
        fprintf(stderr, "cplus-browser: failed to decode HTML input\n");
        goto done;
    }
    memset(&herr, 0, sizeof(herr));
    if (fc_html_parse(&win->doc, (const unsigned char *)utf8, utf8_len,
                      (const char *)0, &herr) != 0) {
        fprintf(stderr, "cplus-browser: HTML parse failed at %u:%u: %s\n",
                herr.line, herr.column,
                herr.message != (const char *)0 ? herr.message : "parse error");
        goto done;
    }
#ifdef FC_HAVE_BINDINGS
    {
        fc_js_vm *jsvm = fc_js_vm_new((fc_js_host *)0);
        if (jsvm != (fc_js_vm *)0) {
            memset(&win->bctx, 0, sizeof(win->bctx));
            win->bctx.vm = jsvm;
            win->bctx.doc = &win->doc;
            win->bctx.intern = &win->intern;
            win->bctx.base_url = win->url;
            fc_net_opts_default(&win->bctx.net_opts);
            if (fc_bindings_attach(&win->bctx) == 0) {
                win->jsvm = jsvm;
                win->js_ready = 1;
                fc_bindings_run_document_scripts(&win->bctx);
            } else {
                fc_js_vm_drop(jsvm);
            }
        }
    }
#endif
    win->forms = fc_forms_new(&win->doc);
    if (fc_win_render_pipeline(win) != 0)
        goto done;
    rc = 0;
done:
    if (wrapped != (unsigned char *)0)
        free(wrapped);
    if (utf8 != (char *)0)
        free(utf8);
    return rc;
}

static void fc_win_sync_url_text(fc_window *win) {
    if (win->url_edit != 0)
        return;
    snprintf(win->url_text, sizeof(win->url_text), "%s", win->url);
    win->url_text[sizeof(win->url_text) - 1u] = '\0';
    win->url_cursor = (int)strlen(win->url_text);
}

static void fc_win_update_title(fc_window *win) {
    char title[FC_WIN_URL_CAP + 64];
    if (win->sdl == (void *)0)
        return;
    if (win->url[0] != '\0')
        snprintf(title, sizeof(title), "cplus-browser — %s", win->url);
    else if (win->initial_title[0] != '\0')
        snprintf(title, sizeof(title), "%s", win->initial_title);
    else
        snprintf(title, sizeof(title), "cplus-browser");
    title[sizeof(title) - 1u] = '\0';
    fc_sdl_window_set_title(win->sdl, title);
}

static int fc_win_load_method(fc_window *win, const char *url, int push_history,
                              const char * CPLUS_NULLABLE method,
                              const unsigned char * CPLUS_NULLABLE body,
                              uint32_t body_len) {
    unsigned char * CPLUS_NULLABLE bytes = (unsigned char * CPLUS_NULLABLE)0;
    uint32_t len = 0u;
    char target[FC_WIN_URL_CAP];
    if (url == (const char *)0 || url[0] == '\0')
        return -1;
    snprintf(target, sizeof(target), "%s", url);
    target[sizeof(target) - 1u] = '\0';
    if (fc_win_fetch_method(target, method, body, body_len, &bytes, &len) != 0)
        return -1;
    if (win->src != (unsigned char *)0)
        free(win->src);
    win->src = bytes;
    win->src_len = len;
    strcpy(win->url, target);
    if (push_history)
        fc_win_hist_push(&win->history, win->url);
    if (fc_win_build(win) != 0)
        fprintf(stderr, "cplus-browser: failed to render %s\n", win->url);
    win->scroll_y = 0;
    win->hover_link = -1;
    win->hover_button = -1;
    fc_win_sync_url_text(win);
    fc_win_update_title(win);
    win->dirty = 1;
    return 0;
}

static int fc_win_load(fc_window *win, const char *url, int push_history) {
    return fc_win_load_method(win, url, push_history, "GET",
                              (const unsigned char *)0, 0u);
}

static int fc_win_repaint_page(fc_window *win) {
    fc_paint_ctx pctx;
    if (win == (fc_window *)0 || win->canvas_ready == 0 ||
        win->layout_ready == 0 || win->styles_ready == 0)
        return -1;
    fc_canvas_clear(&win->canvas, win->bg);
    memset(&pctx, 0, sizeof(pctx));
    pctx.doc = &win->doc;
    pctx.styles = &win->styles;
    pctx.layout = &win->layout;
    pctx.fonts = win->fonts_ready ? &win->fonts : (fc_font_db *)0;
#ifdef FC_HAVE_SUBRES
    pctx.images = win->subres != (fc_subres_ctx *)0 ? fc_subres_image_cache(win->subres) : (fc_image_cache *)0;
#else
    pctx.images = (fc_image_cache *)0;
#endif
    pctx.canvas = &win->canvas;
    if (fc_paint_render(&pctx) != 0)
        return -1;
    win->dirty = 1;
    return 0;
}

static int fc_win_box_walk(const fc_layout *lay, fc_box_id id, uint32_t node,
                           fc_rect *out) {
    const fc_box *b;
    fc_box_id cur;
    if (id == FC_NONE_ID)
        return 0;
    b = fc_layout_box(lay, id);
    if (b == (const fc_box *)0)
        return 0;
    if (b->node == node && b->w > 0.0f && b->h > 0.0f) {
        out->x = b->x;
        out->y = b->y;
        out->w = b->w;
        out->h = b->h;
        return 1;
    }
    cur = b->first_child;
    while (cur != FC_NONE_ID) {
        const fc_box *cb = fc_layout_box(lay, cur);
        fc_box_id next;
        if (cb == (const fc_box *)0)
            break;
        next = cb->next_sibling;
        if (fc_win_box_walk(lay, cur, node, out))
            return 1;
        cur = next;
    }
    return 0;
}

static int fc_win_box_for_node(const fc_window *win, uint32_t node, fc_rect *out) {
    if (win->layout_ready == 0 || win->layout.root == FC_NONE_ID || node == FC_NONE_ID)
        return 0;
    return fc_win_box_walk(&win->layout, win->layout.root, node, out);
}

static void fc_win_control_walk(const fc_window *win, fc_box_id id, float x,
                                float y, uint32_t *matched) {
    const fc_box *b;
    fc_box_id cur;
    if (id == FC_NONE_ID)
        return;
    b = fc_layout_box(&win->layout, id);
    if (b == (const fc_box *)0)
        return;
    if (b->node != FC_NONE_ID && b->w > 0.0f && b->h > 0.0f &&
        x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) {
        const char *tag = fc_dom_tag(&win->doc, b->node);
        if (tag != (const char *)0 &&
            (strcmp(tag, "input") == 0 || strcmp(tag, "textarea") == 0 ||
             strcmp(tag, "select") == 0 || strcmp(tag, "button") == 0))
            *matched = b->node;
    }
    cur = b->first_child;
    while (cur != FC_NONE_ID) {
        const fc_box *cb = fc_layout_box(&win->layout, cur);
        fc_box_id next;
        if (cb == (const fc_box *)0)
            break;
        next = cb->next_sibling;
        fc_win_control_walk(win, cur, x, y, matched);
        cur = next;
    }
}

static uint32_t fc_win_control_at(const fc_window *win, float x, float y) {
    uint32_t matched = FC_NONE_ID;
    if (win->layout_ready == 0 || win->layout.root == FC_NONE_ID)
        return FC_NONE_ID;
    if (win->forms == (fc_form_state *)0)
        return FC_NONE_ID;
    fc_win_control_walk(win, win->layout.root, x, y, &matched);
    return matched;
}

static int fc_win_is_method(const char *method, const char *want) {
    int i;
    if (method == (const char *)0)
        return 0;
    for (i = 0; method[i] != '\0' && want[i] != '\0'; i++) {
        char a = method[i];
        char b = want[i];
        if (a >= 'A' && a <= 'Z')
            a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = (char)(b - 'A' + 'a');
        if (a != b)
            return 0;
    }
    return method[i] == '\0' && want[i] == '\0';
}

/* Resolve a form action against the current page URL and append the encoded
 * query for GET submissions. */
static int fc_win_submit_url(const char *base, const char *action,
                             const char *query, char *out, uint32_t cap) {
    char resolved[FC_WIN_URL_CAP];
    uint32_t n;
    uint32_t qn;
    char sep;
    if (out == (char *)0 || cap == 0u)
        return -1;
    out[0] = '\0';
    if (action == (const char *)0 || action[0] == '\0')
        action = base;
    if (fc_win_resolve_href(base, action, resolved, (uint32_t)sizeof(resolved)) != 0)
        return -1;
    n = (uint32_t)strlen(resolved);
    if (query == (const char *)0 || query[0] == '\0') {
        if (n + 1u > cap)
            return -1;
        strcpy(out, resolved);
        return 0;
    }
    sep = strchr(resolved, '?') != (const char *)0 ? '&' : '?';
    qn = (uint32_t)strlen(query);
    if (n + 1u + qn + 1u > cap)
        return -1;
    memcpy(out, resolved, n);
    out[n] = sep;
    memcpy(out + n + 1u, query, qn);
    out[n + 1u + qn] = '\0';
    return 0;
}

static int fc_win_do_submit(fc_window *win, uint32_t node) {
    char body[8192];
    char target[FC_WIN_URL_CAP * 2];
    uint32_t form;
    const char * CPLUS_NULLABLE action;
    const char * CPLUS_NULLABLE method;
    int n;
    if (win->forms == (fc_form_state *)0 || !win->dom_ready)
        return -1;
    n = fc_forms_submit(win->forms, node, body, (uint32_t)sizeof(body));
    if (n < 0)
        return -1;
    form = fc_forms_form_of(win->forms, node);
    action = (const char *)0;
    method = (const char *)0;
    if (form != FC_NONE_ID) {
        action = fc_dom_get_attr(&win->doc, form, "action");
        method = fc_dom_get_attr(&win->doc, form, "method");
    }
    if (fc_win_is_method(method, "post")) {
        char resolved[FC_WIN_URL_CAP];
        if (action == (const char *)0 || action[0] == '\0')
            action = win->url;
        if (fc_win_resolve_href(win->url, action, resolved, (uint32_t)sizeof(resolved)) != 0)
            return -1;
        /* JS submit dispatch: the bindings layer exposes no event hook yet,
         * so submit event delivery is skipped gracefully. */
        return fc_win_load_method(win, resolved, 1, "POST",
                                  (const unsigned char *)body, (uint32_t)n);
    }
    if (fc_win_submit_url(win->url, action, body, target, (uint32_t)sizeof(target)) != 0)
        return -1;
    return fc_win_load(win, target, 1);
}

static void fc_win_apply_forms_action(fc_window *win) {
    uint32_t sn;
    if (win->forms == (fc_form_state *)0)
        return;
    sn = fc_forms_take_submit(win->forms);
    if (sn != FC_NONE_ID) {
        fc_win_do_submit(win, sn);
        fc_forms_take_activate(win->forms);
        return;
    }
    fc_forms_take_activate(win->forms);
}

static int fc_win_reload_now(fc_window *win) {
    if (win->url[0] == '\0')
        return -1;
    return fc_win_load(win, win->url, 0);
}

static int fc_win_back_now(fc_window *win) {
    int target = win->history.index - 1;
    char url[FC_WIN_URL_CAP];
    if (target < 0 || target >= win->history.count)
        return -1;
    strcpy(url, win->history.items[target]);
    if (fc_win_load(win, url, 0) != 0)
        return -1;
    win->history.index = target;
    return 0;
}

static int fc_win_forward_now(fc_window *win) {
    int target = win->history.index + 1;
    char url[FC_WIN_URL_CAP];
    if (target < 0 || target >= win->history.count)
        return -1;
    strcpy(url, win->history.items[target]);
    if (fc_win_load(win, url, 0) != 0)
        return -1;
    win->history.index = target;
    return 0;
}

static void fc_win_go_home(fc_window *win) {
    if (win->home_url[0] == '\0')
        return;
    if (strcmp(win->home_url, win->url) == 0)
        fc_win_reload_now(win);
    else
        fc_win_load(win, win->home_url, 1);
}

static void fc_win_scroll_by(fc_window *win, int dy) {
    int content_h = win->canvas_ready ? (int)win->canvas.height : 0;
    int y = fc_win_clamp_scroll(win->scroll_y + dy, content_h, fc_win_viewport_h(win));
    if (y != win->scroll_y) {
        win->scroll_y = y;
        win->dirty = 1;
    }
}

/* ------------------------------------------------------------------ */
/* chrome drawing + present                                           */
/* ------------------------------------------------------------------ */

static void fc_win_focus_url(fc_window *win) {
    win->url_edit = 1;
    win->url_select_all = 1;
    snprintf(win->url_text, sizeof(win->url_text), "%s", win->url);
    win->url_text[sizeof(win->url_text) - 1u] = '\0';
    win->url_cursor = (int)strlen(win->url_text);
    fc_sdl_window_text_input(win->sdl, 1);
    win->dirty = 1;
}

static void fc_win_blur_url(fc_window *win) {
    win->url_edit = 0;
    win->url_select_all = 0;
    fc_sdl_window_text_input(win->sdl, 0);
    fc_win_sync_url_text(win);
    win->dirty = 1;
}

static void fc_win_commit_url(fc_window *win) {
    char target[FC_WIN_URL_CAP];
    size_t n;
    size_t i;
    snprintf(target, sizeof(target), "%s", win->url_text);
    target[sizeof(target) - 1u] = '\0';
    n = strlen(target);
    while (n > 0 && (target[n - 1] == ' ' || target[n - 1] == '\t' ||
                     target[n - 1] == '\r' || target[n - 1] == '\n'))
        target[--n] = '\0';
    i = 0u;
    while (target[i] == ' ' || target[i] == '\t')
        i++;
    if (i > 0u)
        memmove(target, target + i, n - i + 1u);
    win->url_edit = 0;
    win->url_select_all = 0;
    win->hover_link = -1;
    fc_sdl_window_text_input(win->sdl, 0);
    if (target[0] != '\0')
        fc_win_load(win, target, 1);
    fc_win_sync_url_text(win);
    win->dirty = 1;
}

static fc_color fc_win_rgba(int r, int g, int b, int a) {
    fc_color c;
    c.r = (float)r / 255.0f;
    c.g = (float)g / 255.0f;
    c.b = (float)b / 255.0f;
    c.a = (float)a / 255.0f;
    return c;
}

static void fc_win_draw_text(fc_window *win, fc_canvas *c, fc_font_id font, float px,
                             float x, float baseline, float max_x, fc_color color,
                             const char *text) {
    fc_glyph_id gids[512];
    float adv[512];
    uint32_t count = 0u;
    uint32_t i;
    uint32_t len;
    float pen = x;
    if (font == 0 || win->fonts_ready == 0 || text == (const char *)0)
        return;
    len = (uint32_t)strlen(text);
    if (len == 0u)
        return;
    if (fc_fonts_shape(&win->fonts, font, px, text, len, gids, adv, 512u, &count) != 0)
        return;
    for (i = 0u; i < count; i++) {
        fc_glyph_bitmap bmp;
        if (pen >= max_x)
            break;
        memset(&bmp, 0, sizeof(bmp));
        if (fc_fonts_glyph(&win->fonts, font, gids[i], px, &bmp) == 0) {
            if (bmp.alpha != (unsigned char *)0 && bmp.w > 0u && bmp.h > 0u) {
                fc_canvas_draw_alpha(c, (int32_t)(pen + (float)bmp.left),
                                     (int32_t)(baseline + (float)bmp.top),
                                     bmp.w, bmp.h, bmp.alpha, color);
            }
            fc_fonts_bitmap_drop(&bmp);
        }
        pen += adv[i];
    }
}

static float fc_win_measure_text(fc_window *win, fc_font_id font, float px, const char *text) {
    if (font == 0 || win->fonts_ready == 0 || text == (const char *)0)
        return 0.0f;
    return fc_fonts_measure(&win->fonts, font, px, text, (uint32_t)strlen(text));
}

static float fc_win_measure_prefix(fc_window *win, const char *text, int n) {
    char tmp[FC_WIN_URL_CAP];
    size_t l = strlen(text);
    if (n < 0)
        n = 0;
    if ((size_t)n > l)
        n = (int)l;
    if ((size_t)n >= sizeof(tmp))
        n = (int)(sizeof(tmp) - 1u);
    memcpy(tmp, text, (size_t)n);
    tmp[n] = '\0';
    return fc_win_measure_text(win, win->ui_font, 13.0f, tmp);
}

static void fc_win_draw_chrome(fc_window *win) {
    fc_canvas *c = &win->ui;
    fc_rect rects[FC_WB_COUNT];
    fc_rect r;
    static const char *labels[4] = {"Back", "Forward", "Reload", "Home"};
    fc_color text_col = fc_win_rgba(32, 33, 36, 255);
    fc_color dim_col = fc_win_rgba(154, 160, 166, 255);
    fc_color btn_bg = fc_win_rgba(247, 248, 250, 255);
    fc_color btn_hover = fc_win_rgba(220, 225, 230, 255);
    fc_color btn_border = fc_win_rgba(196, 201, 207, 255);
    fc_color field_focus = fc_win_rgba(26, 115, 232, 255);
    fc_color status_col = fc_win_rgba(60, 64, 67, 255);
    int i;
    int w = win->win_w;
    int h = win->win_h;
    int vp_bottom = h - win->status_h;
    int back_ok = win->history.index > 0;
    int fwd_ok = win->history.index + 1 < win->history.count;
    float btn_px = 12.5f;
    float field_px = 13.0f;
    float status_px = 11.5f;

    /* toolbar background */
    r = fc_rect_make(0.0f, 0.0f, (float)w, (float)win->toolbar_h);
    fc_canvas_fill_rect(c, &r, fc_win_rgba(237, 240, 243, 255));
    r = fc_rect_make(0.0f, (float)(win->toolbar_h - 1), (float)w, 1.0f);
    fc_canvas_fill_rect(c, &r, fc_win_rgba(203, 208, 213, 255));

    /* nav buttons */
    fc_win_chrome_layout(w, win->toolbar_h, rects);
    for (i = FC_WB_BACK; i <= FC_WB_HOME; i++) {
        int disabled = (i == FC_WB_BACK && back_ok == 0) ||
                       (i == FC_WB_FORWARD && fwd_ok == 0);
        fc_color bg = (win->hover_button == i && disabled == 0) ? btn_hover : btn_bg;
        float tw;
        float tx;
        float baseline;
        fc_canvas_fill_round_rect(c, &rects[i], 5.0f, bg);
        fc_canvas_stroke_rect(c, &rects[i], 1.0f, btn_border);
        tw = fc_win_measure_text(win, win->ui_font, btn_px, labels[i]);
        tx = rects[i].x + (rects[i].w - tw) * 0.5f;
        baseline = rects[i].y + rects[i].h * 0.5f + btn_px * 0.36f;
        fc_win_draw_text(win, c, win->ui_font, btn_px, tx, baseline,
                         rects[i].x + rects[i].w, disabled != 0 ? dim_col : text_col,
                         labels[i]);
    }

    /* URL field */
    {
        fc_rect field = rects[FC_WB_URL];
        const char *shown = win->url_edit != 0 ? win->url_text : win->url;
        float text_x = field.x + 9.0f;
        float max_x = field.x + field.w - 8.0f;
        float baseline = field.y + field.h * 0.5f + field_px * 0.36f;
        fc_color border = win->url_edit != 0 ? field_focus : btn_border;
        fc_canvas_fill_round_rect(c, &field, 5.0f, fc_win_rgba(255, 255, 255, 255));
        fc_canvas_stroke_rect(c, &field, win->url_edit != 0 ? 2.0f : 1.0f, border);
        if (win->url_edit != 0 && win->url_select_all != 0) {
            float tw = fc_win_measure_text(win, win->ui_font, field_px, shown);
            fc_rect hi;
            if (tw > max_x - text_x)
                tw = max_x - text_x;
            if (tw < 0.0f)
                tw = 0.0f;
            hi = fc_rect_make(text_x - 2.0f, field.y + 4.0f, tw + 4.0f, field.h - 8.0f);
            fc_canvas_fill_rect(c, &hi, fc_win_rgba(179, 214, 255, 255));
        }
        fc_win_draw_text(win, c, win->ui_font, field_px, text_x, baseline, max_x,
                         win->url_edit != 0 ? text_col : fc_win_rgba(60, 64, 67, 255),
                         shown);
        if (win->url_edit != 0) {
            float cx = text_x + fc_win_measure_prefix(win, shown, win->url_cursor);
            fc_rect caret;
            if (cx > max_x)
                cx = max_x;
            caret = fc_rect_make(cx, field.y + 4.0f, 1.5f, field.h - 8.0f);
            fc_canvas_fill_rect(c, &caret, text_col);
        }
    }

    /* status bar */
    r = fc_rect_make(0.0f, (float)vp_bottom, (float)w, (float)win->status_h);
    fc_canvas_fill_rect(c, &r, fc_win_rgba(241, 243, 244, 255));
    r = fc_rect_make(0.0f, (float)vp_bottom, (float)w, 1.0f);
    fc_canvas_fill_rect(c, &r, fc_win_rgba(208, 212, 217, 255));
    {
        const char *status;
        float baseline = (float)vp_bottom + (float)win->status_h * 0.5f + status_px * 0.36f;
        if (win->url_edit != 0)
            status = "Type a URL or file path, then press Enter (Esc cancels)";
        else if (win->hover_link >= 0 && win->hover_link < win->link_count)
            status = win->links[win->hover_link].href;
        else
            status = win->url;
        fc_win_draw_text(win, c, win->ui_font, status_px, 10.0f, baseline,
                         (float)w - 10.0f, status_col, status);
    }
}

static float fc_win_measure_len(fc_window *win, fc_font_id font, float px,
                                const char *text, int len) {
    if (font == 0 || win->fonts_ready == 0 || text == (const char *)0 || len <= 0)
        return 0.0f;
    return fc_fonts_measure(&win->fonts, font, px, text, (uint32_t)len);
}

static int fc_win_next_char(const char *s, int pos, int len) {
    int i = pos + 1;
    while (i < len && ((unsigned char)s[i] & 0xC0u) == 0x80u)
        i++;
    return i;
}

static int fc_win_prev_char(const char *s, int pos) {
    int i = pos;
    if (i <= 0)
        return 0;
    i--;
    while (i > 0 && ((unsigned char)s[i] & 0xC0u) == 0x80u)
        i--;
    return i;
}

static void fc_win_draw_ring(fc_canvas *c, const fc_rect *r, int focused) {
    if (focused != 0)
        fc_canvas_stroke_rect(c, r, 2.0f, fc_win_rgba(26, 115, 232, 255));
    else
        fc_canvas_stroke_rect(c, r, 1.0f, fc_win_rgba(170, 170, 170, 255));
}

static void fc_win_draw_text_field(fc_window *win, uint32_t node, const fc_rect *box,
                                   int multiline) {
    fc_canvas *c = &win->ui;
    char val[1200];
    char shown[1200];
    const char *type;
    fc_form_state *fs = win->forms;
    fc_font_id font = win->ui_font;
    float fs_px = 14.0f;
    float line_h = fs_px * 1.35f;
    float text_x = box->x + 8.0f;
    float max_x = box->x + box->w - 8.0f;
    float avail = max_x - text_x;
    int cursor;
    int sel_s = 0;
    int sel_e = 0;
    int has_sel;
    int vlen;
    int i;
    int cur_line = 0;
    int cur_col;
    int lines = 1;
    int first_line = 0;
    int visible;
    int line_idx;
    int line_start;

    if (avail < 4.0f)
        return;
    fc_forms_value(fs, node, val, (uint32_t)sizeof(val));
    type = fc_dom_get_attr(&win->doc, node, "type");
    vlen = (int)strlen(val);
    if (vlen > (int)sizeof(shown) - 1)
        vlen = (int)sizeof(shown) - 1;
    memcpy(shown, val, (size_t)vlen);
    shown[vlen] = '\0';
    if (type != (const char *)0 && strcmp(type, "password") == 0) {
        for (i = 0; i < vlen; i++)
            shown[i] = '*';
    }
    cursor = fc_forms_cursor(fs);
    if (cursor < 0)
        cursor = 0;
    if (cursor > vlen)
        cursor = vlen;
    has_sel = fc_forms_selection(fs, &sel_s, &sel_e);
    if (has_sel != 0) {
        if (sel_s < 0)
            sel_s = 0;
        if (sel_e > vlen)
            sel_e = vlen;
        if (sel_e < sel_s) {
            int tmp = sel_s;
            sel_s = sel_e;
            sel_e = tmp;
        }
    }

    fc_canvas_fill_rect(c, box, fc_win_rgba(255, 255, 255, 255));
    if (multiline == 0) {
        lines = 1;
        line_start = 0;
    } else {
        int pos = 0;
        cur_line = 0;
        for (i = 0; i < vlen; i++) {
            if (shown[i] == '\n') {
                lines++;
                if (i < cursor)
                    cur_line++;
            }
        }
        if (cursor >= vlen && vlen > 0 && shown[vlen - 1] == '\n')
            cur_line = lines - 1;
        if (cursor == vlen && vlen == 0)
            cur_line = 0;
        (void)pos;
        line_start = 0;
    }
    visible = (int)((box->h - 8.0f) / line_h);
    if (visible < 1)
        visible = 1;
    if (multiline != 0 && cur_line >= visible)
        first_line = cur_line - visible + 1;
    line_idx = 0;
    line_start = 0;
    while (line_idx < lines) {
        int line_end = line_start;
        int draw_y;
        int start_off = 0;
        int cs;
        float baseline;
        int seg_start;
        int seg_end;
        while (line_end < vlen && shown[line_end] != '\n')
            line_end++;
        if (line_idx >= first_line) {
            draw_y = line_idx - first_line;
            if ((float)draw_y * line_h + line_h <= box->h - 2.0f) {
                float top = box->y + 4.0f + (float)draw_y * line_h;
                baseline = top + (line_h - fs_px) * 0.5f + fs_px * 0.8f;
                cs = cursor - line_start;
                if (cs < 0)
                    cs = 0;
                if (cs > line_end - line_start)
                    cs = line_end - line_start;
                if (line_idx == cur_line) {
                    while (start_off < cs &&
                           fc_win_measure_len(win, font, fs_px, shown + line_start + start_off,
                                              cs - start_off) > avail)
                        start_off = fc_win_next_char(shown + line_start, start_off,
                                                     line_end - line_start);
                }
                /* selection highlight on this line */
                if (has_sel != 0) {
                    int ov_s = sel_s > line_start ? sel_s : line_start;
                    int ov_e = sel_e < line_end ? sel_e : line_end;
                    if (ov_e > ov_s) {
                        int rs = ov_s - line_start;
                        int re = ov_e - line_start;
                        float hx0;
                        float hx1;
                        fc_rect hi;
                        if (rs < start_off)
                            rs = start_off;
                        hx0 = text_x + fc_win_measure_len(win, font, fs_px,
                                                          shown + line_start + start_off,
                                                          rs - start_off);
                        hx1 = text_x + fc_win_measure_len(win, font, fs_px,
                                                          shown + line_start + start_off,
                                                          re - start_off);
                        if (hx1 > max_x)
                            hx1 = max_x;
                        if (hx0 < text_x)
                            hx0 = text_x;
                        if (hx1 > hx0) {
                            hi = fc_rect_make(hx0, box->y + 4.0f + (float)draw_y * line_h,
                                              hx1 - hx0, line_h);
                            fc_canvas_fill_rect(c, &hi, fc_win_rgba(189, 214, 255, 255));
                        }
                    }
                }
                seg_start = line_start + start_off;
                seg_end = line_end;
                if (seg_end > seg_start) {
                    fc_win_draw_text(win, c, font, fs_px, text_x, baseline, max_x,
                                     fc_win_rgba(32, 33, 36, 255), shown + seg_start);
                }
                if (line_idx == cur_line) {
                    float cx = text_x + fc_win_measure_len(win, font, fs_px,
                                                           shown + line_start + start_off,
                                                           cs - start_off);
                    fc_rect caret;
                    if (cx > max_x)
                        cx = max_x;
                    caret = fc_rect_make(cx, box->y + 4.0f + (float)draw_y * line_h,
                                         1.5f, line_h);
                    fc_canvas_fill_rect(c, &caret, fc_win_rgba(32, 33, 36, 255));
                }
            }
        }
        line_idx++;
        if (line_end >= vlen)
            break;
        line_start = line_end + 1;
    }
    fc_win_draw_ring(c, box, 1);
}

static void fc_win_draw_select_overlay(fc_window *win, uint32_t node, const fc_rect *box) {
    fc_canvas *c = &win->ui;
    fc_font_id font = win->ui_font;
    float fs_px = 14.0f;
    int idx = 0;
    int count = 0;
    int open = 0;
    char opt[256];
    float baseline = box->y + (box->h - fs_px) * 0.5f + fs_px * 0.8f;
    int i;
    int max_rows;
    float row_h = 22.0f;
    fc_forms_select_info(win->forms, node, &idx, &count, &open);
    fc_canvas_fill_rect(c, box, fc_win_rgba(255, 255, 255, 255));
    opt[0] = '\0';
    if (count > 0)
        fc_forms_option_text(win->forms, node, idx, opt, (uint32_t)sizeof(opt));
    fc_win_draw_text(win, c, font, fs_px, box->x + 8.0f, baseline,
                     box->x + box->w - 20.0f, fc_win_rgba(32, 33, 36, 255), opt);
    fc_win_draw_text(win, c, font, 11.0f, box->x + box->w - 16.0f,
                     box->y + box->h * 0.5f + 4.0f, box->x + box->w - 4.0f,
                     fc_win_rgba(90, 95, 100, 255), "v");
    fc_win_draw_ring(c, box, 1);
    if (open == 0 || count <= 0)
        return;
    max_rows = count;
    if (max_rows > 8)
        max_rows = 8;
    for (i = 0; i < max_rows; i++) {
        fc_rect row;
        char text[256];
        float ry = box->y + box->h + (float)i * row_h;
        if (ry + row_h > (float)(win->win_h - win->status_h))
            break;
        row = fc_rect_make(box->x, ry, box->w, row_h);
        if (i == idx)
            fc_canvas_fill_rect(c, &row, fc_win_rgba(232, 240, 254, 255));
        else
            fc_canvas_fill_rect(c, &row, fc_win_rgba(255, 255, 255, 255));
        text[0] = '\0';
        fc_forms_option_text(win->forms, node, i, text, (uint32_t)sizeof(text));
        fc_win_draw_text(win, c, font, fs_px, row.x + 8.0f,
                         ry + (row_h - fs_px) * 0.5f + fs_px * 0.8f,
                         row.x + row.w - 4.0f, fc_win_rgba(32, 33, 36, 255), text);
        fc_canvas_stroke_rect(c, &row, 1.0f, fc_win_rgba(190, 198, 206, 255));
    }
}

static void fc_win_draw_check_overlay(fc_window *win, uint32_t node, const fc_rect *box,
                                      int is_radio) {
    fc_canvas *c = &win->ui;
    float size = 14.0f;
    float cx = box->x + (box->w - size) * 0.5f;
    float cy = box->y + (box->h - size) * 0.5f;
    fc_rect r;
    int checked = fc_forms_checked(win->forms, node);
    r = fc_rect_make(cx, cy, size, size);
    if (is_radio != 0)
        fc_canvas_fill_round_rect(c, &r, size * 0.5f, fc_win_rgba(255, 255, 255, 255));
    else
        fc_canvas_fill_rect(c, &r, fc_win_rgba(255, 255, 255, 255));
    fc_canvas_stroke_rect(c, &r, 1.0f, fc_win_rgba(100, 100, 100, 255));
    if (checked != 0) {
        fc_rect inner;
        if (is_radio != 0) {
            inner = fc_rect_make(cx + 3.5f, cy + 3.5f, size - 7.0f, size - 7.0f);
            fc_canvas_fill_round_rect(c, &inner, (size - 7.0f) * 0.5f,
                                      fc_win_rgba(50, 120, 220, 255));
        } else {
            inner = fc_rect_make(cx + 3.0f, cy + 3.0f, size - 6.0f, size - 6.0f);
            fc_canvas_fill_rect(c, &inner, fc_win_rgba(50, 120, 220, 255));
        }
    }
    fc_win_draw_ring(c, box, 1);
}

static void fc_win_draw_form_overlay(fc_window *win) {
    uint32_t focus;
    fc_rect page_box;
    fc_rect scr;
    int kind;
    if (win->forms == (fc_form_state *)0 || win->layout_ready == 0)
        return;
    focus = fc_forms_focused(win->forms);
    if (focus == FC_NONE_ID)
        return;
    if (!fc_win_box_for_node(win, focus, &page_box))
        return;
    scr.x = page_box.x;
    scr.y = page_box.y - (float)win->scroll_y + (float)win->toolbar_h;
    scr.w = page_box.w;
    scr.h = page_box.h;
    if (scr.y + scr.h < (float)win->toolbar_h ||
        scr.y > (float)(win->win_h - win->status_h))
        return;
    kind = fc_forms_node_kind(win->forms, focus);
    if (kind == FC_FORM_KIND_TEXT)
        fc_win_draw_text_field(win, focus, &scr, 0);
    else if (kind == FC_FORM_KIND_TEXTAREA)
        fc_win_draw_text_field(win, focus, &scr, 1);
    else if (kind == FC_FORM_KIND_SELECT)
        fc_win_draw_select_overlay(win, focus, &scr);
    else if (kind == FC_FORM_KIND_CHECKBOX)
        fc_win_draw_check_overlay(win, focus, &scr, 0);
    else if (kind == FC_FORM_KIND_RADIO)
        fc_win_draw_check_overlay(win, focus, &scr, 1);
    else
        fc_win_draw_ring(&win->ui, &scr, 1);
}

static int fc_win_ui_ensure(fc_window *win) {
    if (win->ui_ready != 0 && win->ui.width == (uint32_t)win->win_w &&
        win->ui.height == (uint32_t)win->win_h)
        return 0;
    if (win->ui_ready != 0) {
        fc_canvas_drop(&win->ui);
        win->ui_ready = 0;
    }
    memset(&win->ui, 0, sizeof(win->ui));
    if (fc_canvas_init(&win->ui, (uint32_t)win->win_w, (uint32_t)win->win_h, win->bg) != 0)
        return -1;
    win->ui_ready = 1;
    return 0;
}

static int fc_win_present(fc_window *win) {
    int w = win->win_w;
    int h = win->win_h;
    int rows = h - win->status_h - win->toolbar_h;
    int y;
    if (w <= 0 || h <= 0)
        return 0;
    if (rows < 0)
        rows = 0;
    if (fc_win_ui_ensure(win) != 0)
        return -1;
    fc_canvas_clear(&win->ui, win->bg);
    for (y = 0; y < rows; y++) {
        unsigned char *dst = win->ui.pixels + (size_t)(win->toolbar_h + y) * win->ui.stride;
        int sy = win->scroll_y + y;
        int x;
        if (win->canvas_ready != 0 && win->canvas.pixels != (unsigned char *)0 &&
            sy >= 0 && (uint32_t)sy < win->canvas.height) {
            int copyw = w;
            if ((uint32_t)copyw > win->canvas.width)
                copyw = (int)win->canvas.width;
            memcpy(dst, win->canvas.pixels + (size_t)sy * win->canvas.stride,
                   (size_t)copyw * 4u);
            for (x = copyw; x < w; x++) {
                dst[x * 4] = win->bg_px[0];
                dst[x * 4 + 1] = win->bg_px[1];
                dst[x * 4 + 2] = win->bg_px[2];
                dst[x * 4 + 3] = win->bg_px[3];
            }
        } else {
            for (x = 0; x < w; x++) {
                dst[x * 4] = win->bg_px[0];
                dst[x * 4 + 1] = win->bg_px[1];
                dst[x * 4 + 2] = win->bg_px[2];
                dst[x * 4 + 3] = win->bg_px[3];
            }
        }
    }
    fc_win_draw_form_overlay(win);
    fc_win_draw_chrome(win);
    return fc_sdl_window_present(win->sdl, win->ui.pixels, w, h);
}

/* ------------------------------------------------------------------ */
/* event handling                                                     */
/* ------------------------------------------------------------------ */

static int fc_win_form_key(int wk) {
    switch (wk) {
    case FC_WK_BACKSPACE: return FC_FKEY_BACKSPACE;
    case FC_WK_TAB: return FC_FKEY_TAB;
    case FC_WK_ENTER: return FC_FKEY_ENTER;
    case FC_WK_ESCAPE: return FC_FKEY_ESCAPE;
    case FC_WK_LEFT: return FC_FKEY_LEFT;
    case FC_WK_RIGHT: return FC_FKEY_RIGHT;
    case FC_WK_UP: return FC_FKEY_UP;
    case FC_WK_DOWN: return FC_FKEY_DOWN;
    case FC_WK_HOME: return FC_FKEY_HOME;
    case FC_WK_END: return FC_FKEY_END;
    case FC_WK_SPACE: return ' ';
    case FC_WK_A: return 'a';
    case FC_WK_R: return 'r';
    default: return 0;
    }
}

static int fc_win_form_mods(int mods) {
    int m = 0;
    if ((mods & FC_WMOD_SHIFT) != 0)
        m |= FC_FMOD_SHIFT;
    if ((mods & (FC_WMOD_CTRL | FC_WMOD_GUI)) != 0)
        m |= FC_FMOD_CTRL;
    if ((mods & FC_WMOD_ALT) != 0)
        m |= FC_FMOD_ALT;
    return m;
}

static int fc_win_select_row_at(fc_window *win, uint32_t node, float mx, float my) {
    fc_rect box;
    float sx;
    float sy;
    float row_h = 22.0f;
    int idx = 0;
    int count = 0;
    int open = 0;
    int row;
    if (win->forms == (fc_form_state *)0)
        return -1;
    if (!fc_win_box_for_node(win, node, &box))
        return -1;
    sx = box.x;
    sy = box.y - (float)win->scroll_y + (float)win->toolbar_h;
    if (mx < sx || mx >= sx + box.w)
        return -1;
    if (my < sy + box.h)
        return -1;
    fc_forms_select_info(win->forms, node, &idx, &count, &open);
    if (open == 0)
        return -1;
    row = (int)((my - (sy + box.h)) / row_h);
    if (row < 0 || row >= count || row >= 8)
        return -1;
    return row;
}

static void fc_win_handle_key(fc_window *win, const fc_win_sdl_event *ev) {
    int mods = ev->mods;
    int accel = (mods & (FC_WMOD_GUI | FC_WMOD_CTRL)) != 0;
    int page = fc_win_viewport_h(win) - 48;
    if (page < 48)
        page = 48;

    if (accel != 0 && (ev->key == FC_WK_W || ev->key == FC_WK_Q)) {
        win->quit = 1;
        return;
    }
    if ((accel != 0 && ev->key == FC_WK_L) || ev->key == FC_WK_F6) {
        fc_win_focus_url(win);
        return;
    }
    if (win->url_edit != 0) {
        switch (ev->key) {
        case FC_WK_ESCAPE:
            fc_win_blur_url(win);
            break;
        case FC_WK_ENTER:
            fc_win_commit_url(win);
            break;
        case FC_WK_BACKSPACE:
            if (accel != 0) {
                win->url_text[0] = '\0';
                win->url_cursor = 0;
                win->url_select_all = 0;
            } else {
                fc_win_edit_backspace(win->url_text, &win->url_cursor, win->url_select_all);
                win->url_select_all = 0;
            }
            win->dirty = 1;
            break;
        case FC_WK_LEFT:
            fc_win_edit_left(win->url_text, &win->url_cursor);
            win->url_select_all = 0;
            win->dirty = 1;
            break;
        case FC_WK_RIGHT:
            fc_win_edit_right(win->url_text, &win->url_cursor);
            win->url_select_all = 0;
            win->dirty = 1;
            break;
        case FC_WK_HOME:
            win->url_cursor = 0;
            win->url_select_all = 0;
            win->dirty = 1;
            break;
        case FC_WK_END:
            win->url_cursor = (int)strlen(win->url_text);
            win->url_select_all = 0;
            win->dirty = 1;
            break;
        case FC_WK_A:
            if (accel != 0) {
                win->url_select_all = 1;
                win->url_cursor = (int)strlen(win->url_text);
                win->dirty = 1;
            }
            break;
        case FC_WK_R:
            if (accel != 0)
                fc_win_reload_now(win);
            break;
        default:
            break;
        }
        return;
    }

    if (win->forms != (fc_form_state *)0 && ev->key == FC_WK_TAB) {
        uint32_t focus = fc_forms_focused(win->forms);
        int fmods = fc_win_form_mods(mods);
        if (focus == FC_NONE_ID)
            fc_forms_focus_next(win->forms, (mods & FC_WMOD_SHIFT) != 0);
        else
            fc_forms_key_ex(win->forms, FC_FKEY_TAB, (const char *)0, fmods);
        win->dirty = 1;
        fc_win_apply_forms_action(win);
        return;
    }
    if (win->forms != (fc_form_state *)0 && ev->key == FC_WK_A && accel != 0) {
        uint32_t focus = fc_forms_focused(win->forms);
        if (focus != FC_NONE_ID) {
            fc_forms_key_ex(win->forms, 'a', (const char *)0, FC_FMOD_CTRL);
            win->dirty = 1;
            return;
        }
    }
    if (win->forms != (fc_form_state *)0) {
        uint32_t focus = fc_forms_focused(win->forms);
        if (focus != FC_NONE_ID) {
            int kind = fc_forms_node_kind(win->forms, focus);
            int fk = fc_win_form_key(ev->key);
            int fmods = fc_win_form_mods(mods);
            if ((kind == FC_FORM_KIND_TEXT || kind == FC_FORM_KIND_TEXTAREA) &&
                fk >= 32 && fk < 127)
                return; /* inserted by the TEXT event */
            if (fk != 0) {
                if (fc_forms_key_ex(win->forms, fk, (const char *)0, fmods) != 0) {
                    if (kind == FC_FORM_KIND_CHECKBOX || kind == FC_FORM_KIND_RADIO)
                        fc_win_repaint_page(win);
                    win->dirty = 1;
                    fc_win_apply_forms_action(win);
                    return;
                }
                if (ev->key == FC_WK_R && (mods & FC_WMOD_ALT) == 0)
                    return;
            } else if (ev->key == FC_WK_R && (mods & FC_WMOD_ALT) == 0) {
                return;
            }
        }
    }

    switch (ev->key) {
    case FC_WK_ESCAPE:
        win->quit = 1;
        break;
    case FC_WK_R:
        if (!accel && (mods & FC_WMOD_ALT) == 0)
            fc_win_reload_now(win);
        break;
    case FC_WK_F5:
        fc_win_reload_now(win);
        break;
    case FC_WK_LEFT:
        if ((mods & (FC_WMOD_ALT | FC_WMOD_GUI)) != 0)
            fc_win_back_now(win);
        break;
    case FC_WK_RIGHT:
        if ((mods & (FC_WMOD_ALT | FC_WMOD_GUI)) != 0)
            fc_win_forward_now(win);
        break;
    case FC_WK_UP:
        if (accel == 0)
            fc_win_scroll_by(win, -48);
        break;
    case FC_WK_DOWN:
        if (accel == 0)
            fc_win_scroll_by(win, 48);
        break;
    case FC_WK_PAGEUP:
        fc_win_scroll_by(win, -page);
        break;
    case FC_WK_PAGEDOWN:
        fc_win_scroll_by(win, page);
        break;
    case FC_WK_SPACE:
        fc_win_scroll_by(win, (mods & FC_WMOD_SHIFT) != 0 ? -page : page);
        break;
    case FC_WK_HOME:
        fc_win_scroll_by(win, -100000000);
        break;
    case FC_WK_END:
        fc_win_scroll_by(win, 100000000);
        break;
    default:
        break;
    }
}

static void fc_win_handle_text(fc_window *win, const fc_win_sdl_event *ev) {
    char clean[32];
    int j = 0;
    size_t i;
    if (win->url_edit == 0) {
        if (win->forms != (fc_form_state *)0) {
            uint32_t focus = fc_forms_focused(win->forms);
            if (focus != FC_NONE_ID) {
                int kind = fc_forms_node_kind(win->forms, focus);
                for (i = 0u; ev->text[i] != '\0' && j < 31; i++) {
                    unsigned char ch = (unsigned char)ev->text[i];
                    if (ch < 0x20u || ch == 0x7Fu)
                        continue;
                    clean[j++] = (char)ch;
                }
                clean[j] = '\0';
                if (j > 0) {
                    if (kind == FC_FORM_KIND_SELECT)
                        fc_forms_key_ex(win->forms, (int)(unsigned char)clean[0],
                                        (const char *)0, 0);
                    else
                        fc_forms_key_ex(win->forms, 0, clean, 0);
                    win->dirty = 1;
                }
            }
        }
        return;
    }
    for (i = 0u; ev->text[i] != '\0' && j < 31; i++) {
        unsigned char ch = (unsigned char)ev->text[i];
        if (ch < 0x20u || ch == 0x7Fu)
            continue;
        clean[j++] = (char)ch;
    }
    clean[j] = '\0';
    if (j > 0) {
        fc_win_edit_insert(win->url_text, (uint32_t)sizeof(win->url_text),
                           &win->url_cursor, &win->url_select_all, clean);
        win->dirty = 1;
    }
}

static fc_node_id fc_win_hit_node(fc_window *win, float x, float y) {
    fc_box_id *ids = (fc_box_id *)0;
    uint32_t count;
    int i;
    if (!win->layout_ready)
        return FC_NONE_ID;
    count = fc_layout_paint_order(&win->layout, &ids);
    if (ids == (fc_box_id *)0)
        return FC_NONE_ID;
    for (i = (int)count - 1; i >= 0; i--) {
        const fc_box *b = fc_layout_box(&win->layout, ids[i]);
        fc_node_id nid;
        const fc_node *fn;
        if (b == (const fc_box *)0)
            continue;
        if (!(x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h))
            continue;
        nid = b->node;
        fn = fc_dom_node(&win->doc, nid);
        while (nid != FC_NONE_ID && fn != (const fc_node *)0 && fn->kind != FC_NODE_ELEMENT) {
            nid = fn->parent;
            fn = fc_dom_node(&win->doc, nid);
        }
        if (nid != FC_NONE_ID && fn != (const fc_node *)0 && fn->kind == FC_NODE_ELEMENT)
            return nid;
    }
    return FC_NONE_ID;
}

static void fc_win_handle_mouse_down(fc_window *win, const fc_win_sdl_event *ev) {
    if (ev->y < (float)win->toolbar_h) {
        fc_rect rects[FC_WB_COUNT];
        int idx;
        fc_win_chrome_layout(win->win_w, win->toolbar_h, rects);
        idx = fc_win_chrome_hit(rects, ev->x, ev->y);
        if (idx == FC_WB_BACK)
            fc_win_back_now(win);
        else if (idx == FC_WB_FORWARD)
            fc_win_forward_now(win);
        else if (idx == FC_WB_RELOAD)
            fc_win_reload_now(win);
        else if (idx == FC_WB_HOME)
            fc_win_go_home(win);
        else if (idx == FC_WB_URL)
            fc_win_focus_url(win);
        else if (win->url_edit != 0)
            fc_win_blur_url(win);
        if (win->forms != (fc_form_state *)0) {
            if (fc_forms_focused(win->forms) != FC_NONE_ID) {
                fc_forms_blur(win->forms);
                win->dirty = 1;
            }
        }
        return;
    }
    if (ev->y >= (float)(win->win_h - win->status_h))
        return;
    if (win->url_edit != 0) {
        fc_win_blur_url(win);
        return;
    }
    if (win->forms != (fc_form_state *)0) {
        uint32_t focus = fc_forms_focused(win->forms);
        if (focus != FC_NONE_ID && fc_forms_node_kind(win->forms, focus) == FC_FORM_KIND_SELECT) {
            int row = fc_win_select_row_at(win, focus, ev->x, ev->y);
            if (row >= 0) {
                fc_forms_select_choose(win->forms, focus, row);
                win->dirty = 1;
                return;
            }
        }
    }
    if (win->forms != (fc_form_state *)0) {
        float px = ev->x;
        float py = ev->y - (float)win->toolbar_h + (float)win->scroll_y;
        uint32_t node = py >= 0.0f ? fc_win_control_at(win, px, py) : FC_NONE_ID;
        if (node != FC_NONE_ID) {
            int kind = fc_forms_node_kind(win->forms, node);
            int rc = fc_forms_click(win->forms, node);
            if (kind == FC_FORM_KIND_CHECKBOX || kind == FC_FORM_KIND_RADIO)
                fc_win_repaint_page(win);
            if (rc != 0) {
                win->dirty = 1;
                fc_win_apply_forms_action(win);
                return;
            }
            return;
        }
    }
    if (win->forms != (fc_form_state *)0) {
        if (fc_forms_focused(win->forms) != FC_NONE_ID) {
            fc_forms_blur(win->forms);
            win->dirty = 1;
        }
    }
    {
        int prevented = 0;
        float doc_y = ev->y - (float)win->toolbar_h + (float)win->scroll_y;
        fc_node_id target = fc_win_hit_node(win, ev->x, doc_y);
#ifdef FC_HAVE_BINDINGS
        if (win->js_ready && target != FC_NONE_ID) {
            prevented = fc_bindings_dispatch_click(&win->bctx, (int)target, ev->x, ev->y);
            fc_bindings_tick(&win->bctx, 10);
            if (fc_bindings_take_dom_dirty(&win->bctx)) {
                fc_win_render_pipeline(win);
                win->dirty = 1;
            }
        }
#endif
        if (!prevented) {
            int idx = fc_win_hit_links(win->links, win->link_count,
                                       ev->x, doc_y);
            if (idx >= 0) {
                char href[FC_WIN_URL_CAP];
                strcpy(href, win->links[idx].href);
                if (href[0] != '#')
                    fc_win_load(win, href, 1);
            }
        }
    }
}

static void fc_win_handle_mouse_move(fc_window *win, const fc_win_sdl_event *ev) {
    int new_button = -1;
    int new_link = -1;
    int cursor = 0;
    if (ev->y < (float)win->toolbar_h) {
        fc_rect rects[FC_WB_COUNT];
        fc_win_chrome_layout(win->win_w, win->toolbar_h, rects);
        new_button = fc_win_chrome_hit(rects, ev->x, ev->y);
        if (new_button == FC_WB_URL)
            cursor = 2;
        else if (new_button >= 0)
            cursor = 1;
    } else if (ev->y < (float)(win->win_h - win->status_h)) {
        new_link = fc_win_hit_links(win->links, win->link_count,
                                    ev->x, ev->y - (float)win->toolbar_h + (float)win->scroll_y);
        if (new_link >= 0)
            cursor = 1;
    }
    if (new_button != win->hover_button || new_link != win->hover_link) {
        win->hover_button = new_button;
        win->hover_link = new_link;
        win->dirty = 1;
    }
    if (cursor != win->cursor_kind) {
        win->cursor_kind = cursor;
        fc_sdl_window_set_cursor(win->sdl, cursor);
    }
}

static void fc_win_print_state(fc_window *win) {
    char val[1200];
    char sel_buf[64];
    uint32_t focus;
    const char *tag = "-";
    const char *name = "";
    int cursor = 0;
    int checked = 0;
    int s = 0;
    int e = 0;
    int has_sel = 0;
    int sidx = 0;
    int scount = 0;
    int sopen = 0;
    if (win->forms == (fc_form_state *)0)
        return;
    focus = fc_forms_focused(win->forms);
    val[0] = '\0';
    if (focus != FC_NONE_ID) {
        const char *t = fc_dom_tag(&win->doc, focus);
        const char *nm = fc_dom_get_attr(&win->doc, focus, "name");
        if (t != (const char *)0)
            tag = t;
        if (nm != (const char *)0)
            name = nm;
        fc_forms_value(win->forms, focus, val, (uint32_t)sizeof(val));
        cursor = fc_forms_cursor(win->forms);
        checked = fc_forms_checked(win->forms, focus);
        has_sel = fc_forms_selection(win->forms, &s, &e);
        fc_forms_select_info(win->forms, focus, &sidx, &scount, &sopen);
    }
    snprintf(sel_buf, sizeof(sel_buf), "%d:%d", has_sel != 0 ? s : -1, has_sel != 0 ? e : -1);
    fprintf(stderr,
            "cplus-browser: state focus=%u tag=%s name=%s value=\"%s\" cursor=%d sel=%s checked=%d select=%d/%d/%d\n",
            focus, tag, name, val, cursor, sel_buf, checked, sidx, scount, sopen);
}

static int fc_win_ci_eq(const char *a, const char *b) {
    int i;
    if (a == (const char *)0 || b == (const char *)0)
        return 0;
    for (i = 0; a[i] != '\0' && b[i] != '\0'; i++) {
        char x = a[i];
        char y = b[i];
        if (x >= 'A' && x <= 'Z')
            x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z')
            y = (char)(y - 'A' + 'a');
        if (x != y)
            return 0;
    }
    return a[i] == '\0' && b[i] == '\0';
}

static int fc_win_ci_prefix(const char *s, const char *pre) {
    size_t n;
    size_t i;
    if (s == (const char *)0 || pre == (const char *)0)
        return 0;
    n = strlen(pre);
    for (i = 0u; i < n; i++) {
        char x = s[i];
        char y = pre[i];
        if (x == '\0')
            return 0;
        if (x >= 'A' && x <= 'Z')
            x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z')
            y = (char)(y - 'A' + 'a');
        if (x != y)
            return 0;
    }
    return 1;
}

static void fc_win_script_key(fc_window *win, const char *spec) {
    fc_win_sdl_event ev;
    char word[64];
    size_t i;
    size_t n = 0u;
    int mods = 0;
    const char *p = spec;
    int key = FC_WK_UNKNOWN;
    while (*p == ' ')
        p++;
    while (*p != '\0' && n + 1u < sizeof(word)) {
        if (*p == '+')
            break;
        word[n++] = *p++;
    }
    word[n] = '\0';
    if (*p == '+' && (fc_win_ci_eq(word, "Shift") || fc_win_ci_eq(word, "Ctrl") ||
                      fc_win_ci_eq(word, "Alt"))) {
        if (fc_win_ci_eq(word, "Shift"))
            mods |= FC_WMOD_SHIFT;
        else if (fc_win_ci_eq(word, "Ctrl"))
            mods |= FC_WMOD_CTRL;
        else
            mods |= FC_WMOD_ALT;
        p++;
        n = 0u;
        while (*p != '\0' && n + 1u < sizeof(word))
            word[n++] = *p++;
        word[n] = '\0';
    }
    if (fc_win_ci_eq(word, "Return") || fc_win_ci_eq(word, "Enter"))
        key = FC_WK_ENTER;
    else if (fc_win_ci_eq(word, "Tab"))
        key = FC_WK_TAB;
    else if (fc_win_ci_eq(word, "Backspace"))
        key = FC_WK_BACKSPACE;
    else if (fc_win_ci_eq(word, "Delete"))
        key = FC_WK_UNKNOWN;
    else if (fc_win_ci_eq(word, "Left"))
        key = FC_WK_LEFT;
    else if (fc_win_ci_eq(word, "Right"))
        key = FC_WK_RIGHT;
    else if (fc_win_ci_eq(word, "Up"))
        key = FC_WK_UP;
    else if (fc_win_ci_eq(word, "Down"))
        key = FC_WK_DOWN;
    else if (fc_win_ci_eq(word, "Home"))
        key = FC_WK_HOME;
    else if (fc_win_ci_eq(word, "End"))
        key = FC_WK_END;
    else if (fc_win_ci_eq(word, "Escape") || fc_win_ci_eq(word, "Esc"))
        key = FC_WK_ESCAPE;
    else if (fc_win_ci_eq(word, "Space"))
        key = FC_WK_SPACE;
    else if (fc_win_ci_eq(word, "A"))
        key = FC_WK_A;
    else if (fc_win_ci_eq(word, "R"))
        key = FC_WK_R;
    memset(&ev, 0, sizeof(ev));
    ev.type = FC_WEV_KEY;
    ev.key = key;
    ev.mods = mods;
    if (fc_win_ci_eq(word, "Delete")) {
        uint32_t focus = win->forms != (fc_form_state *)0 ? fc_forms_focused(win->forms) : FC_NONE_ID;
        if (focus != FC_NONE_ID) {
            fc_forms_key(win->forms, FC_FKEY_DELETE, "");
            win->dirty = 1;
        }
        (void)i;
        return;
    }
    fc_win_handle_key(win, &ev);
    (void)i;
}

static void fc_win_script_focus(fc_window *win, const char *target) {
    uint32_t node = FC_NONE_ID;
    if (win->forms == (fc_form_state *)0 || !win->dom_ready)
        return;
    if (target[0] == '#') {
        node = fc_dom_find_by_id(&win->doc, target + 1);
    } else if (target[0] == '@') {
        node = (uint32_t)atoi(target + 1);
    } else {
        uint32_t count = fc_dom_count(&win->doc);
        uint32_t i;
        for (i = 0u; i < count; i++) {
            const char *nm = fc_dom_get_attr(&win->doc, i, "name");
            const char *id = fc_dom_get_attr(&win->doc, i, "id");
            if ((nm != (const char *)0 && strcmp(nm, target) == 0) ||
                (id != (const char *)0 && strcmp(id, target) == 0)) {
                if (fc_forms_is_focusable(&win->doc, i)) {
                    node = i;
                    break;
                }
            }
        }
    }
    if (node != FC_NONE_ID && fc_forms_focus_node(win->forms, node) != FC_NONE_ID)
        win->dirty = 1;
}

static void fc_win_run_script(fc_window *win, const char *script) {
    char *copy;
    char *p;
    if (win == (fc_window *)0 || script == (const char *)0 || script[0] == '\0')
        return;
    copy = (char *)malloc(strlen(script) + 1u);
    if (copy == (char *)0)
        return;
    strcpy(copy, script);
    p = copy;
    while (*p != '\0') {
        char *cmd = p;
        char *end;
        char *arg;
        size_t clen;
        while (*p != '\0' && *p != ';' && *p != '\n')
            p++;
        if (*p != '\0') {
            *p = '\0';
            p++;
        }
        while (*cmd == ' ' || *cmd == '\t')
            cmd++;
        end = cmd + strlen(cmd);
        while (end > cmd && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) {
            end--;
            *end = '\0';
        }
        if (*cmd == '\0')
            continue;
        if (fc_win_ci_prefix(cmd, "click ") || fc_win_ci_prefix(cmd, "click\t")) {
            char *comma;
            float cx;
            float cy;
            fc_win_sdl_event ev;
            arg = cmd + 6;
            while (*arg == ' ' || *arg == '\t')
                arg++;
            comma = strchr(arg, ',');
            if (comma == (char *)0)
                comma = strchr(arg, ' ');
            cx = (float)atof(arg);
            cy = (float)(comma != (char *)0 ? atof(comma + 1) : 0.0);
            memset(&ev, 0, sizeof(ev));
            ev.type = FC_WEV_MOUSE_DOWN;
            ev.x = cx;
            ev.y = cy;
            fc_win_handle_mouse_down(win, &ev);
        } else if (fc_win_ci_prefix(cmd, "type ")) {
            arg = cmd + 5;
            if (win->url_edit != 0) {
                fc_win_edit_insert(win->url_text, (uint32_t)sizeof(win->url_text),
                                   &win->url_cursor, &win->url_select_all, arg);
                win->dirty = 1;
            } else if (win->forms != (fc_form_state *)0 &&
                       fc_forms_focused(win->forms) != FC_NONE_ID) {
                fc_forms_key_ex(win->forms, 0, arg, 0);
                win->dirty = 1;
            }
        } else if (fc_win_ci_prefix(cmd, "key ")) {
            arg = cmd + 4;
            fc_win_script_key(win, arg);
        } else if (fc_win_ci_prefix(cmd, "focus ")) {
            arg = cmd + 6;
            while (*arg == ' ' || *arg == '\t')
                arg++;
            fc_win_script_focus(win, arg);
        } else if (fc_win_ci_eq(cmd, "blur")) {
            if (win->forms != (fc_form_state *)0) {
                fc_forms_blur(win->forms);
                win->dirty = 1;
            }
        } else if (fc_win_ci_prefix(cmd, "select ")) {
            uint32_t focus = win->forms != (fc_form_state *)0 ? fc_forms_focused(win->forms) : FC_NONE_ID;
            int idx = atoi(cmd + 7);
            if (focus != FC_NONE_ID && fc_forms_node_kind(win->forms, focus) == FC_FORM_KIND_SELECT) {
                fc_forms_select_choose(win->forms, focus, idx);
                win->dirty = 1;
            }
        } else if (fc_win_ci_eq(cmd, "print")) {
            fc_win_print_state(win);
        }
        (void)clen;
    }
    free(copy);
}

static void fc_win_handle_event(fc_window *win, const fc_win_sdl_event *ev) {
    switch (ev->type) {
    case FC_WEV_QUIT:
        win->quit = 1;
        break;
    case FC_WEV_KEY:
        fc_win_handle_key(win, ev);
        break;
    case FC_WEV_TEXT:
        fc_win_handle_text(win, ev);
        break;
    case FC_WEV_WHEEL:
        fc_win_scroll_by(win, -(int)(ev->y * 48.0f));
        break;
    case FC_WEV_MOUSE_DOWN:
        fc_win_handle_mouse_down(win, ev);
        break;
    case FC_WEV_MOUSE_MOVE:
        fc_win_handle_mouse_move(win, ev);
        break;
    case FC_WEV_RESIZE:
        if (ev->width >= 64 && ev->height >= 64 &&
            (ev->width != win->win_w || ev->height != win->win_h)) {
            win->win_w = ev->width;
            win->win_h = ev->height;
            if (win->src != (unsigned char *)0 && fc_win_build(win) == 0) {
                int content_h = win->canvas_ready ? (int)win->canvas.height : 0;
                win->scroll_y = fc_win_clamp_scroll(win->scroll_y, content_h,
                                                    fc_win_viewport_h(win));
                win->dirty = 1;
            }
        }
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* public API (fc_window.hp)                                          */
/* ------------------------------------------------------------------ */

int fc_window_display_available(void) {
    return fc_sdl_display_available();
}

int fc_window_navigate(fc_window *win, const char *url) {
    if (win == (fc_window *)0 || url == (const char *)0 || url[0] == '\0')
        return -1;
    snprintf(win->pending_url, sizeof(win->pending_url), "%s", url);
    win->pending_url[sizeof(win->pending_url) - 1u] = '\0';
    win->pending_load = 1;
    return 0;
}

int fc_window_reload(fc_window *win) {
    if (win == (fc_window *)0)
        return -1;
    win->pending_reload = 1;
    return 0;
}

int fc_window_back(fc_window *win) {
    if (win == (fc_window *)0)
        return -1;
    win->pending_back = 1;
    return 0;
}

int fc_window_forward(fc_window *win) {
    if (win == (fc_window *)0)
        return -1;
    win->pending_forward = 1;
    return 0;
}

static void fc_win_free(fc_window *win) {
    if (win == (fc_window *)0)
        return;
    if (win->sdl != (void *)0)
        fc_sdl_window_destroy(win->sdl);
    if (win->src != (unsigned char *)0)
        free(win->src);
    if (win->links != (fc_win_link *)0)
        free(win->links);
    if (win->ui_ready != 0)
        fc_canvas_drop(&win->ui);
    fc_win_drop_page(win);
    if (win->fonts_ready != 0)
        fc_fonts_drop(&win->fonts);
    fc_win_hist_free(&win->history);
    free(win);
}

int fc_window_open(const fc_window_opts *opts) {
    fc_window *win;
    int max_frames = 0;
    const char *mf;
    const char *dump_frame;
    if (opts == (const fc_window_opts *)0 || opts->url == (const char *)0 ||
        opts->url[0] == '\0')
        return -1;
    if (fc_window_display_available() != 0)
        return -1;
    win = (fc_window *)calloc(1, sizeof(*win));
    if (win == (fc_window *)0)
        return -1;
    win->win_w = opts->width > 0u ? (int)opts->width : 1200;
    win->win_h = opts->height > 0u ? (int)opts->height : 800;
    if (win->win_w < 64)
        win->win_w = 64;
    if (win->win_h < 64)
        win->win_h = 64;
    win->toolbar_h = FC_WIN_TOOLBAR_H;
    win->status_h = FC_WIN_STATUS_H;
    win->background_rgba = opts->background_rgba != 0u ? opts->background_rgba : 0xFFFFFFFFu;
    win->bg_px[0] = (unsigned char)((win->background_rgba >> 24) & 0xFFu);
    win->bg_px[1] = (unsigned char)((win->background_rgba >> 16) & 0xFFu);
    win->bg_px[2] = (unsigned char)((win->background_rgba >> 8) & 0xFFu);
    win->bg_px[3] = (unsigned char)(win->background_rgba & 0xFFu);
    win->bg.r = (float)win->bg_px[0] / 255.0f;
    win->bg.g = (float)win->bg_px[1] / 255.0f;
    win->bg.b = (float)win->bg_px[2] / 255.0f;
    win->bg.a = (float)win->bg_px[3] / 255.0f;
    win->history.index = -1;
    win->history.count = 0;
    win->history.cap = 0;
    win->history.items = (char **)0;
    win->hover_button = -1;
    win->hover_link = -1;
    if (opts->title != (const char *)0) {
        snprintf(win->initial_title, sizeof(win->initial_title), "%s", opts->title);
        win->initial_title[sizeof(win->initial_title) - 1u] = '\0';
    }
    snprintf(win->home_url, sizeof(win->home_url), "%s", opts->url);
    win->home_url[sizeof(win->home_url) - 1u] = '\0';
    if (fc_fonts_init(&win->fonts) == 0) {
        win->fonts_ready = 1;
        win->ui_font = fc_fonts_resolve(&win->fonts, "sans-serif", FC_WEIGHT_REGULAR, 0);
        if (win->ui_font == FC_NONE_ID)
            win->ui_font = 0;
    }

    /* Load and render the first page before opening the window so a bad URL
     * or file fails fast without flashing an empty window. */
    if (fc_win_load(win, opts->url, 1) != 0) {
        fc_win_free(win);
        return -1;
    }
    win->sdl = fc_sdl_window_create(win->initial_title[0] != '\0' ? win->initial_title : "cplus-browser",
                                    win->win_w, win->win_h);
    if (win->sdl == (void *)0) {
        fc_win_free(win);
        return -1;
    }
    {
        int actual_w = 0;
        int actual_h = 0;
        if (fc_sdl_window_size(win->sdl, &actual_w, &actual_h) == 0 &&
            actual_w >= 64 && actual_h >= 64 &&
            (actual_w != win->win_w || actual_h != win->win_h)) {
            win->win_w = actual_w;
            win->win_h = actual_h;
            if (fc_win_build(win) != 0)
                fprintf(stderr, "cplus-browser: failed to re-render at window size\n");
        }
    }
    fc_win_update_title(win);
    mf = getenv("CPLUS_BROWSER_MAX_FRAMES");
    if (mf != (const char *)0)
        max_frames = atoi(mf);
    if (max_frames < 0)
        max_frames = 0;
    dump_frame = getenv("CPLUS_BROWSER_DUMP_FRAME");
    {
        const char *script = getenv("CPLUS_BROWSER_SCRIPT");
        if (script != (const char *)0 && script[0] != '\0') {
            fc_win_run_script(win, script);
            if (mf == (const char *)0)
                max_frames = 1;
            win->dirty = 1;
        }
    }
    win->dirty = 1;
    while (win->quit == 0) {
        fc_win_sdl_event ev;
        if (win->dirty != 0) {
            if (fc_win_present(win) != 0) {
                fprintf(stderr, "cplus-browser: failed to present frame\n");
                break;
            }
            win->dirty = 0;
            win->frames++;
            if (dump_frame != (const char *)0 && dump_frame[0] != '\0') {
                if (fc_png_write(&win->ui, dump_frame) == 0)
                    fprintf(stderr, "cplus-browser: wrote frame to %s\n", dump_frame);
            }
            if (max_frames > 0 && win->frames >= max_frames)
                break;
        }
        if (fc_sdl_window_pending(win->sdl) == 0)
            fc_sdl_window_wait(win->sdl, 16);
        while (win->quit == 0 && fc_sdl_window_poll(win->sdl, &ev) != 0)
            fc_win_handle_event(win, &ev);
        if (win->pending_load != 0) {
            win->pending_load = 0;
            fc_win_load(win, win->pending_url, 1);
        } else if (win->pending_reload != 0) {
            win->pending_reload = 0;
            fc_win_reload_now(win);
        } else if (win->pending_back != 0) {
            win->pending_back = 0;
            fc_win_back_now(win);
        } else if (win->pending_forward != 0) {
            win->pending_forward = 0;
            fc_win_forward_now(win);
        }
#ifdef FC_HAVE_BINDINGS
        if (win->js_ready) {
            char nav[FC_WIN_URL_CAP];
            fc_bindings_tick(&win->bctx, 5);
            if (fc_bindings_take_dom_dirty(&win->bctx)) {
                fc_win_render_pipeline(win);
                win->dirty = 1;
            }
            if (fc_bindings_take_navigation(&win->bctx, nav, sizeof(nav)) && nav[0] != '\0') {
                snprintf(win->pending_url, sizeof(win->pending_url), "%s", nav);
                win->pending_load = 1;
            }
        }
#endif
    }
    fprintf(stderr, "cplus-browser: window closed after %d frame%s (%s)\n",
            win->frames, win->frames == 1 ? "" : "s", win->url);
    fc_win_free(win);
    return 0;
}

/* ------------------------------------------------------------------ */
/* selftest (display-free)                                            */
/* ------------------------------------------------------------------ */

static int fc_win_st_fail(const char *name) {
    fprintf(stderr, "fc_window selftest FAIL: %s\n", name);
    return 1;
}

int fc_window_selftest(void) {
    int fails = 0;
    char out[512];
    char buf[64];
    int cursor = 0;
    int select_all = 0;
    fc_win_history h;
    fc_win_link links[2];
    fc_rect rects[FC_WB_COUNT];

    /* scroll clamp */
    if (fc_win_clamp_scroll(100, 500, 200) != 100) fails += fc_win_st_fail("clamp mid");
    if (fc_win_clamp_scroll(500, 500, 200) != 300) fails += fc_win_st_fail("clamp max");
    if (fc_win_clamp_scroll(-7, 500, 200) != 0) fails += fc_win_st_fail("clamp min");
    if (fc_win_clamp_scroll(40, 100, 200) != 0) fails += fc_win_st_fail("clamp short page");

    /* history stack */
    memset(&h, 0, sizeof(h));
    h.index = -1;
    if (fc_win_hist_push(&h, "a") != 0 || fc_win_hist_push(&h, "b") != 0 ||
        fc_win_hist_push(&h, "c") != 0)
        fails += fc_win_st_fail("history push");
    if (h.count != 3 || h.index != 2) fails += fc_win_st_fail("history count");
    if (fc_win_hist_back(&h) != 0 || h.index != 1) fails += fc_win_st_fail("history back");
    if (fc_win_hist_push(&h, "d") != 0 || h.count != 3 || h.index != 2 ||
        strcmp(h.items[1], "b") != 0 || strcmp(h.items[2], "d") != 0)
        fails += fc_win_st_fail("history truncate after back");
    if (fc_win_hist_forward(&h) != -1 || h.index != 2) fails += fc_win_st_fail("history forward end");
    if (fc_win_hist_back(&h) != 0 || fc_win_hist_forward(&h) != 0) fails += fc_win_st_fail("history roundtrip");
    fc_win_hist_free(&h);

    /* href resolution */
    if (fc_win_resolve_href("http://example.com/dir/page.html", "other.html", out, sizeof(out)) != 0 ||
        strcmp(out, "http://example.com/dir/other.html") != 0)
        fails += fc_win_st_fail("resolve http relative");
    if (fc_win_resolve_href("http://example.com/dir/page.html", "/root.html", out, sizeof(out)) != 0 ||
        strcmp(out, "http://example.com/root.html") != 0)
        fails += fc_win_st_fail("resolve http root");
    if (fc_win_resolve_href("http://example.com/a/page.html", "https://other.example/x", out, sizeof(out)) != 0 ||
        strcmp(out, "https://other.example/x") != 0)
        fails += fc_win_st_fail("resolve absolute");
    if (fc_win_resolve_href("/Users/x/dir/page.html", "next.html", out, sizeof(out)) != 0 ||
        strcmp(out, "/Users/x/dir/next.html") != 0)
        fails += fc_win_st_fail("resolve file relative");
    if (fc_win_resolve_href("/Users/x/dir/page.html", "../up.html", out, sizeof(out)) != 0 ||
        strcmp(out, "/Users/x/up.html") != 0)
        fails += fc_win_st_fail("resolve file parent");
    if (fc_win_resolve_href("/Users/x/dir/page.html", "/abs/root.html", out, sizeof(out)) != 0 ||
        strcmp(out, "/abs/root.html") != 0)
        fails += fc_win_st_fail("resolve file root");
    if (fc_win_resolve_href("http://example.com/p?q=1#frag", "#two", out, sizeof(out)) != 0 ||
        strcmp(out, "http://example.com/p?q=1") != 0)
        fails += fc_win_st_fail("resolve fragment strips base fragment");

    /* link hit-testing */
    memset(links, 0, sizeof(links));
    links[0].x = 10.0f; links[0].y = 20.0f; links[0].w = 100.0f; links[0].h = 30.0f;
    links[1].x = 50.0f; links[1].y = 30.0f; links[1].w = 40.0f; links[1].h = 40.0f;
    if (fc_win_hit_links(links, 2, 20.0f, 25.0f) != 0) fails += fc_win_st_fail("hit first link");
    if (fc_win_hit_links(links, 2, 60.0f, 40.0f) != 1) fails += fc_win_st_fail("hit topmost link");
    if (fc_win_hit_links(links, 2, 5.0f, 5.0f) != -1) fails += fc_win_st_fail("hit miss");
    if (fc_win_hit_links(links, 0, 1.0f, 1.0f) != -1) fails += fc_win_st_fail("hit empty");

    /* chrome geometry: buttons and URL field do not overlap and are hittable */
    fc_win_chrome_layout(1200, FC_WIN_TOOLBAR_H, rects);
    if (fc_win_chrome_hit(rects, 20.0f, 20.0f) != FC_WB_BACK)
        fails += fc_win_st_fail("chrome hit back");
    if (fc_win_chrome_hit(rects, rects[FC_WB_FORWARD].x + 4.0f, 20.0f) != FC_WB_FORWARD)
        fails += fc_win_st_fail("chrome hit forward");
    if (fc_win_chrome_hit(rects, rects[FC_WB_RELOAD].x + 4.0f, 20.0f) != FC_WB_RELOAD)
        fails += fc_win_st_fail("chrome hit reload");
    if (fc_win_chrome_hit(rects, rects[FC_WB_HOME].x + 4.0f, 20.0f) != FC_WB_HOME)
        fails += fc_win_st_fail("chrome hit home");
    if (fc_win_chrome_hit(rects, rects[FC_WB_URL].x + 20.0f, 20.0f) != FC_WB_URL)
        fails += fc_win_st_fail("chrome hit url bar");
    if (rects[FC_WB_URL].w < 300.0f)
        fails += fc_win_st_fail("chrome url bar width");

    /* URL bar editing */
    buf[0] = '\0';
    cursor = 0;
    select_all = 0;
    fc_win_edit_insert(buf, (uint32_t)sizeof(buf), &cursor, &select_all, "http://a/b");
    if (strcmp(buf, "http://a/b") != 0 || cursor != 10) fails += fc_win_st_fail("edit insert");
    fc_win_edit_insert(buf, (uint32_t)sizeof(buf), &cursor, &select_all, ".html");
    if (strcmp(buf, "http://a/b.html") != 0 || cursor != 15) fails += fc_win_st_fail("edit append");
    fc_win_edit_backspace(buf, &cursor, 0);
    if (strcmp(buf, "http://a/b.htm") != 0 || cursor != 14) fails += fc_win_st_fail("edit backspace");
    fc_win_edit_left(buf, &cursor);
    if (cursor != 13) fails += fc_win_st_fail("edit left");
    select_all = 1;
    fc_win_edit_insert(buf, (uint32_t)sizeof(buf), &cursor, &select_all, "x");
    if (strcmp(buf, "x") != 0 || cursor != 1 || select_all != 0)
        fails += fc_win_st_fail("edit select-all replace");
    cursor = 0;
    fc_win_edit_right(buf, &cursor);
    if (cursor != 1) fails += fc_win_st_fail("edit right");

    /* form submit URL building */
    if (fc_win_submit_url("http://example.com/dir/form.html", "go", "q=1&x=2",
                          out, sizeof(out)) != 0 ||
        strcmp(out, "http://example.com/dir/go?q=1&x=2") != 0)
        fails += fc_win_st_fail("submit url relative action");
    if (fc_win_submit_url("http://example.com/dir/form.html", "", "q=1",
                          out, sizeof(out)) != 0 ||
        strcmp(out, "http://example.com/dir/form.html?q=1") != 0)
        fails += fc_win_st_fail("submit url empty action");
    if (fc_win_submit_url("http://example.com/dir/form.html", "go?x=1", "q=1",
                          out, sizeof(out)) != 0 ||
        strcmp(out, "http://example.com/dir/go?x=1&q=1") != 0)
        fails += fc_win_st_fail("submit url existing query");
    if (fc_win_submit_url("http://example.com/dir/form.html", "go", "",
                          out, sizeof(out)) != 0 ||
        strcmp(out, "http://example.com/dir/go") != 0)
        fails += fc_win_st_fail("submit url no query");

    return fails;
}
