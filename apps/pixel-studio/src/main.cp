/*
 * pixel-studio — Modern C+ port of awesome-goose src/gui/pixel_studio (Goose).
 *
 * Three-pane pixel-art & sprite workstation: tool rail (Brush, Eraser, Fill
 * Bucket, Eyedropper, 1px/2px, Mirror X, Goose Sprite preset), interactive
 * pixel canvas with checkerboard/grid overlay, and a live 1:1 preview with a
 * 16-colour palette and RGB sliders. 16-level Undo/Redo, 16x16 & 24x24
 * canvases, PNG (16x crisp or 1:1) + binary PPM (P6) export dialog.
 *
 *   pixel-studio                    open the SDL3 window
 *   pixel-studio --selftest         headless logic/export checks
 *   pixel-studio --demo             start with the demo status line
 *   pixel-studio --frames N         render N frames then exit
 *   pixel-studio --shot FILE        save a PNG of the final frame
 *   pixel-studio --script FILE      drive real input events from a script
 *   pixel-studio --bench N          time N rendered frames (JSON row)
 *   pixel-studio --export-test FILE export the mascot as a 16x PNG and exit
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/stat.h>
#include "../../common/cui.hp"

#define MAX_GRID 24
#define MAX_CELLS 576
#define MAX_HIST 16

#define TOOL_BRUSH 0
#define TOOL_ERASER 1
#define TOOL_FILL 2
#define TOOL_PICKER 3

#define FMT_PNG_16X 0
#define FMT_PNG_1X 1
#define FMT_PPM 2

typedef struct {
    unsigned char r, g, b, a;
} PixelRGBA;

typedef struct {
    int grid_n;
    PixelRGBA pixels[MAX_CELLS];
} Snapshot;

typedef struct {
    int grid_n;
    PixelRGBA pixels[MAX_CELLS];
    int tool;
    int brush_size;
    int mirror_x;
    int show_grid;
    int col_r, col_g, col_b;
    Snapshot history[MAX_HIST];
    int hist_len;
    int hist_pos;
    int stroke_active;
    char status[96];
} StudioState;

static void set_status(StudioState *st, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(st->status, sizeof(st->status), fmt, ap);
    va_end(ap);
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int pixel_eq(PixelRGBA a, PixelRGBA b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

static PixelRGBA pixel_make(int r, int g, int b, int a) {
    PixelRGBA p;
    p.r = (unsigned char)r;
    p.g = (unsigned char)g;
    p.b = (unsigned char)b;
    p.a = (unsigned char)a;
    return p;
}

static PixelRGBA palette_color(int idx) {
    switch (idx) {
        case 0: return pixel_make(20, 24, 34, 255);    /* Deep Ink */
        case 1: return pixel_make(255, 255, 255, 255); /* Pure White */
        case 2: return pixel_make(165, 178, 198, 255); /* Cool Silver */
        case 3: return pixel_make(78, 92, 118, 255);   /* Slate */
        case 4: return pixel_make(239, 68, 68, 255);   /* Crimson */
        case 5: return pixel_make(249, 115, 22, 255);  /* Tangerine */
        case 6: return pixel_make(250, 204, 21, 255);  /* Gold */
        case 7: return pixel_make(132, 204, 22, 255);  /* Lime */
        case 8: return pixel_make(16, 185, 129, 255);  /* Emerald */
        case 9: return pixel_make(6, 182, 212, 255);   /* Cyan */
        case 10: return pixel_make(59, 130, 246, 255); /* Azure */
        case 11: return pixel_make(139, 92, 246, 255); /* Violet */
        case 12: return pixel_make(236, 72, 153, 255); /* Magenta */
        case 13: return pixel_make(180, 112, 64, 255); /* Chestnut */
        case 14: return pixel_make(254, 215, 170, 255);/* Peach */
        default: return pixel_make(56, 189, 248, 255); /* Sky Glow */
    }
}

static void push_snapshot(StudioState *st) {
    Snapshot snap;
    snap.grid_n = st->grid_n;
    memcpy(snap.pixels, st->pixels, sizeof(snap.pixels));
    if (st->hist_pos < st->hist_len)
        st->hist_len = st->hist_pos;
    if (st->hist_len < MAX_HIST) {
        st->history[st->hist_len] = snap;
        st->hist_len++;
        st->hist_pos = st->hist_len;
    } else {
        for (int i = 0; i < MAX_HIST - 1; i++)
            st->history[i] = st->history[i + 1];
        st->history[MAX_HIST - 1] = snap;
        st->hist_len = MAX_HIST;
        st->hist_pos = MAX_HIST;
    }
}

static int undo(StudioState *st) {
    if (st->hist_pos <= 1)
        return 0;
    st->hist_pos--;
    Snapshot *snap = &st->history[st->hist_pos - 1];
    st->grid_n = snap->grid_n;
    memcpy(st->pixels, snap->pixels, sizeof(st->pixels));
    set_status(st, "Undo applied.");
    return 1;
}

static int redo(StudioState *st) {
    if (st->hist_pos >= st->hist_len)
        return 0;
    Snapshot *snap = &st->history[st->hist_pos];
    st->hist_pos++;
    st->grid_n = snap->grid_n;
    memcpy(st->pixels, snap->pixels, sizeof(st->pixels));
    set_status(st, "Redo applied.");
    return 1;
}

static void clear_canvas(StudioState *st) {
    PixelRGBA z = pixel_make(0, 0, 0, 0);
    for (int i = 0; i < MAX_CELLS; i++)
        st->pixels[i] = z;
    push_snapshot(st);
    set_status(st, "Canvas cleared.");
}

static void set_pixel(StudioState *st, int x, int y, PixelRGBA col) {
    if (x < 0 || x >= st->grid_n || y < 0 || y >= st->grid_n)
        return;
    st->pixels[y * st->grid_n + x] = col;
    if (st->mirror_x) {
        int mx = st->grid_n - 1 - x;
        st->pixels[y * st->grid_n + mx] = col;
    }
}

static void apply_brush(StudioState *st, int cx, int cy, PixelRGBA col) {
    set_pixel(st, cx, cy, col);
    if (st->brush_size >= 2) {
        set_pixel(st, cx + 1, cy, col);
        set_pixel(st, cx, cy + 1, col);
        set_pixel(st, cx + 1, cy + 1, col);
    }
}

/* Non-recursive flood fill with an explicit FIFO of (x, y) pairs. */
static int flood_fill(StudioState *st, int sx, int sy, PixelRGBA fill_col) {
    if (sx < 0 || sx >= st->grid_n || sy < 0 || sy >= st->grid_n)
        return 0;
    PixelRGBA target = st->pixels[sy * st->grid_n + sx];
    if (pixel_eq(target, fill_col))
        return 0;
    int qx[4096];
    int qy[4096];
    int tail = 0;
    qx[tail] = sx;
    qy[tail] = sy;
    tail++;
    int head = 0;
    int painted = 0;
    while (head < tail) {
        int x = qx[head];
        int y = qy[head];
        head++;
        if (x < 0 || x >= st->grid_n || y < 0 || y >= st->grid_n)
            continue;
        int idx = y * st->grid_n + x;
        if (!pixel_eq(st->pixels[idx], target))
            continue;
        st->pixels[idx] = fill_col;
        painted++;
        if (tail + 4 <= 4096) {
            qx[tail] = x + 1; qy[tail] = y; tail++;
            qx[tail] = x - 1; qy[tail] = y; tail++;
            qx[tail] = x; qy[tail] = y + 1; tail++;
            qx[tail] = x; qy[tail] = y - 1; tail++;
        }
    }
    return painted;
}

static void load_goose_sprite(StudioState *st) {
    st->grid_n = 16;
    PixelRGBA z = pixel_make(0, 0, 0, 0);
    for (int i = 0; i < MAX_CELLS; i++)
        st->pixels[i] = z;

    /* 16x16 pixel art Goose with red adventurer cap & orange beak/feet */
    static const char *rows[16] = {
        ".....RRRRRR.....",
        "....RRRRRRRR....",
        "....RRRRRRRRRR..",
        "....KKKKKKKK....",
        "...KWWWWWWWWK...",
        "...KWWWKWWWWK...",
        "...KWWWWWWWWO...",
        "...KWWWWWWOOO...",
        "....KWWWWWWK....",
        "...KWWWWWWWWK...",
        "..KWWSSSSSSWWK..",
        "..KWWSSSSSSWWK..",
        "...KWWWWWWWWK...",
        "....KKKKKKKK....",
        ".....O....O.....",
        "....OO...OO....."
    };
    PixelRGBA c_red = pixel_make(239, 68, 68, 255);
    PixelRGBA c_blk = pixel_make(22, 26, 38, 255);
    PixelRGBA c_wht = pixel_make(248, 250, 252, 255);
    PixelRGBA c_shd = pixel_make(203, 213, 225, 255);
    PixelRGBA c_org = pixel_make(249, 115, 22, 255);
    PixelRGBA c_sky = pixel_make(30, 41, 62, 255);

    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            char ch = rows[y][x];
            PixelRGBA col = c_sky;
            if (ch == 'R') col = c_red;
            else if (ch == 'K') col = c_blk;
            else if (ch == 'W') col = c_wht;
            else if (ch == 'S') col = c_shd;
            else if (ch == 'O') col = c_org;
            st->pixels[y * 16 + x] = col;
        }
    }
    push_snapshot(st);
    set_status(st, "Loaded 16x16 Goose Mascot preset.");
}

static void studio_init(StudioState *st) {
    memset(st, 0, sizeof(*st));
    st->grid_n = 16;
    st->tool = TOOL_BRUSH;
    st->brush_size = 1;
    st->mirror_x = 0;
    st->show_grid = 1;
    st->col_r = 249;
    st->col_g = 115;
    st->col_b = 22;
    st->hist_len = 0;
    st->hist_pos = 0;
    st->stroke_active = 0;
    set_status(st, "Ready - Click & drag to paint.");
    load_goose_sprite(st);
}

static void hex_byte(int v, char *out) {
    static const char hex[] = "0123456789ABCDEF";
    int c = clamp_int(v, 0, 255);
    out[0] = hex[c / 16];
    out[1] = hex[c % 16];
    out[2] = 0;
}

/* ---------------- export helpers ---------------- */

static int build_ppm_bytes(const StudioState *st, unsigned char *out, int max_len) {
    char hdr[32];
    int hl = snprintf(hdr, sizeof(hdr), "P6\n%d %d\n255\n", st->grid_n, st->grid_n);
    int total = hl + st->grid_n * st->grid_n * 3;
    if (total > max_len)
        return -1;
    memcpy(out, hdr, (size_t)hl);
    int p = hl;
    for (int y = 0; y < st->grid_n; y++) {
        for (int x = 0; x < st->grid_n; x++) {
            PixelRGBA px = st->pixels[y * st->grid_n + x];
            if (px.a == 0) {
                out[p++] = 18;
                out[p++] = 22;
                out[p++] = 32;
            } else {
                out[p++] = px.r;
                out[p++] = px.g;
                out[p++] = px.b;
            }
        }
    }
    return p;
}

CPLUS_NULLABLE static unsigned char *build_rgba_bytes(const StudioState *st, int scale, int *out_dim) {
    int s = scale < 1 ? 1 : scale;
    int dim = st->grid_n * s;
    unsigned char *out = (unsigned char *)malloc((size_t)dim * (size_t)dim * 4u);
    if (out == NULL)
        return NULL;
    for (int oy = 0; oy < dim; oy++) {
        int sy = oy / s;
        for (int ox = 0; ox < dim; ox++) {
            int sx = ox / s;
            PixelRGBA px = st->pixels[sy * st->grid_n + sx];
            unsigned char *d = out + ((size_t)oy * (size_t)dim + (size_t)ox) * 4u;
            d[0] = px.r;
            d[1] = px.g;
            d[2] = px.b;
            d[3] = px.a;
        }
    }
    *out_dim = dim;
    return out;
}

static int write_bytes(const char *path, const unsigned char *data, int len) {
    FILE *fp = fopen(path, "wb");
    if (fp == NULL)
        return 0;
    size_t wrote = fwrite(data, 1, (size_t)len, fp);
    int closed = fclose(fp);
    return wrote == (size_t)len && closed == 0;
}

static int file_exists(const char *path) {
    struct stat sb;
    return stat(path, &sb) == 0;
}

static int export_sprite_file(const StudioState *st, const char *full_path, int fmt) {
    if (fmt == FMT_PPM) {
        unsigned char *ppm = (unsigned char *)malloc(2048);
        if (ppm == NULL)
            return 0;
        int n = build_ppm_bytes(st, ppm, 2048);
        int ok = n > 0 ? write_bytes(full_path, ppm, n) : 0;
        free(ppm);
        return ok;
    }
    int sc = fmt == FMT_PNG_1X ? 1 : 16;
    int dim = 0;
    unsigned char *rgba = build_rgba_bytes(st, sc, &dim);
    if (rgba == NULL)
        return 0;
    int ok = stbi_write_png(full_path, dim, dim, 4, rgba, dim * 4) ? 1 : 0;
    free(rgba);
    return ok;
}

static void trim_ascii(const char *s, char *out, int out_sz) {
    int a = 0;
    int b = (int)strlen(s);
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
        b--;
    int n = b - a;
    if (n > out_sz - 1)
        n = out_sz - 1;
    if (n < 0)
        n = 0;
    memcpy(out, s + a, (size_t)n);
    out[n] = 0;
}

static int ends_with_icase(const char *s, const char *suf) {
    int sl = (int)strlen(s);
    int fl = (int)strlen(suf);
    if (sl < fl)
        return 0;
    int off = sl - fl;
    for (int i = 0; i < fl; i++) {
        unsigned char ca = (unsigned char)s[off + i];
        unsigned char cb = (unsigned char)suf[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32);
        if (ca != cb)
            return 0;
    }
    return 1;
}

static int is_dir(const char *path) {
    struct stat sb;
    if (stat(path, &sb) != 0)
        return 0;
    return S_ISDIR(sb.st_mode) ? 1 : 0;
}

static void default_export_dir(char *out, int out_sz) {
    const char *home = getenv("HOME");
    if (home != NULL && home[0] != 0) {
        char desk[600];
        snprintf(desk, sizeof(desk), "%s/Desktop", home);
        if (is_dir(desk)) {
            snprintf(out, (size_t)out_sz, "%s", desk);
            return;
        }
        snprintf(out, (size_t)out_sz, "%s", home);
        return;
    }
    snprintf(out, (size_t)out_sz, ".");
}

static void build_export_path(const char *dir, const char *base_name, int fmt, char *out, int out_sz) {
    char buf[256];
    trim_ascii(base_name, buf, sizeof(buf));
    if (buf[0] == 0) {
        snprintf(buf, sizeof(buf), "goose_sprite");
    } else if (ends_with_icase(buf, ".png") || ends_with_icase(buf, ".ppm")) {
        int n = (int)strlen(buf);
        if (n > 4)
            buf[n - 4] = 0;
        else
            snprintf(buf, sizeof(buf), "goose_sprite");
    }
    const char *ext = fmt == FMT_PPM ? ".ppm" : ".png";
    if (dir == NULL || dir[0] == 0 || strcmp(dir, ".") == 0) {
        snprintf(out, (size_t)out_sz, "%s%s", buf, ext);
        return;
    }
    int dl = (int)strlen(dir);
    if (dir[dl - 1] == '/')
        snprintf(out, (size_t)out_sz, "%s%s%s", dir, buf, ext);
    else
        snprintf(out, (size_t)out_sz, "%s/%s%s", dir, buf, ext);
}

/* ---------------- selftest ---------------- */

static int g_pass = 0, g_fail = 0;

static void check(int ok, const char *name) {
    if (ok) {
        g_pass++;
        printf("PASS %s\n", name);
    } else {
        g_fail++;
        printf("FAIL %s\n", name);
    }
}

static int run_selftest(void) {
    static StudioState st;
    studio_init(&st);
    check(st.grid_n == 16 && st.hist_len >= 1, "studio initialization loads the 16x16 Goose sprite");

    /* Mirror-X brush + undo/redo */
    clear_canvas(&st);
    st.mirror_x = 1;
    apply_brush(&st, 2, 3, pixel_make(255, 0, 0, 255));
    push_snapshot(&st);
    check(st.pixels[3 * 16 + 2].r == 255 && st.pixels[3 * 16 + 13].r == 255,
          "mirror-X brush symmetry");
    check(undo(&st) && st.pixels[3 * 16 + 2].a == 0, "undo clears the painted stroke");
    check(redo(&st) && st.pixels[3 * 16 + 2].r == 255, "redo restores the painted stroke");

    /* Non-recursive flood fill */
    clear_canvas(&st);
    int filled = flood_fill(&st, 0, 0, pixel_make(10, 20, 30, 255));
    check(filled == 256, "flood fill on blank 16x16 paints 256 cells");

    /* PPM P6 header & exact payload size */
    unsigned char ppm[2048];
    int ppm_len = build_ppm_bytes(&st, ppm, 2048);
    const char *hdr = "P6\n16 16\n255\n";
    int hdr_len = (int)strlen(hdr);
    check(ppm_len == hdr_len + 16 * 16 * 3 && memcmp(ppm, hdr, (size_t)hdr_len) == 0,
          "PPM export size/header valid");

    /* RGBA 16x upscale payload */
    int dim = 0;
    unsigned char *rgba = build_rgba_bytes(&st, 16, &dim);
    check(rgba != NULL && dim == 256, "16x RGBA upscale dimension 256");
    check(rgba != NULL && rgba[0] == 10 && rgba[1] == 20 && rgba[2] == 30 && rgba[3] == 255,
          "16x RGBA pixel color");
    free(rgba);

    /* Export path normalization */
    char pbuf[300];
    build_export_path("/tmp", " my_art.png ", FMT_PNG_16X, pbuf, sizeof(pbuf));
    check(strcmp(pbuf, "/tmp/my_art.png") == 0, "PNG path normalization");
    build_export_path(".", "sprite.PNG", FMT_PPM, pbuf, sizeof(pbuf));
    check(strcmp(pbuf, "sprite.ppm") == 0, "PPM path normalization");
    build_export_path("/Users/test/Desktop", "  ", FMT_PNG_1X, pbuf, sizeof(pbuf));
    check(strcmp(pbuf, "/Users/test/Desktop/goose_sprite.png") == 0, "blank export filename fallback");

    /* Actual file writes */
    const char *tmp_ppm = "/tmp/pixel_studio_test.ppm";
    int ppm_ok = export_sprite_file(&st, tmp_ppm, FMT_PPM);
    struct stat sb;
    long ppm_size = 0;
    if (ppm_ok && stat(tmp_ppm, &sb) == 0)
        ppm_size = (long)sb.st_size;
    check(ppm_ok && ppm_size == hdr_len + 16 * 16 * 3, "PPM file export writes header + payload");
    remove(tmp_ppm);

    const char *tmp_png = "/tmp/pixel_studio_test.png";
    int png_ok = export_sprite_file(&st, tmp_png, FMT_PNG_16X);
    unsigned char sig[8] = {0};
    FILE *fp = fopen(tmp_png, "rb");
    if (fp != NULL) {
        size_t got = fread(sig, 1, 8, fp);
        (void)got;
        fclose(fp);
    }
    static const unsigned char png_sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    check(png_ok && memcmp(sig, png_sig, 8) == 0, "PNG file export writes a valid PNG signature");
    remove(tmp_png);

    printf("SELFTEST %s (%d checks, %d passed, %d failed)\n",
           g_fail == 0 ? "PASSED" : "FAILED", g_pass + g_fail, g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

/* ---------------- app state ---------------- */

typedef struct {
    StudioState studio;
    int demo;
    int show_export_dialog;
    int export_fmt;
    int export_to_desktop;
    CuiEdit export_name;
    int pending_export;
    char export_feedback[320];
    int export_feedback_err;
    char desktop_dir[512];
} StudioApp;

static const char *tool_name(int tool) {
    if (tool == TOOL_ERASER) return "eraser";
    if (tool == TOOL_FILL) return "fill";
    if (tool == TOOL_PICKER) return "picker";
    return "brush";
}

static const char *fmt_name(int fmt) {
    if (fmt == FMT_PNG_1X) return "png1";
    if (fmt == FMT_PPM) return "ppm";
    return "png16";
}

static void studio_cmd(void *ctx, char **tok, int nt) {
    StudioApp *app = (StudioApp *)ctx;
    StudioState *st = &app->studio;
    if (nt >= 1 && strcmp(tok[0], "state") == 0) {
        int painted = 0;
        unsigned int h = 2166136261u;
        int n = st->grid_n * st->grid_n;
        for (int i = 0; i < n; i++) {
            PixelRGBA p = st->pixels[i];
            if (p.a > 0)
                painted++;
            h ^= p.r; h *= 16777619u;
            h ^= p.g; h *= 16777619u;
            h ^= p.b; h *= 16777619u;
            h ^= p.a; h *= 16777619u;
        }
        printf("STATE {\"grid\":%d,\"tool\":\"%s\",\"brush_size\":%d,\"mirror_x\":%s,\"show_grid\":%s,"
               "\"r\":%d,\"g\":%d,\"b\":%d,\"hex\":\"#%02X%02X%02X\",\"hist_pos\":%d,\"hist_len\":%d,"
               "\"painted\":%d,\"hash\":%u,\"dialog\":%s,\"fmt\":\"%s\",\"to_desktop\":%s,"
               "\"name\":\"%s\",\"status\":\"%s\"}\n",
               st->grid_n, tool_name(st->tool), st->brush_size,
               st->mirror_x ? "true" : "false", st->show_grid ? "true" : "false",
               st->col_r, st->col_g, st->col_b, st->col_r, st->col_g, st->col_b,
               st->hist_pos, st->hist_len, painted, h,
               app->show_export_dialog ? "true" : "false", fmt_name(app->export_fmt),
               app->export_to_desktop ? "true" : "false", cui_edit_text(&app->export_name),
               st->status);
        fflush(stdout);
    }
}

/* Button that is render-only while a modal dialog is open. */
static int sbtn(Cui *c, double x, double y, double w, double h, const char *label, int px,
                const CuiBtn *st, int enabled) {
    int clicked = cui_button(c, x, y, w, h, label, px, st);
    return enabled ? clicked : 0;
}

static void do_export(StudioApp *app) {
    StudioState *st = &app->studio;
    const char *save_dir = app->export_to_desktop ? app->desktop_dir : ".";
    char target[1024];
    build_export_path(save_dir, cui_edit_text(&app->export_name), app->export_fmt, target, sizeof(target));
    if (export_sprite_file(st, target, app->export_fmt)) {
        snprintf(app->export_feedback, sizeof(app->export_feedback), "Saved: %s", target);
        app->export_feedback_err = 0;
        set_status(st, "Exported -> %s", target);
        printf("Exported sprite: %s\n", target);
        fflush(stdout);
    } else {
        snprintf(app->export_feedback, sizeof(app->export_feedback), "Export failed: %s", target);
        app->export_feedback_err = 1;
        set_status(st, "Export failed.");
    }
}

/* ---------------- UI ---------------- */

static void ui_run(StudioApp *app, Cui *c) {
    StudioState *st = &app->studio;

    CuiBtn btn_idle = cui_btn_make(cui_rgb(34, 40, 54), cui_rgb(48, 56, 76), cui_rgb(28, 33, 44),
                                   cui_rgb(248, 250, 252), cui_rgb(52, 62, 82));
    CuiBtn btn_active = cui_btn_make(cui_rgb(37, 99, 235), cui_rgb(59, 130, 246), cui_rgb(29, 78, 216),
                                     cui_rgb(248, 250, 252), cui_rgb(96, 165, 250));
    CuiBtn btn_ok = cui_btn_make(cui_rgb(16, 150, 104), cui_rgb(20, 175, 120), cui_rgb(12, 120, 84),
                                 cui_rgb(248, 250, 252), cui_rgb(52, 211, 153));
    CuiBtn btn_warn = cui_btn_make(cui_rgb(155, 48, 56), cui_rgb(185, 58, 68), cui_rgb(125, 36, 44),
                                   cui_rgb(248, 250, 252), cui_rgb(248, 113, 113));
    CuColor white = cui_rgb(248, 250, 252);
    CuColor dim = cui_rgb(148, 163, 184);
    CuColor ok_c = cui_rgb(52, 211, 153);
    CuColor err_c = cui_rgb(248, 113, 113);
    CuColor border_c = cui_rgb(52, 62, 82);
    CuColor pane_bg = cui_rgb(23, 28, 39);
    CuColor pane_border = cui_rgb(48, 56, 74);

    cui_clear(c, cui_rgb(20, 23, 31));

    if (cui_key_pressed(c, SDLK_ESCAPE)) {
        if (app->show_export_dialog)
            app->show_export_dialog = 0;
        else
            c->quit = 1;
    }

    double px = 12.0, py = 10.0, gap = 8.0;
    double left = px;
    double inner_w = (double)c->lw - px * 2.0;
    double inner_h = (double)c->lh - py * 2.0;
    double top_h = 34.0;
    int enabled = !app->show_export_dialog;

    /* ---- Top bar ---- */
    static const double top_ratios[8] = {0.22, 0.11, 0.11, 0.11, 0.10, 0.10, 0.10, 0.15};
    double top_avail = inner_w - gap * 7.0;
    double top_x[8];
    double cur_x = left;
    for (int i = 0; i < 8; i++) {
        top_x[i] = cur_x;
        cur_x += top_avail * top_ratios[i] + gap;
    }
    cui_text(c, (int)top_x[0], (int)(py + 9.0), 16, "Goose Pixel Studio", white);
    if (sbtn(c, top_x[1], py, top_avail * top_ratios[1], top_h, "16x16", 14,
             st->grid_n == 16 ? &btn_active : &btn_idle, enabled)) {
        if (st->grid_n != 16) {
            st->grid_n = 16;
            push_snapshot(st);
        }
    }
    if (sbtn(c, top_x[2], py, top_avail * top_ratios[2], top_h, "24x24", 14,
             st->grid_n == 24 ? &btn_active : &btn_idle, enabled)) {
        if (st->grid_n != 24) {
            st->grid_n = 24;
            push_snapshot(st);
        }
    }
    if (sbtn(c, top_x[3], py, top_avail * top_ratios[3], top_h, "Grid", 14,
             st->show_grid ? &btn_active : &btn_idle, enabled))
        st->show_grid = !st->show_grid;
    if (sbtn(c, top_x[4], py, top_avail * top_ratios[4], top_h, "Undo", 14, &btn_idle, enabled))
        undo(st);
    if (sbtn(c, top_x[5], py, top_avail * top_ratios[5], top_h, "Redo", 14, &btn_idle, enabled))
        redo(st);
    if (sbtn(c, top_x[6], py, top_avail * top_ratios[6], top_h, "Clear", 14, &btn_warn, enabled))
        clear_canvas(st);
    if (sbtn(c, top_x[7], py, top_avail * top_ratios[7], top_h, "Export...", 14, &btn_ok, enabled)) {
        app->show_export_dialog = !app->show_export_dialog;
        app->export_feedback_err = 0;
    }

    /* ---- Body geometry ---- */
    double body_y = py + top_h + gap;
    double status_h = 22.0;
    double status_y = py + inner_h - status_h;
    double body_h = status_y - gap - body_y;
    if (body_h < 300.0)
        body_h = 300.0;
    double col_avail = inner_w - gap * 2.0;
    double lw0 = col_avail * 0.18;
    double cw0 = col_avail * 0.54;
    double rw0 = col_avail * 0.28;
    double lx = left;
    double cx0 = lx + lw0 + gap;
    double rx = cx0 + cw0 + gap;

    cui_rrect(c, lx, body_y, lw0, body_h, 8.0, pane_bg, 255);
    cui_rframe(c, lx, body_y, lw0, body_h, 8.0, 1.0, pane_border, 255);
    cui_rrect(c, cx0, body_y, cw0, body_h, 8.0, pane_bg, 255);
    cui_rframe(c, cx0, body_y, cw0, body_h, 8.0, 1.0, pane_border, 255);
    cui_rrect(c, rx, body_y, rw0, body_h, 8.0, pane_bg, 255);
    cui_rframe(c, rx, body_y, rw0, body_h, 8.0, 1.0, pane_border, 255);

    /* ---- Left tool rail ---- */
    double gx = lx + 10.0;
    double gw = lw0 - 20.0;
    double gy = body_y + 10.0;
    cui_text(c, (int)gx, (int)gy, 12, "Tools", dim);
    gy += 22.0 + gap;
    if (sbtn(c, gx, gy, gw, 36.0, "Brush", 14, st->tool == TOOL_BRUSH ? &btn_active : &btn_idle, enabled))
        st->tool = TOOL_BRUSH;
    gy += 36.0 + gap;
    if (sbtn(c, gx, gy, gw, 36.0, "Eraser", 14, st->tool == TOOL_ERASER ? &btn_active : &btn_idle, enabled))
        st->tool = TOOL_ERASER;
    gy += 36.0 + gap;
    if (sbtn(c, gx, gy, gw, 36.0, "Fill Bucket", 14, st->tool == TOOL_FILL ? &btn_active : &btn_idle, enabled))
        st->tool = TOOL_FILL;
    gy += 36.0 + gap;
    if (sbtn(c, gx, gy, gw, 36.0, "Eyedropper", 14, st->tool == TOOL_PICKER ? &btn_active : &btn_idle, enabled))
        st->tool = TOOL_PICKER;
    gy += 36.0 + gap;
    cui_text(c, (int)gx, (int)gy, 12, "Options", dim);
    gy += 22.0 + gap;
    double half_w = (gw - gap) * 0.5;
    if (sbtn(c, gx, gy, half_w, 34.0, "1px", 14, st->brush_size == 1 ? &btn_active : &btn_idle, enabled))
        st->brush_size = 1;
    if (sbtn(c, gx + half_w + gap, gy, half_w, 34.0, "2px", 14,
             st->brush_size == 2 ? &btn_active : &btn_idle, enabled))
        st->brush_size = 2;
    gy += 34.0 + gap;
    if (sbtn(c, gx, gy, gw, 34.0, st->mirror_x ? "Mirror X: ON" : "Mirror X: OFF", 14,
             st->mirror_x ? &btn_active : &btn_idle, enabled))
        st->mirror_x = !st->mirror_x;
    gy += 34.0 + gap;
    cui_text(c, (int)gx, (int)gy, 12, "Preset", dim);
    gy += 22.0 + gap;
    if (sbtn(c, gx, gy, gw, 36.0, "Goose Sprite", 14, &btn_idle, enabled))
        load_goose_sprite(st);

    /* ---- Center pixel canvas ---- */
    double cbox_x = cx0 + 10.0;
    double cbox_y = body_y + 10.0;
    double cbox_w = cw0 - 20.0;
    double cbox_h = body_h - 20.0;
    double side = cbox_w - 16.0;
    if (cbox_h - 16.0 < side)
        side = cbox_h - 16.0;
    double cell = side / (double)st->grid_n;
    double grid_px = cell * (double)st->grid_n;
    double gx0 = cbox_x + (cbox_w - grid_px) * 0.5;
    double gy0 = cbox_y + (cbox_h - grid_px) * 0.5;

    cui_rframe(c, gx0 - 2.0, gy0 - 2.0, grid_px + 4.0, grid_px + 4.0, 2.0, 2.0, cui_rgb(68, 82, 108), 255);

    for (int py_i = 0; py_i < st->grid_n; py_i++) {
        for (int px_i = 0; px_i < st->grid_n; px_i++) {
            double rxx = gx0 + (double)px_i * cell;
            double ryy = gy0 + (double)py_i * cell;
            PixelRGBA p = st->pixels[py_i * st->grid_n + px_i];
            if (p.a == 0) {
                CuColor chk = ((px_i + py_i) % 2 == 0) ? cui_rgb(30, 35, 48) : cui_rgb(38, 44, 60);
                cui_fill(c, rxx, ryy, cell, cell, chk, 255);
            } else {
                cui_fill(c, rxx, ryy, cell, cell, cui_rgb(p.r, p.g, p.b), p.a);
            }
            if (st->show_grid) {
                cui_fill(c, rxx, ryy, cell, 1.0, cui_rgb(255, 255, 255), 16);
                cui_fill(c, rxx, ryy, 1.0, cell, cui_rgb(255, 255, 255), 16);
                cui_fill(c, rxx + cell - 1.0, ryy, 1.0, cell, cui_rgb(255, 255, 255), 16);
                cui_fill(c, rxx, ryy + cell - 1.0, cell, 1.0, cui_rgb(255, 255, 255), 16);
            }
        }
    }

    double mx = (double)c->mx;
    double my = (double)c->my;
    int over_grid = mx >= gx0 && mx < gx0 + grid_px && my >= gy0 && my < gy0 + grid_px;
    if (enabled && over_grid) {
        int hx = clamp_int((int)((mx - gx0) / cell), 0, st->grid_n - 1);
        int hy = clamp_int((int)((my - gy0) / cell), 0, st->grid_n - 1);
        cui_rframe(c, gx0 + (double)hx * cell, gy0 + (double)hy * cell, cell, cell, 0.0, 2.0,
                   cui_rgb(255, 255, 255), 255);
        if (c->left_pressed) {
            if (st->tool == TOOL_FILL) {
                PixelRGBA fill_c = pixel_make(st->col_r, st->col_g, st->col_b, 255);
                int n = flood_fill(st, hx, hy, fill_c);
                if (n > 0) {
                    push_snapshot(st);
                    set_status(st, "Flood filled %d cells.", n);
                }
            } else if (st->tool == TOOL_PICKER) {
                PixelRGBA picked = st->pixels[hy * st->grid_n + hx];
                if (picked.a > 0) {
                    st->col_r = picked.r;
                    st->col_g = picked.g;
                    st->col_b = picked.b;
                    st->tool = TOOL_BRUSH;
                    char hr[4], hg[4], hb[4];
                    hex_byte(st->col_r, hr);
                    hex_byte(st->col_g, hg);
                    hex_byte(st->col_b, hb);
                    set_status(st, "Picked #%s%s%s", hr, hg, hb);
                }
            } else {
                st->stroke_active = 1;
            }
        }
        if ((c->left_down || c->left_pressed) && (st->tool == TOOL_BRUSH || st->tool == TOOL_ERASER)) {
            PixelRGBA col = st->tool == TOOL_ERASER ? pixel_make(0, 0, 0, 0)
                                                    : pixel_make(st->col_r, st->col_g, st->col_b, 255);
            apply_brush(st, hx, hy, col);
        } else if (c->right_down || c->right_pressed) {
            if (!st->stroke_active)
                st->stroke_active = 1;
            apply_brush(st, hx, hy, pixel_make(0, 0, 0, 0));
        }
    }
    if (st->stroke_active && !c->left_down && !c->right_down) {
        st->stroke_active = 0;
        push_snapshot(st);
    }

    /* ---- Right preview / palette / sliders ---- */
    double ix = rx + 10.0;
    double iw = rw0 - 20.0;
    double ry = body_y + 10.0;
    cui_text(c, (int)ix, (int)ry, 12, "Live Sprite Preview (1:1)", dim);
    ry += 20.0 + gap;

    /* preview box */
    double pbox_h = 132.0;
    double p_side = iw - 16.0;
    if (pbox_h - 8.0 < p_side)
        p_side = pbox_h - 8.0;
    double p_cell = p_side / (double)st->grid_n;
    double px0 = ix + (iw - p_cell * st->grid_n) * 0.5;
    double py0 = ry + (pbox_h - p_cell * st->grid_n) * 0.5;
    cui_rrect(c, px0 - 4.0, py0 - 4.0, p_cell * st->grid_n + 8.0, p_cell * st->grid_n + 8.0, 6.0,
              cui_rgb(14, 17, 25), 255);
    for (int y = 0; y < st->grid_n; y++) {
        for (int x = 0; x < st->grid_n; x++) {
            PixelRGBA p = st->pixels[y * st->grid_n + x];
            if (p.a > 0)
                cui_fill(c, px0 + (double)x * p_cell, py0 + (double)y * p_cell, p_cell + 0.5, p_cell + 0.5,
                         cui_rgb(p.r, p.g, p.b), p.a);
        }
    }
    ry += pbox_h + gap;

    char hex_lbl[16];
    snprintf(hex_lbl, sizeof(hex_lbl), "#%02X%02X%02X", st->col_r, st->col_g, st->col_b);
    cui_text(c, (int)ix, (int)ry, 12, "Active Color", dim);
    cui_text_r(c, (int)(ix + iw), (int)ry, 13, hex_lbl, white);
    ry += 26.0 + gap;

    cui_rrect(c, ix, ry, iw, 26.0, 6.0, cui_rgb(st->col_r, st->col_g, st->col_b), 255);
    cui_rframe(c, ix, ry, iw, 26.0, 6.0, 1.0, border_c, 255);
    ry += 26.0 + gap;

    cui_text(c, (int)ix, (int)ry, 12, "Palette", dim);
    ry += 20.0 + gap;
    double pal_gap = 8.0;
    double pal_w = (iw - pal_gap * 3.0) / 4.0;
    double pal_h = 26.0;
    for (int row = 0; row < 4; row++) {
        for (int col_i = 0; col_i < 4; col_i++) {
            PixelRGBA pc = palette_color(row * 4 + col_i);
            double bx = ix + (double)col_i * (pal_w + pal_gap);
            double by = ry + (double)row * (pal_h + pal_gap);
            int hov = enabled && cui_in_rect(c, bx, by, pal_w, pal_h);
            CuColor pcol = cui_rgb(pc.r, pc.g, pc.b);
            if (hov)
                pcol = cui_mix(pcol, cui_rgb(255, 255, 255), 0.2);
            cui_rrect(c, bx, by, pal_w, pal_h, 6.0, pcol, 255);
            int selected = (st->col_r == pc.r && st->col_g == pc.g && st->col_b == pc.b);
            cui_rframe(c, bx, by, pal_w, pal_h, 6.0, selected ? 2.0 : 1.0,
                       selected ? white : border_c, selected ? 255 : 180);
            if (hov && c->left_pressed) {
                st->col_r = pc.r;
                st->col_g = pc.g;
                st->col_b = pc.b;
                if (st->tool == TOOL_ERASER)
                    st->tool = TOOL_BRUSH;
            }
        }
    }
    ry += 4.0 * pal_h + 3.0 * pal_gap + gap;

    /* RGB sliders */
    int *chans[3] = {&st->col_r, &st->col_g, &st->col_b};
    const char *chan_lbl[3] = {"Red:", "Green:", "Blue:"};
    CuColor chan_col[3] = {cui_rgb(239, 68, 68), cui_rgb(52, 211, 153), cui_rgb(59, 130, 246)};
    CuColor track_c = cui_rgb(42, 50, 68);
    double sl_x = ix + 52.0;
    double sl_w = iw - 52.0 - 36.0;
    for (int i = 0; i < 3; i++) {
        double sy = ry + (double)i * 32.0;
        char nbuf[8];
        cui_text(c, (int)ix, (int)(sy + 5.0), 12, chan_lbl[i], dim);
        cui_slider(c, i + 1, sl_x, sy + 7.0, sl_w, 10.0, chans[i], track_c, chan_col[i], white);
        snprintf(nbuf, sizeof(nbuf), "%d", *chans[i]);
        cui_text_r(c, (int)(ix + iw), (int)(sy + 5.0), 12, nbuf, white);
    }

    /* ---- Bottom status bar ---- */
    char status_line[224];
    snprintf(status_line, sizeof(status_line), "%s  |  Left Click: Paint  |  Right Click: Erase", st->status);
    CuColor status_c = (!app->export_feedback_err && app->export_feedback[0] != 0) ? ok_c : dim;
    cui_text(c, (int)left, (int)(status_y + 3.0), 12, status_line, status_c);

    /* ---- Export dialog popup ---- */
    if (app->show_export_dialog) {
        double pop_w = 500.0;
        double pop_h = 300.0;
        double pop_x = ((double)c->lw - pop_w) * 0.5;
        double pop_y = ((double)c->lh - pop_h) * 0.5;
        if (pop_x < 16.0) pop_x = 16.0;
        if (pop_y < 16.0) pop_y = 16.0;
        cui_fill(c, 0.0, 0.0, (double)c->lw, (double)c->lh, cui_rgb(0, 0, 0), 110);
        cui_rrect(c, pop_x, pop_y, pop_w, pop_h, 10.0, cui_rgb(27, 32, 44), 255);
        cui_rframe(c, pop_x, pop_y, pop_w, pop_h, 10.0, 1.5, cui_rgb(68, 82, 108), 255);
        double pix = pop_x + 14.0;
        double piw = pop_w - 28.0;
        cui_text(c, (int)pix, (int)(pop_y + 12.0), 16, "Export Sprite", white);

        double y = pop_y + 42.0;
        double name_lw = piw * 0.24;
        cui_text(c, (int)pix, (int)(y + 8.0), 13, "File Name", dim);
        cui_edit_draw(c, &app->export_name, 900, pix + name_lw + 8.0, y, piw - name_lw - 8.0, 32.0, 14,
                      cui_rgb(30, 36, 48), white, cui_rgb(68, 82, 108), cui_rgb(96, 165, 250));

        y = pop_y + 82.0;
        cui_text(c, (int)pix, (int)y, 12, "Format", dim);
        y = pop_y + 102.0;
        double fw = (piw - 16.0) / 3.0;
        if (sbtn(c, pix, y, fw, 32.0, "PNG (16x Crisp)", 13,
                 app->export_fmt == FMT_PNG_16X ? &btn_active : &btn_idle, 1))
            app->export_fmt = FMT_PNG_16X;
        if (sbtn(c, pix + fw + 8.0, y, fw, 32.0, "PNG (1:1)", 13,
                 app->export_fmt == FMT_PNG_1X ? &btn_active : &btn_idle, 1))
            app->export_fmt = FMT_PNG_1X;
        if (sbtn(c, pix + (fw + 8.0) * 2.0, y, fw, 32.0, "PPM (P6)", 13,
                 app->export_fmt == FMT_PPM ? &btn_active : &btn_idle, 1))
            app->export_fmt = FMT_PPM;

        y = pop_y + 144.0;
        cui_text(c, (int)pix, (int)y, 12, "Destination", dim);
        y = pop_y + 164.0;
        double dw = (piw - 8.0) * 0.5;
        if (sbtn(c, pix, y, dw, 32.0, "Desktop", 13,
                 app->export_to_desktop ? &btn_active : &btn_idle, 1))
            app->export_to_desktop = 1;
        if (sbtn(c, pix + dw + 8.0, y, dw, 32.0, "Current Folder", 13,
                 app->export_to_desktop ? &btn_idle : &btn_active, 1))
            app->export_to_desktop = 0;

        y = pop_y + 206.0;
        char preview[900];
        char preview_path[700];
        build_export_path(app->export_to_desktop ? app->desktop_dir : ".",
                          cui_edit_text(&app->export_name), app->export_fmt, preview_path,
                          sizeof(preview_path));
        snprintf(preview, sizeof(preview), "Save to: %s", preview_path);
        char preview_fit[300];
        cui_ellipsize(c, 12, preview, (int)piw, preview_fit, sizeof(preview_fit));
        cui_text(c, (int)pix, (int)y, 12, preview_fit, dim);

        y = pop_y + 234.0;
        double bw = (piw - 8.0) * 0.5;
        if (sbtn(c, pix, y, bw, 34.0, "Save Now", 14, &btn_ok, 1))
            app->pending_export = 1;
        if (sbtn(c, pix + bw + 8.0, y, bw, 34.0, "Close", 14, &btn_idle, 1)) {
            app->show_export_dialog = 0;
        }

        if (app->export_feedback[0] != 0) {
            char fit[300];
            cui_ellipsize(c, 12, app->export_feedback, (int)piw, fit, sizeof(fit));
            cui_text(c, (int)pix, (int)(pop_y + 278.0), 12, fit,
                     app->export_feedback_err ? err_c : ok_c);
        }
    }
    (void)ok_c;
    (void)err_c;
}

int main(int argc, char **argv) {
    static StudioApp app_store;
    StudioApp *app = &app_store;
    Cui *c = (Cui *)malloc(sizeof(Cui));
    if (c == NULL)
        return 1;
    memset(c, 0, sizeof(*c));
    memset(app, 0, sizeof(*app));
    int selftest = 0;
    int frames = -1;
    int bench = 0;
    CPLUS_NULLABLE const char *shot = nullptr;
    CPLUS_NULLABLE const char *script = nullptr;
    CPLUS_NULLABLE const char *export_test = nullptr;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0 || strcmp(argv[i], "--test") == 0) {
            selftest = 1;
        } else if (strcmp(argv[i], "--demo") == 0) {
            app->demo = 1;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if ((strcmp(argv[i], "--shot") == 0 || strcmp(argv[i], "--screenshot") == 0) && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script = argv[++i];
        } else if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc) {
            bench = atoi(argv[++i]);
            frames = bench;
        } else if (strcmp(argv[i], "--export-test") == 0 && i + 1 < argc) {
            export_test = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("usage: pixel-studio [--selftest] [--demo] [--frames N] [--shot FILE] "
                   "[--script FILE] [--bench N] [--export-test FILE] [--help]\n");
            printf("  --selftest        headless logic/export checks\n");
            printf("  --demo            start with the Goose mascot demo status line\n");
            printf("  --frames N        render N frames then exit\n");
            printf("  --shot FILE       save the final frame as a PNG\n");
            printf("  --script FILE     replay input events (click/down/up/drag/key/type/wait/run/shot)\n");
            printf("  --bench N         render N frames with vsync off and print a JSON timing row\n");
            printf("  --export-test F   export the mascot to F as a 16x PNG and exit\n");
            printf("  --help            show this help\n");
            return 0;
        }
    }
    if (selftest)
        return run_selftest();

    studio_init(&app->studio);
    cui_edit_init(&app->export_name, 0);
    cui_edit_set(&app->export_name, "goose_sprite");
    app->export_fmt = FMT_PNG_16X;
    app->export_to_desktop = 1;
    default_export_dir(app->desktop_dir, sizeof(app->desktop_dir));
    if (app->demo)
        set_status(&app->studio, "16x16 Goose Mascot - Ready to paint or export PNG/PPM.");

    if (export_test != nullptr) {
        int ok = export_sprite_file(&app->studio, export_test, FMT_PNG_16X);
        if (!ok) {
            fprintf(stderr, "pixel-studio: failed --export-test %s\n", export_test);
            return 1;
        }
        printf("exported %s\n", export_test);
        return 0;
    }

    if (!cui_open_mode(c, "C+ Pixel Studio", 980, 640, 1, bench > 0 ? 0 : 1)) {
        fprintf(stderr, "pixel-studio: failed to open the SDL3 window\n");
        return 1;
    }
    if (shot != nullptr && script == nullptr && frames <= 0)
        frames = 2;
    c->frames_limit = frames > 0 ? frames : -1;
    c->bench = bench > 0 ? 1 : 0;
    c->on_command = studio_cmd;
    c->cmd_ctx = app;
    if (shot != nullptr)
        snprintf(c->shot_path, sizeof(c->shot_path), "%s", shot);
    if (script != nullptr)
        cui_script_load(c, script);

    Uint64 bench_start = SDL_GetPerformanceCounter();
    while (!c->quit) {
        cui_begin_frame(c);
        if (c->script_active)
            cui_script_step(c);
        cui_pump(c);
        cui_sync_size(c);
        ui_run(app, c);
        if (app->pending_export) {
            app->pending_export = 0;
            do_export(app);
        }
        if (shot != nullptr && !c->script_active && c->frame_count == c->frames_limit - 1)
            c->shot_pending = 1;
        cui_end_frame(c);
        if (c->frames_limit > 0 && c->frame_count >= c->frames_limit)
            break;
    }
    double bench_sec = (double)(SDL_GetPerformanceCounter() - bench_start) / (double)c->freq;
    if (bench > 0) {
        int rendered = c->frame_count > 0 ? c->frame_count : 1;
        double ms = bench_sec * 1000.0 / (double)rendered;
        printf("{\"frames\":%d,\"ms_per_frame\":%.4f,\"fps\":%.2f}\n", rendered, ms, 1000.0 / ms);
    }
    cui_edit_free(&app->export_name);
    cui_close(c);
    return 0;
}
