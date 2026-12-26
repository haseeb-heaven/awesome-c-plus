/* cobs — SDL3 control panel (Modern C+).
 *
 * A single-window GUI over the same capture/encode/RTMP core as the CLI:
 * choose a display or window (with an optional region), tune fps / quality /
 * bitrate / downscale, watch a live preview, record to MP4, or go live on RTMP.
 * The whole UI is drawn with SDL3 primitives and the built-in debug font, so
 * there is no font or UI-library dependency.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <SDL3/SDL.h>

#include "cplus/cplus.h"
#include "stdlib/gfx_sdl3.hp"
#include "bridge.h"
#include "recorder.hp"

#define CANVAS_W 800
#define CANVAS_H 500

typedef struct {
    unsigned char r, g, b;
} Col;

typedef struct {
    char buf[512];
    int len;
    int cap;
    int numeric;
} Field;

#define GUI_IDLE 0
#define GUI_REC 1
#define GUI_LIVE 2
#define GUI_MAX_DISP 8
#define GUI_MAX_WIN 48

typedef struct {
    cplus_gfx_window gfx;
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    int tex_w;
    int tex_h;
    uint8_t *pv;
    uint32_t pv_seq;

    uint32_t display_id[GUI_MAX_DISP];
    char display_label[GUI_MAX_DISP][80];
    int display_count;
    int display_idx;

    uint32_t window_id[GUI_MAX_WIN];
    char window_label[GUI_MAX_WIN][80];
    int window_count;
    int window_idx;
    int use_window;

    int use_region;
    Field fx;
    Field fy;
    Field fw;
    Field fh;

    int fps_idx;
    int quality_idx;
    int width_idx;
    int cursor;
    int faststart;
    int exclude_self;

    Field output;
    Field url;
    Field key;
    CPLUS_NULLABLE Field *focus;

    char status[320];
    int status_err;

    char recent[3][160];
    int recent_n;

    int state;
    CobsRecorder rec;
    double t0;
    int64_t frames;
    int64_t keys;
    int64_t bytes;
    int dropped;
    char saved_line[160];
    char saved_meta[160];

    uint32_t self_window_id;
    int permission;
    int running;
} Gui;

/* ------------------------------------------------------------------ */
/* colours and primitives                                              */
/* ------------------------------------------------------------------ */

static const Col C_BG = { 15, 17, 23 };
static const Col C_PANEL = { 23, 26, 36 };
static const Col C_PANEL_HI = { 30, 34, 46 };
static const Col C_BORDER = { 46, 52, 68 };
static const Col C_TEXT = { 228, 233, 242 };
static const Col C_MUTED = { 132, 143, 163 };
static const Col C_DIM = { 88, 96, 112 };
static const Col C_ACCENT = { 96, 165, 250 };
static const Col C_CHIP = { 35, 40, 54 };
static const Col C_CHIP_ON = { 59, 130, 246 };
static const Col C_RED = { 239, 68, 68 };
static const Col C_RED_DARK = { 120, 32, 36 };
static const Col C_GREEN = { 52, 211, 153 };
static const Col C_FIELD = { 12, 14, 19 };
static const Col C_FIELD_ON = { 24, 32, 48 };

static void fill_rect(SDL_Renderer *ren, int x, int y, int w, int h, Col c) {
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, 255);
    SDL_FRect r;
    r.x = (float)x;
    r.y = (float)y;
    r.w = (float)w;
    r.h = (float)h;
    SDL_RenderFillRect(ren, &r);
}

static void stroke_rect(SDL_Renderer *ren, int x, int y, int w, int h, Col c) {
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, 255);
    SDL_FRect r;
    r.x = (float)x;
    r.y = (float)y;
    r.w = (float)w;
    r.h = (float)h;
    SDL_RenderRect(ren, &r);
}

static void panel(SDL_Renderer *ren, int x, int y, int w, int h) {
    fill_rect(ren, x, y, w, h, C_PANEL);
    stroke_rect(ren, x, y, w, h, C_BORDER);
}

static void text(SDL_Renderer *ren, int x, int y, const char *s, Col c) {
    if (s == NULL) return;
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, 255);
    SDL_RenderDebugText(ren, (float)x, (float)y, s);
}

static void text_right(SDL_Renderer *ren, int x_right, int y, const char *s, Col c) {
    int w = (int)strlen(s) * 8;
    text(ren, x_right - w, y, s, c);
}

/* Returns 1 exactly once when the click lands inside the rect. */
static int hit(int *clicked, int mx, int my, int x, int y, int w, int h) {
    if (*clicked == 0) return 0;
    if (mx < x || mx >= x + w || my < y || my >= y + h) return 0;
    *clicked = 0;
    return 1;
}

static int draw_button(SDL_Renderer *ren, int *clicked, int mx, int my, int x, int y, int w, int h,
                       const char *label, Col bg, Col fg) {
    int hover = (mx >= x && mx < x + w && my >= y && my < y + h);
    Col c = bg;
    if (hover) {
        if (c.r < 230) c.r = (unsigned char)(c.r + 18);
        if (c.g < 230) c.g = (unsigned char)(c.g + 18);
        if (c.b < 230) c.b = (unsigned char)(c.b + 18);
    }
    fill_rect(ren, x, y, w, h, c);
    stroke_rect(ren, x, y, w, h, C_BORDER);
    int tw = (int)strlen(label) * 8;
    text(ren, x + (w - tw) / 2, y + (h - 8) / 2, label, fg);
    return hit(clicked, mx, my, x, y, w, h);
}

static int draw_chip(SDL_Renderer *ren, int *clicked, int mx, int my, int x, int y, int w, int h,
                     const char *label, int on) {
    fill_rect(ren, x, y, w, h, on ? C_CHIP_ON : C_CHIP);
    stroke_rect(ren, x, y, w, h, on ? C_ACCENT : C_BORDER);
    int tw = (int)strlen(label) * 8;
    text(ren, x + (w - tw) / 2, y + (h - 8) / 2, label, on ? C_TEXT : C_MUTED);
    return hit(clicked, mx, my, x, y, w, h);
}

static int draw_check(SDL_Renderer *ren, int *clicked, int mx, int my, int x, int y,
                      const char *label, int on, int enabled) {
    fill_rect(ren, x, y, 10, 10, on ? C_CHIP_ON : C_FIELD);
    stroke_rect(ren, x, y, 10, 10, enabled ? C_ACCENT : C_BORDER);
    if (on) fill_rect(ren, x + 2, y + 2, 6, 6, C_TEXT);
    text(ren, x + 16, y + 1, label, enabled ? (on ? C_TEXT : C_MUTED) : C_DIM);
    if (!enabled) return 0;
    return hit(clicked, mx, my, x, y, 16 + (int)strlen(label) * 8, 12);
}

static void draw_field(SDL_Renderer *ren, Field *f, int *clicked, int mx, int my, int x, int y,
                       int w, int h, int active, int enabled) {
    fill_rect(ren, x, y, w, h, active ? C_FIELD_ON : C_FIELD);
    stroke_rect(ren, x, y, w, h, active ? C_ACCENT : C_BORDER);
    int maxc = (w - 8) / 8;
    int len = f->len;
    const char *start = f->buf;
    if (len > maxc) start = f->buf + (len - maxc);
    char shown[128];
    int n = (int)strlen(start);
    if (n > maxc) n = maxc;
    if (n > 120) n = 120;
    memcpy(shown, start, (size_t)n);
    shown[n] = '\0';
    text(ren, x + 4, y + (h - 8) / 2, shown, enabled ? C_TEXT : C_DIM);
    if (active) {
        int cxp = x + 4 + (n * 8);
        if (cxp > x + w - 4) cxp = x + w - 4;
        fill_rect(ren, cxp, y + 3, 1, h - 6, C_ACCENT);
    }
    if (enabled && hit(clicked, mx, my, x, y, w, h)) {
        /* caller handles focus via the returned click */
    }
}

/* ------------------------------------------------------------------ */
/* fields                                                              */
/* ------------------------------------------------------------------ */

static void field_init(Field *f, const char *s, int cap, int numeric) {
    memset(f, 0, sizeof(*f));
    f->cap = cap;
    f->numeric = numeric;
    snprintf(f->buf, sizeof(f->buf), "%s", s != NULL ? s : "");
    f->len = (int)strlen(f->buf);
}

static void field_append(Field *f, const char *t) {
    if (f == NULL || t == NULL) return;
    for (size_t i = 0; t[i] != '\0'; i++) {
        char c = t[i];
        if (f->numeric && (c < '0' || c > '9') && c != ',' && c != ' ') continue;
        if (c == '\n' || c == '\r') continue;
        if (f->len + 1 < f->cap && f->len + 1 < (int)sizeof(f->buf)) {
            f->buf[f->len] = c;
            f->len++;
            f->buf[f->len] = '\0';
        }
    }
}

static void field_backspace(Field *f) {
    if (f == NULL || f->len <= 0) return;
    f->len--;
    f->buf[f->len] = '\0';
}

static int field_int(Field *f, int fallback) {
    if (f == NULL || f->buf[0] == '\0') return fallback;
    CPLUS_NULLABLE char *end = NULL;
    long v = strtol(f->buf, &end, 10);
    if (end == f->buf) return fallback;
    return (int)v;
}

/* ------------------------------------------------------------------ */
/* tiny JSON field reader                                              */
/* ------------------------------------------------------------------ */

static int jg_num(const char *obj, const char *key, long long *out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    CPLUS_NULLABLE const char *p = strstr(obj, pat);
    if (p == NULL) return 0;
    size_t i = (size_t)(p - obj) + strlen(pat);
    if (obj[i] == '"') i++;
    int neg = 0;
    if (obj[i] == '-') {
        neg = 1;
        i++;
    }
    long long v = 0;
    int any = 0;
    while (obj[i] >= '0' && obj[i] <= '9') {
        v = v * 10 + (long long)(obj[i] - '0');
        i++;
        any = 1;
    }
    if (!any) return 0;
    *out = neg ? -v : v;
    return 1;
}

static int jg_str(const char *obj, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    CPLUS_NULLABLE const char *p = strstr(obj, pat);
    if (p == NULL) return 0;
    size_t i = (size_t)(p - obj) + strlen(pat);
    if (obj[i] != '"') {
        out[0] = '\0';
        return 0;
    }
    i++;
    size_t o = 0;
    while (obj[i] != '\0' && obj[i] != '"') {
        if (obj[i] == '\\' && obj[i + 1] != '\0') i++;
        if (o + 1 < cap) out[o++] = obj[i];
        i++;
    }
    out[o] = '\0';
    return 1;
}

static void gui_load_sources(Gui *g) {
    size_t cap = 262144;
    char *buf = (char *)malloc(cap);
    if (buf == NULL) return;
    g->display_count = 0;
    g->window_count = 0;
    if (cobs_list_displays_json(buf, cap) > 0) {
        size_t off = 0;
        while (g->display_count < GUI_MAX_DISP) {
            const char *p = strchr(buf + off, '{');
            if (p == NULL) break;
            const char *e = strchr(p, '}');
            if (e == NULL) break;
            char obj[2048];
            size_t len = (size_t)(e - p + 1);
            if (len >= sizeof(obj)) len = sizeof(obj) - 1;
            memcpy(obj, p, len);
            obj[len] = '\0';
            long long id = 0, w = 0, h = 0;
            char name[64];
            name[0] = '\0';
            if (jg_num(obj, "id", &id) && jg_num(obj, "width", &w) && jg_num(obj, "height", &h)) {
                jg_str(obj, "name", name, sizeof(name));
                int i = g->display_count;
                g->display_id[i] = (uint32_t)id;
                snprintf(g->display_label[i], sizeof(g->display_label[i]), "%s %lldx%lld",
                         name[0] ? name : "Display", w, h);
                g->display_count++;
            }
            off = (size_t)(e - buf) + 1;
            if (off >= cap) break;
        }
    }
    if (cobs_list_windows_json(buf, cap, 1) > 0) {
        size_t off = 0;
        while (g->window_count < GUI_MAX_WIN) {
            const char *p = strchr(buf + off, '{');
            if (p == NULL) break;
            const char *e = strchr(p, '}');
            if (e == NULL) break;
            char obj[4096];
            size_t len = (size_t)(e - p + 1);
            if (len >= sizeof(obj)) len = sizeof(obj) - 1;
            memcpy(obj, p, len);
            obj[len] = '\0';
            long long id = 0;
            char app[64], title[160];
            app[0] = '\0';
            title[0] = '\0';
            if (jg_num(obj, "id", &id)) {
                jg_str(obj, "app", app, sizeof(app));
                jg_str(obj, "title", title, sizeof(title));
                int i = g->window_count;
                g->window_id[i] = (uint32_t)id;
                snprintf(g->window_label[i], sizeof(g->window_label[i]), "%s - %s",
                         app[0] ? app : "App", title[0] ? title : "(untitled)");
                g->window_count++;
            }
            off = (size_t)(e - buf) + 1;
            if (off >= cap) break;
        }
    }
    free(buf);
    if (g->display_idx >= g->display_count) g->display_idx = 0;
    if (g->window_idx >= g->window_count) g->window_idx = 0;
}

/* ------------------------------------------------------------------ */
/* capture plan                                                        */
/* ------------------------------------------------------------------ */

static int even_up(int v) {
    return (v + 1) & ~1;
}

static void set_status(Gui *g, int is_err, const char *msg) {
    snprintf(g->status, sizeof(g->status), "%s", msg);
    g->status_err = is_err;
}

static const int GUI_FPS[4] = { 15, 24, 30, 60 };
static const int GUI_WIDTH[4] = { 1280, 1920, 2560, 0 };
static const double GUI_BPP[4] = { 0.015, 0.035, 0.060, 0.100 };

static int gui_build_opts(Gui *g, int preview_only, cobs_capture_opts *o, CPLUS_NULLABLE int *out_w,
                          CPLUS_NULLABLE int *out_h, CPLUS_NULLABLE int *fps_out,
                          CPLUS_NULLABLE int64_t *bitrate_out, CPLUS_NULLABLE int *keyint_out,
                          char *err, size_t cap) {
    int fps = GUI_FPS[g->fps_idx & 3];
    double scale = 1.0;
    int w = 0, h = 0;
    memset(o, 0, sizeof(*o));
    if (g->use_window && g->window_count > 0) {
        uint32_t wid = g->window_id[g->window_idx];
        int pw = 0, ph = 0;
        if (cobs_window_info(wid, &pw, &ph, &scale, err, cap) != COBS_OK) return 1;
        o->window_id = wid;
        w = even_up((int)((double)pw * scale));
        h = even_up((int)((double)ph * scale));
    } else {
        if (g->display_count == 0) {
            snprintf(err, cap, "no display available");
            return 1;
        }
        uint32_t did = g->display_id[g->display_idx];
        int pw = 0, ph = 0, ptw = 0, pth = 0;
        if (cobs_display_info(did, &pw, &ph, &ptw, &pth, &scale) != COBS_OK) {
            snprintf(err, cap, "cannot query the selected display");
            return 1;
        }
        o->display_id = did;
        if (g->use_region) {
            int rx = field_int(&g->fx, 0), ry = field_int(&g->fy, 0);
            int rw = field_int(&g->fw, 0), rh = field_int(&g->fh, 0);
            if (rw < 1 || rh < 1) {
                snprintf(err, cap, "region width and height must be positive");
                return 1;
            }
            if (rx < 0 || ry < 0 || rx + rw > ptw + 1 || ry + rh > pth + 1) {
                snprintf(err, cap, "region is outside the %dx%d point display", ptw, pth);
                return 1;
            }
            o->has_region = 1;
            o->rx = rx;
            o->ry = ry;
            o->rw = rw;
            o->rh = rh;
            w = even_up((int)((double)rw * scale));
            h = even_up((int)((double)rh * scale));
        } else {
            w = pw;
            h = ph;
        }
    }
    int mw = GUI_WIDTH[g->width_idx & 3];
    o->max_width = mw;
    if (mw > 0 && w > mw) {
        double factor = (double)mw / (double)w;
        w = even_up((int)((double)w * factor));
        h = even_up((int)((double)h * factor));
    }
    if (w < 16 || h < 16) {
        snprintf(err, cap, "computed output is smaller than 16x16");
        return 1;
    }
    if (w > 8192 || h > 8192) {
        snprintf(err, cap, "computed output is larger than 8192x8192");
        return 1;
    }
    o->fps = fps;
    o->keyint = fps * 2;
    o->cursor = g->cursor;
    o->profile = 1;
    o->exclude_window = g->exclude_self ? (int32_t)g->self_window_id : 0;
    o->preview_only = preview_only ? 1 : 0;
    double bpp = GUI_BPP[g->quality_idx & 3];
    double b = (double)w * (double)h * (double)fps * bpp;
    if (b < 150000.0) b = 150000.0;
    if (b > 80000000.0) b = 80000000.0;
    int64_t bitrate = (int64_t)(b / 1000.0 + 0.5) * 1000;
    o->bitrate_bps = (int32_t)bitrate;
    if (bitrate_out != NULL) *bitrate_out = bitrate;
    if (out_w != NULL) *out_w = w;
    if (out_h != NULL) *out_h = h;
    if (fps_out != NULL) *fps_out = fps;
    if (keyint_out != NULL) *keyint_out = o->keyint;
    return 0;
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void fmt_bytes(int64_t b, char *dst, size_t dstcap) {
    if (b >= 1024 * 1024) snprintf(dst, dstcap, "%.2f MB", (double)b / 1048576.0);
    else if (b >= 1024) snprintf(dst, dstcap, "%.1f KB", (double)b / 1024.0);
    else snprintf(dst, dstcap, "%lld B", (long long)b);
}

/* ------------------------------------------------------------------ */
/* capture lifecycle                                                   */
/* ------------------------------------------------------------------ */

static int gui_start_preview(Gui *g) {
    cobs_capture_opts o;
    char err[256];
    err[0] = '\0';
    if (gui_build_opts(g, 1, &o, NULL, NULL, NULL, NULL, NULL, err, sizeof(err))) {
        set_status(g, 1, err);
        return 0;
    }
    o.bitrate_bps = 1000000;
    cobs_preview_enable(430);
    if (cobs_capture_start(&o, NULL, NULL, err, sizeof(err)) != COBS_OK) {
        set_status(g, 1, err[0] ? err : "cannot start the preview");
        return 0;
    }
    return 1;
}

static void push_recent(Gui *g, const char *line) {
    for (int i = 2; i > 0; i--) snprintf(g->recent[i], sizeof(g->recent[i]), "%s", g->recent[i - 1]);
    snprintf(g->recent[0], sizeof(g->recent[0]), "%s", line);
    if (g->recent_n < 3) g->recent_n++;
}

static void gui_after_stop(Gui *g, int was_stream, const char *err) {
    cobs_capture_stats st;
    cobs_capture_get_stats(&st);
    cobs_capture_stop();
    char cerr[256];
    cerr[0] = '\0';
    int rc = rec_close(&g->rec, cerr, sizeof(cerr));
    double wall = now_s() - g->t0;
    int64_t frames = g->rec.frames;
    int64_t keys = g->rec.keyframes;
    int64_t bytes = g->rec.bytes;
    g->frames = frames;
    g->keys = keys;
    g->bytes = bytes;
    g->dropped = (int)st.frames_dropped;
    g->state = GUI_IDLE;
    if (g->rec.failed) {
        set_status(g, 1, g->rec.last_err[0] ? g->rec.last_err : "capture failed");
    } else if (!was_stream && rc != 0) {
        set_status(g, 1, cerr[0] ? cerr : "failed to finalize the MP4");
    } else {
        char sizebuf[32];
        fmt_bytes(bytes, sizebuf, sizeof(sizebuf));
        if (was_stream) {
            snprintf(g->saved_line, sizeof(g->saved_line), "Stream finished: %lld frames", (long long)frames);
            snprintf(g->saved_meta, sizeof(g->saved_meta), "%s sent in %.1f s", sizebuf, wall);
            snprintf(g->status, sizeof(g->status), "Stream finished: %lld frames sent in %.1f s",
                     (long long)frames, wall);
        } else {
            const char *base = g->rec.mp4.path;
            const char *slash = strrchr(base, '/');
            if (slash != NULL) base = slash + 1;
            snprintf(g->saved_line, sizeof(g->saved_line), "Saved %.25s", base);
            snprintf(g->saved_meta, sizeof(g->saved_meta), "%s, %.1f s, %lld frames", sizebuf, wall,
                     (long long)frames);
            snprintf(g->status, sizeof(g->status), "Recording saved: %s", base);
            char line[160];
            snprintf(line, sizeof(line), "%.26s", base);
            push_recent(g, line);
        }
        g->status_err = 0;
    }
    (void)err;
    gui_start_preview(g);
}

static void gui_start_record(Gui *g) {
    if (g->state != GUI_IDLE) return;
    if (!g->permission) {
        set_status(g, 1, "Screen Recording permission is not granted (System Settings > Privacy & Security)");
        return;
    }
    cobs_capture_opts o;
    char err[256];
    err[0] = '\0';
    int ow = 0, oh = 0, fps = 30;
    int64_t bitrate = 0;
    if (gui_build_opts(g, 0, &o, &ow, &oh, &fps, &bitrate, NULL, err, sizeof(err))) {
        set_status(g, 1, err);
        return;
    }
    cobs_capture_stop();
    if (rec_open_file(&g->rec, g->output.buf, g->faststart, 1, ow, oh, fps, err, sizeof(err)) != MP4_OK) {
        set_status(g, 1, err[0] ? err : "cannot create the output file");
        gui_start_preview(g);
        return;
    }
    cobs_preview_enable(430);
    if (cobs_capture_start(&o, rec_on_sample, &g->rec, err, sizeof(err)) != COBS_OK) {
        rec_close(&g->rec, err, sizeof(err));
        if (err[0] == '\0') snprintf(err, sizeof(err), "capture failed to start");
        set_status(g, 1, err);
        gui_start_preview(g);
        return;
    }
    g->state = GUI_REC;
    g->t0 = now_s();
    g->saved_line[0] = '\0';
    g->saved_meta[0] = '\0';
    set_status(g, 0, "Recording - press the button or R to stop");
}

static void gui_start_stream(Gui *g) {
    if (g->state != GUI_IDLE) return;
    if (!g->permission) {
        set_status(g, 1, "Screen Recording permission is not granted (System Settings > Privacy & Security)");
        return;
    }
    cobs_capture_opts o;
    char err[256];
    err[0] = '\0';
    int ow = 0, oh = 0, fps = 30;
    if (gui_build_opts(g, 0, &o, &ow, &oh, &fps, NULL, NULL, err, sizeof(err))) {
        set_status(g, 1, err);
        return;
    }
    if (g->url.buf[0] == '\0') {
        set_status(g, 1, "Enter an RTMP URL first (rtmp://host:1935/live)");
        return;
    }
    set_status(g, 0, "Connecting to the RTMP server...");
    cobs_capture_stop();
    if (rec_open_stream(&g->rec, g->url.buf, g->key.buf, ow, oh, fps, err, sizeof(err)) != RTMP_OK) {
        set_status(g, 1, err[0] ? err : "cannot connect to the RTMP server");
        gui_start_preview(g);
        return;
    }
    cobs_preview_enable(430);
    if (cobs_capture_start(&o, rec_on_sample, &g->rec, err, sizeof(err)) != COBS_OK) {
        rec_close(&g->rec, err, sizeof(err));
        if (err[0] == '\0') snprintf(err, sizeof(err), "capture failed to start");
        set_status(g, 1, err);
        gui_start_preview(g);
        return;
    }
    g->state = GUI_LIVE;
    g->t0 = now_s();
    g->saved_line[0] = '\0';
    g->saved_meta[0] = '\0';
    set_status(g, 0, "Live on RTMP - press the button or S to stop");
}

static void gui_toggle_record(Gui *g) {
    if (g->state == GUI_REC) gui_after_stop(g, 0, "");
    else if (g->state == GUI_IDLE) gui_start_record(g);
}

static void gui_toggle_stream(Gui *g) {
    if (g->state == GUI_LIVE) gui_after_stop(g, 1, "");
    else if (g->state == GUI_IDLE) gui_start_stream(g);
}

static void gui_stop_all(Gui *g) {
    if (g->state == GUI_REC) gui_after_stop(g, 0, "");
    else if (g->state == GUI_LIVE) gui_after_stop(g, 1, "");
    else cobs_capture_stop();
}

static void gui_default_output(Gui *g) {
    const char *home = getenv("HOME");
    char dir[400];
    if (home != NULL) {
        snprintf(dir, sizeof(dir), "%s/Movies", home);
        struct stat stt;
        if (stat(dir, &stt) != 0 || !S_ISDIR(stt.st_mode)) snprintf(dir, sizeof(dir), "%s", home);
    } else {
        snprintf(dir, sizeof(dir), ".");
    }
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tmv);
    char path[512];
    snprintf(path, sizeof(path), "%s/cobs-%s.mp4", dir, stamp);
    field_init(&g->output, path, 500, 0);
}

/* ------------------------------------------------------------------ */
/* drawing                                                             */
/* ------------------------------------------------------------------ */

static void draw_gui(Gui *g, SDL_Renderer *ren, int mx, int my, int *clicked) {
    fill_rect(ren, 0, 0, CANVAS_W, CANVAS_H, C_BG);

    /* ---------------- top bar ---------------- */
    fill_rect(ren, 0, 0, CANVAS_W, 30, C_PANEL);
    fill_rect(ren, 0, 30, CANVAS_W, 1, C_BORDER);
    SDL_SetRenderDrawColor(ren, C_ACCENT.r, C_ACCENT.g, C_ACCENT.b, 255);
    SDL_FRect dot;
    dot.x = 12; dot.y = 11; dot.w = 8; dot.h = 8;
    SDL_RenderFillRect(ren, &dot);
    text(ren, 28, 11, "cobs", C_TEXT);
    text(ren, 64, 11, "screen recorder & RTMP broadcaster", C_MUTED);
    char st[64];
    Col stc = C_MUTED;
    if (g->state == GUI_REC) {
        snprintf(st, sizeof(st), "REC %04.1f s", now_s() - g->t0);
        stc = C_RED;
    } else if (g->state == GUI_LIVE) {
        snprintf(st, sizeof(st), "LIVE %04.1f s", now_s() - g->t0);
        stc = C_GREEN;
    } else {
        snprintf(st, sizeof(st), "IDLE");
    }
    text_right(ren, CANVAS_W - 12, 11, st, stc);

    /* ---------------- left panel ---------------- */
    panel(ren, 10, 38, 232, 412);
    int lx = 18;
    text(ren, lx, 46, "SOURCE", C_ACCENT);

    /* display selector */
    fill_rect(ren, lx, 60, 216, 18, C_FIELD);
    stroke_rect(ren, lx, 60, 216, 18, C_BORDER);
    text(ren, lx + 4, 65, "<", C_ACCENT);
    text(ren, lx + 204, 65, ">", C_ACCENT);
    char dlabel[64];
    if (g->display_count > 0) {
        snprintf(dlabel, sizeof(dlabel), "%s", g->display_label[g->display_idx]);
        if (strlen(dlabel) > 22) dlabel[22] = '\0';
    } else {
        snprintf(dlabel, sizeof(dlabel), "(no displays)");
    }
    text(ren, lx + 18, 65, dlabel, C_TEXT);
    if (hit(clicked, mx, my, lx, 60, 22, 18) && g->display_count > 1) {
        if (g->state == GUI_IDLE) {
            g->display_idx = (g->display_idx + g->display_count - 1) % g->display_count;
            cobs_capture_stop();
            gui_start_preview(g);
        }
    }
    if (hit(clicked, mx, my, lx + 194, 60, 22, 18) && g->display_count > 1) {
        if (g->state == GUI_IDLE) {
            g->display_idx = (g->display_idx + 1) % g->display_count;
            cobs_capture_stop();
            gui_start_preview(g);
        }
    }
    if (g->state != GUI_IDLE) {
        fill_rect(ren, lx + 1, 61, 214, 16, C_PANEL);
        text(ren, lx + 18, 65, dlabel, C_DIM);
        text(ren, lx + 4, 65, "<", C_DIM);
        text(ren, lx + 204, 65, ">", C_DIM);
    }

    /* window capture */
    if (draw_check(ren, clicked, mx, my, lx, 86, "Capture a window", g->use_window, 1)) {
        g->use_window = !g->use_window;
        if (g->state == GUI_IDLE) {
            cobs_capture_stop();
            gui_start_preview(g);
        }
    }
    if (g->use_window) {
        fill_rect(ren, lx, 100, 216, 18, C_FIELD);
        stroke_rect(ren, lx, 100, 216, 18, C_BORDER);
        text(ren, lx + 4, 105, "<", C_ACCENT);
        text(ren, lx + 204, 105, ">", C_ACCENT);
        char wlabel[64];
        if (g->window_count > 0) snprintf(wlabel, sizeof(wlabel), "%s", g->window_label[g->window_idx]);
        else snprintf(wlabel, sizeof(wlabel), "(no windows)");
        if (strlen(wlabel) > 22) wlabel[22] = '\0';
        text(ren, lx + 18, 105, wlabel, C_TEXT);
        if (g->window_count > 1 && hit(clicked, mx, my, lx, 100, 22, 18) && g->state == GUI_IDLE) {
            g->window_idx = (g->window_idx + g->window_count - 1) % g->window_count;
            cobs_capture_stop();
            gui_start_preview(g);
        }
        if (g->window_count > 1 && hit(clicked, mx, my, lx + 194, 100, 22, 18) && g->state == GUI_IDLE) {
            g->window_idx = (g->window_idx + 1) % g->window_count;
            cobs_capture_stop();
            gui_start_preview(g);
        }
    } else {
        text(ren, lx, 105, "window capture is off", C_DIM);
    }

    /* region */
    if (draw_check(ren, clicked, mx, my, lx, 126, "Region (display points)", g->use_region, !g->use_window)) {
        g->use_region = !g->use_region;
        if (g->state == GUI_IDLE) {
            cobs_capture_stop();
            gui_start_preview(g);
        }
    }
    int reg_on = g->use_region && !g->use_window;
    text(ren, lx, 144, "X", reg_on ? C_MUTED : C_DIM);
    draw_field(ren, &g->fx, clicked, mx, my, lx + 12, 140, 44, 16, g->focus == &g->fx, reg_on);
    text(ren, lx + 66, 144, "Y", reg_on ? C_MUTED : C_DIM);
    draw_field(ren, &g->fy, clicked, mx, my, lx + 78, 140, 44, 16, g->focus == &g->fy, reg_on);
    text(ren, lx + 132, 144, "W", reg_on ? C_MUTED : C_DIM);
    draw_field(ren, &g->fw, clicked, mx, my, lx + 144, 140, 44, 16, g->focus == &g->fw, reg_on);
    text(ren, lx, 162, "H", reg_on ? C_MUTED : C_DIM);
    draw_field(ren, &g->fh, clicked, mx, my, lx + 12, 158, 44, 16, g->focus == &g->fh, reg_on);
    text(ren, lx + 66, 162, "top-left origin", reg_on ? C_MUTED : C_DIM);

    /* video settings */
    text(ren, lx, 186, "VIDEO", C_ACCENT);
    text(ren, lx, 204, "FPS", C_MUTED);
    {
        static const char *fps_lbl[4] = { "15", "24", "30", "60" };
        for (int i = 0; i < 4; i++) {
            if (draw_chip(ren, clicked, mx, my, lx + 48 + i * 32, 200, 28, 16, fps_lbl[i], g->fps_idx == i)) {
                g->fps_idx = i;
                if (g->state == GUI_IDLE) {
                    cobs_capture_stop();
                    gui_start_preview(g);
                }
            }
        }
    }
    text(ren, lx, 224, "Quality", C_MUTED);
    {
        static const char *q_lbl[4] = { "lo", "med", "hi", "ultra" };
        static const int q_w[4] = { 26, 34, 26, 42 };
        int x = lx + 58;
        for (int i = 0; i < 4; i++) {
            if (draw_chip(ren, clicked, mx, my, x, 220, q_w[i], 16, q_lbl[i], g->quality_idx == i)) g->quality_idx = i;
            x += q_w[i] + 4;
        }
    }
    text(ren, lx, 244, "Width", C_MUTED);
    {
        static const char *w_lbl[4] = { "1280", "1920", "2560", "full" };
        for (int i = 0; i < 4; i++) {
            if (draw_chip(ren, clicked, mx, my, lx + 48 + i * 42, 240, 38, 16, w_lbl[i], g->width_idx == i)) {
                g->width_idx = i;
                if (g->state == GUI_IDLE) {
                    cobs_capture_stop();
                    gui_start_preview(g);
                }
            }
        }
    }
    if (draw_check(ren, clicked, mx, my, lx, 266, "Show the mouse pointer", g->cursor, 1)) g->cursor = !g->cursor;

    /* output */
    text(ren, lx, 290, "OUTPUT", C_ACCENT);
    draw_field(ren, &g->output, clicked, mx, my, lx, 304, 216, 18, g->focus == &g->output, 1);
    if (draw_check(ren, clicked, mx, my, lx, 330, "Fast start (moov first)", g->faststart, 1)) g->faststart = !g->faststart;
    if (draw_check(ren, clicked, mx, my, lx, 346, "Exclude this window", g->exclude_self, 1)) g->exclude_self = !g->exclude_self;
    text(ren, lx, 372, "Click a field to type.", C_DIM);
    text(ren, lx, 386, "R record · S live · Q quit", C_DIM);
    if (!g->permission) {
        text(ren, lx, 408, "Screen Recording permission missing!", C_RED);
        text(ren, lx, 420, "Grant it in System Settings > Privacy.", C_RED);
    }

    /* ---------------- centre panel ---------------- */
    panel(ren, 250, 38, 290, 412);
    int cx = 258;
    fill_rect(ren, cx, 46, 274, 171, C_FIELD);
    stroke_rect(ren, cx, 46, 274, 171, g->state == GUI_REC ? C_RED : C_BORDER);
    if (g->tex != NULL && g->tex_w > 0 && g->tex_h > 0) {
        double sx = 274.0 / (double)g->tex_w;
        double sy = 171.0 / (double)g->tex_h;
        double s = sx < sy ? sx : sy;
        int dw = (int)((double)g->tex_w * s);
        int dh = (int)((double)g->tex_h * s);
        SDL_FRect dst;
        dst.x = (float)(cx + (274 - dw) / 2);
        dst.y = (float)(46 + (171 - dh) / 2);
        dst.w = (float)dw;
        dst.h = (float)dh;
        SDL_RenderTexture(ren, g->tex, NULL, &dst);
    } else {
        text(ren, cx + 70, 126, "starting live preview...", C_DIM);
    }
    if (g->state == GUI_REC) {
        fill_rect(ren, cx + 6, 52, 36, 12, C_RED);
        text(ren, cx + 10, 54, "REC", C_TEXT);
    } else if (g->state == GUI_LIVE) {
        fill_rect(ren, cx + 6, 52, 40, 12, C_GREEN);
        text(ren, cx + 10, 54, "LIVE", C_BG);
    }

    /* plan summary */
    {
        cobs_capture_opts o;
        char perr[128];
        int ow = 0, oh = 0, fps = 30;
        int64_t br = 0;
        if (gui_build_opts(g, 0, &o, &ow, &oh, &fps, &br, NULL, perr, sizeof(perr)) == 0) {
            char line[128];
            snprintf(line, sizeof(line), "%dx%d  H.264 High  %d fps", ow, oh, fps);
            text(ren, cx, 226, line, C_TEXT);
            snprintf(line, sizeof(line), "target %.2f Mbps, keyint %d", (double)br / 1e6, fps * 2);
            text(ren, cx, 238, line, C_MUTED);
        } else {
            text(ren, cx, 226, perr, C_RED);
        }
    }

    /* record button */
    if (g->state == GUI_REC) {
        if (draw_button(ren, clicked, mx, my, cx, 260, 274, 32, "Stop recording", C_RED_DARK, C_TEXT)) {
            gui_toggle_record(g);
        }
    } else {
        if (draw_button(ren, clicked, mx, my, cx, 260, 274, 32, "Start recording", C_RED, C_TEXT)) {
            gui_toggle_record(g);
        }
    }

    /* live stats */
    if (g->state != GUI_IDLE) {
        cobs_capture_stats st;
        cobs_capture_get_stats(&st);
        double wall = now_s() - g->t0;
        if (wall < 0.05) wall = 0.05;
        char line[128];
        char sizebuf[32];
        fmt_bytes(st.bytes_encoded, sizebuf, sizeof(sizebuf));
        double mbps = (double)st.bytes_encoded * 8.0 / wall / 1e6;
        double fps_now = (double)st.frames_encoded / wall;
        snprintf(line, sizeof(line), "%02d:%04.1f  %lld frames  %d dropped",
                 (int)(wall / 60.0), wall - (double)((int)(wall / 60.0)) * 60.0,
                 (long long)st.frames_encoded, (int)st.frames_dropped);
        text(ren, cx, 306, line, g->state == GUI_REC ? C_RED : C_GREEN);
        snprintf(line, sizeof(line), "%s · %.2f Mbps · %.1f fps", sizebuf, mbps, fps_now);
        text(ren, cx, 322, line, C_TEXT);
        if (g->rec.failed) text(ren, cx, 338, g->rec.last_err, C_RED);
    } else if (g->saved_line[0] != '\0') {
        text(ren, cx, 302, g->saved_line, C_GREEN);
        text(ren, cx, 316, g->saved_meta, C_MUTED);
    } else {
        text(ren, cx, 306, "Pick a source, then Start recording", C_MUTED);
        text(ren, cx, 320, "or go live over RTMP on the right.", C_MUTED);
    }
    text(ren, cx, 352, "H.264 High, avcC/stss index in MP4", C_DIM);
    text(ren, cx, 364, "Fast start moves moov before mdat.", C_DIM);

    /* ---------------- right panel ---------------- */
    panel(ren, 550, 38, 240, 412);
    int rx = 558;
    text(ren, rx, 46, "STREAM (RTMP)", C_ACCENT);
    text(ren, rx, 66, "Server URL", C_MUTED);
    draw_field(ren, &g->url, clicked, mx, my, rx, 78, 224, 18, g->focus == &g->url, g->state == GUI_IDLE);
    text(ren, rx, 104, "Stream key", C_MUTED);
    draw_field(ren, &g->key, clicked, mx, my, rx, 116, 224, 18, g->focus == &g->key, g->state == GUI_IDLE);
    if (g->state == GUI_LIVE) {
        if (draw_button(ren, clicked, mx, my, rx, 146, 224, 30, "Stop streaming", C_RED_DARK, C_TEXT)) {
            gui_toggle_stream(g);
        }
    } else {
        if (draw_button(ren, clicked, mx, my, rx, 146, 224, 30, "Go live", C_CHIP_ON, C_TEXT)) {
            gui_toggle_stream(g);
        }
    }
    if (g->state == GUI_LIVE) {
        cobs_capture_stats st;
        cobs_capture_get_stats(&st);
        double wall = now_s() - g->t0;
        if (wall < 0.05) wall = 0.05;
        char line[128];
        char sizebuf[32];
        fmt_bytes(st.bytes_encoded, sizebuf, sizeof(sizebuf));
        snprintf(line, sizeof(line), "Published %lld frames, %s", (long long)st.frames_encoded, sizebuf);
        text(ren, rx, 186, line, C_TEXT);
        snprintf(line, sizeof(line), "%.2f Mbps up, %d dropped", (double)st.bytes_encoded * 8.0 / wall / 1e6,
                 (int)st.frames_dropped);
        text(ren, rx, 200, line, C_MUTED);
        text(ren, rx, 214, g->key.buf, C_DIM);
    } else {
        text(ren, rx, 186, "FLV/AVC video over RTMP 1.0", C_DIM);
        text(ren, rx, 198, "handshake, connect, publish,", C_DIM);
        text(ren, rx, 210, "AVC sequence header + tags", C_DIM);
    }
    text(ren, rx, 236, "RECENT RECORDINGS", C_ACCENT);
    for (int i = 0; i < g->recent_n; i++) {
        char line[96];
        snprintf(line, sizeof(line), "%.26s", g->recent[i]);
        text(ren, rx, 252 + i * 22, line, C_MUTED);
        if (strlen(g->recent[i]) > 26) {
            char line2[96];
            snprintf(line2, sizeof(line2), "%.26s", g->recent[i] + 26);
            text(ren, rx + 8, 264 + i * 22, line2, C_DIM);
        }
    }
    if (g->recent_n == 0) text(ren, rx, 256, "nothing recorded yet", C_DIM);

    /* ---------------- bottom bar ---------------- */
    fill_rect(ren, 0, CANVAS_H - 34, CANVAS_W, 34, C_PANEL);
    fill_rect(ren, 0, CANVAS_H - 34, CANVAS_W, 1, C_BORDER);
    char status_short[68];
    snprintf(status_short, sizeof(status_short), "%.65s", g->status[0] ? g->status : "Ready");
    text(ren, 12, CANVAS_H - 23, status_short, g->status_err ? C_RED : C_MUTED);
    text_right(ren, CANVAS_W - 12, CANVAS_H - 23, "cobs 1.0.0  ·  C+ 0.3.3-alpha  ·  SDL3", C_DIM);
}

/* ------------------------------------------------------------------ */
/* scripted input (automated GUI e2e tests)                            */
/* ------------------------------------------------------------------ */

typedef struct {
    FILE *fp;
    double wait_until;
    char text_hold[512];
    int done;
} GuiScript;

static void gui_script_init(GuiScript *sc, CPLUS_NULLABLE const char *path) {
    memset(sc, 0, sizeof(*sc));
    if (path == NULL) return;
    sc->fp = fopen(path, "r");
    if (sc->fp == NULL) fprintf(stderr, "cobs: warning: cannot open script '%s'\n", path);
}

static void gui_push_key(SDL_Keycode key) {
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.key = key;
    ev.key.scancode = SDL_GetScancodeFromKey(key, NULL);
    ev.key.down = true;
    SDL_PushEvent(&ev);
    SDL_zero(ev);
    ev.type = SDL_EVENT_KEY_UP;
    ev.key.key = key;
    ev.key.scancode = SDL_GetScancodeFromKey(key, NULL);
    ev.key.down = false;
    SDL_PushEvent(&ev);
}

/* Reads the next script command once the current wait has elapsed and pushes
 * the matching SDL events, so the normal event loop handles them. */
static void gui_script_pump(GuiScript *sc, int win_w, int win_h, int *running) {
    if (sc->fp == NULL || sc->done) return;
    double now = now_s();
    if (now < sc->wait_until) return;
    char line[512];
    if (fgets(line, sizeof(line), sc->fp) == NULL) {
        sc->done = 1;
        *running = 0;
        return;
    }
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
        line[n - 1] = '\0';
        n--;
    }
    if (n == 0 || line[0] == '#') return;
    char cmd[32];
    cmd[0] = '\0';
    double a = 0.0, b = 0.0;
    if (sscanf(line, "%31s", cmd) != 1) return;
    if (strcmp(cmd, "wait") == 0) {
        if (sscanf(line, "%*s %lf", &a) == 1) sc->wait_until = now + a;
    } else if (strcmp(cmd, "click") == 0) {
        if (sscanf(line, "%*s %lf %lf", &a, &b) == 2) {
            float wx = (float)(a * (double)win_w / (double)CANVAS_W);
            float wy = (float)(b * (double)win_h / (double)CANVAS_H);
            SDL_Event ev;
            SDL_zero(ev);
            ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            ev.button.button = SDL_BUTTON_LEFT;
            ev.button.down = true;
            ev.button.x = wx;
            ev.button.y = wy;
            ev.button.clicks = 1;
            SDL_PushEvent(&ev);
            SDL_zero(ev);
            ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
            ev.button.button = SDL_BUTTON_LEFT;
            ev.button.down = false;
            ev.button.x = wx;
            ev.button.y = wy;
            ev.button.clicks = 1;
            SDL_PushEvent(&ev);
        }
    } else if (strcmp(cmd, "key") == 0) {
        char kn[32];
        kn[0] = '\0';
        if (sscanf(line, "%*s %31s", kn) == 1) {
            SDL_Keycode k = SDLK_UNKNOWN;
            if (strcasecmp(kn, "escape") == 0) k = SDLK_ESCAPE;
            else if (strcasecmp(kn, "return") == 0) k = SDLK_RETURN;
            else if (strcasecmp(kn, "backspace") == 0) k = SDLK_BACKSPACE;
            else if (strcasecmp(kn, "space") == 0) k = SDLK_SPACE;
            else if (kn[0] != '\0' && kn[1] == '\0') k = (SDL_Keycode)(kn[0] | 0x20);
            if (k != SDLK_UNKNOWN) gui_push_key(k);
            else fprintf(stderr, "cobs: script: unknown key '%s'\n", kn);
        }
    } else if (strcmp(cmd, "text") == 0) {
        const char *t = line + 4;
        while (*t == ' ') t++;
        snprintf(sc->text_hold, sizeof(sc->text_hold), "%s", t);
        SDL_Event ev;
        SDL_zero(ev);
        ev.type = SDL_EVENT_TEXT_INPUT;
        ev.text.text = sc->text_hold;
        SDL_PushEvent(&ev);
    } else if (strcmp(cmd, "quit") == 0) {
        sc->done = 1;
        *running = 0;
    } else {
        fprintf(stderr, "cobs: script: unknown command '%s'\n", cmd);
    }
}

/* ------------------------------------------------------------------ */
/* entry point                                                         */
/* ------------------------------------------------------------------ */

int cobs_gui_main(int argc, char **argv) {
    CPLUS_NULLABLE const char *script_path = NULL;
    CPLUS_NULLABLE const char *output_path = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: cobs gui [--output <file.mp4>] [--script <file>]\n"
                   "Opens the SDL3 control panel: choose a source, preview it, record to MP4 or go live on RTMP.\n"
                   "  --output <file.mp4>  initial output path shown in the panel\n"
                   "  --script <file>      replay click/key/text commands for automated tests\n");
            return 0;
        }
        if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script_path = argv[++i];
        } else if (strcmp(argv[i], "--output") == 0 && i + 1 < argc) {
            output_path = argv[++i];
        } else {
            fprintf(stderr, "cobs: error: unknown gui option '%s' (see: cobs gui --help)\n", argv[i]);
            return 1;
        }
    }
    GuiScript script;
    gui_script_init(&script, script_path);
    Gui *g = (Gui *)calloc(1, sizeof(Gui));
    if (g == NULL) return 1;
    g->permission = cobs_platform_preflight();
    g->pv = (uint8_t *)malloc(1024u * 1024u * 4u);
    if (g->pv == NULL) {
        free(g);
        return 1;
    }
    if (!cplus_gfx_open(&g->gfx, "cobs - screen recorder & RTMP broadcaster", 1280, 800)) {
        fprintf(stderr, "cobs: error: cannot open an SDL3 window: %s\n", SDL_GetError());
        free(g->pv);
        free(g);
        return 1;
    }
    g->win = g->gfx.window;
    g->ren = g->gfx.renderer;
    SDL_SetWindowAspectRatio(g->win, (float)CANVAS_W / (float)CANVAS_H, (float)CANVAS_W / (float)CANVAS_H);
    SDL_StartTextInput(g->win);
    SDL_Window *nsw = (SDL_Window *)0;
    SDL_PropertiesID props = SDL_GetWindowProperties(g->win);
    void *nswin = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
    if (nswin != NULL) g->self_window_id = cobs_nswindow_number(nswin);
    (void)nsw;

    gui_load_sources(g);
    g->display_idx = 0;
    for (int i = 0; i < g->display_count; i++) {
        if (g->display_id[i] == 1) g->display_idx = i;
    }
    field_init(&g->fx, "0", 16, 1);
    field_init(&g->fy, "0", 16, 1);
    field_init(&g->fw, "1280", 16, 1);
    field_init(&g->fh, "800", 16, 1);
    field_init(&g->url, "rtmp://localhost:1935/live", 500, 0);
    field_init(&g->key, "live", 200, 0);
    gui_default_output(g);
    if (output_path != NULL) field_init(&g->output, output_path, 500, 0);
    g->fps_idx = 2;
    g->quality_idx = 2;
    g->width_idx = 1;
    g->cursor = 1;
    g->faststart = 1;
    g->exclude_self = 1;

    if (!g->permission) set_status(g, 1, "Screen Recording permission is missing - grant it in System Settings");
    else set_status(g, 0, "Ready - live preview is running");
    gui_start_preview(g);

    g->running = 1;
    while (g->running) {
        int win_w = 1280, win_h = 800;
        SDL_GetWindowSize(g->win, &win_w, &win_h);
        int out_w = 1280, out_h = 800;
        SDL_GetCurrentRenderOutputSize(g->ren, &out_w, &out_h);
        if (win_w < 100) win_w = 100;
        float k = (float)out_w / (float)CANVAS_W;
        SDL_SetRenderScale(g->ren, k, k);
        float mouse_k = (float)CANVAS_W / (float)win_w;

        int clicked = 0;
        int mx = 0, my = 0;
        if (script.fp != NULL) gui_script_pump(&script, win_w, win_h, &g->running);
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                g->running = 0;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                clicked = 1;
                mx = (int)((float)ev.button.x * mouse_k);
                my = (int)((float)ev.button.y * mouse_k);
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                if (g->focus != NULL) field_append(g->focus, ev.text.text);
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                if (g->focus != NULL) {
                    if (key == SDLK_BACKSPACE) field_backspace(g->focus);
                    else if (key == SDLK_RETURN || key == SDLK_ESCAPE) g->focus = NULL;
                } else {
                    if (key == SDLK_Q || key == SDLK_ESCAPE) {
                        g->running = 0;
                    } else if (key == SDLK_R) {
                        gui_toggle_record(g);
                    } else if (key == SDLK_S) {
                        gui_toggle_stream(g);
                    } else if (key == SDLK_P) {
                        cobs_platform_request();
                        g->permission = cobs_platform_preflight();
                    }
                }
            }
        }

        /* preview frame */
        int pw = 0, ph = 0;
        uint32_t seq = g->pv_seq;
        if (cobs_preview_pull(g->pv, 1024u * 1024u * 4u, &pw, &ph, &seq) == 1) {
            g->pv_seq = seq;
            if (g->tex == NULL || g->tex_w != pw || g->tex_h != ph) {
                if (g->tex != NULL) SDL_DestroyTexture(g->tex);
                g->tex = SDL_CreateTexture(g->ren, SDL_PIXELFORMAT_BGRA32, SDL_TEXTUREACCESS_STREAMING, pw, ph);
                g->tex_w = pw;
                g->tex_h = ph;
            }
            if (g->tex != NULL) SDL_UpdateTexture(g->tex, NULL, g->pv, pw * 4);
        }

        /* field focus from clicks (draw_field only draws; hit-test here) */
        int focus_clicked = 0;
        if (clicked) {
            int reg_on = g->use_region && !g->use_window;
            if (reg_on && mx >= 30 && mx < 74 && my >= 140 && my < 156) { g->focus = &g->fx; clicked = 0; }
            else if (reg_on && mx >= 96 && mx < 140 && my >= 140 && my < 156) { g->focus = &g->fy; clicked = 0; }
            else if (reg_on && mx >= 162 && mx < 206 && my >= 140 && my < 156) { g->focus = &g->fw; clicked = 0; }
            else if (reg_on && mx >= 30 && mx < 74 && my >= 158 && my < 174) { g->focus = &g->fh; clicked = 0; }
            else if (mx >= 18 && mx < 234 && my >= 304 && my < 322) { g->focus = &g->output; clicked = 0; }
            else if (g->state == GUI_IDLE && mx >= 558 && mx < 782 && my >= 78 && my < 96) { g->focus = &g->url; clicked = 0; }
            else if (g->state == GUI_IDLE && mx >= 558 && mx < 782 && my >= 116 && my < 134) { g->focus = &g->key; clicked = 0; }
            else {
                g->focus = NULL;
            }
        }
        (void)focus_clicked;

        SDL_SetRenderDrawColor(g->ren, 0, 0, 0, 255);
        SDL_RenderClear(g->ren);
        draw_gui(g, g->ren, mx, my, &clicked);
        SDL_RenderPresent(g->ren);
        SDL_Delay(10);
    }

    gui_stop_all(g);
    if (script.fp != NULL) fclose(script.fp);
    if (g->tex != NULL) SDL_DestroyTexture(g->tex);
    free(g->pv);
    cplus_gfx_close(&g->gfx);
    free(g);
    return 0;
}
