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
#include <sys/stat.h>
#include <cplus/string.h>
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

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* ---------------- pixels and snapshots ---------------- */

class Pixel {
public:
    int r, g, b, a;

    Pixel();
    Pixel(int rr, int gg, int bb, int aa);
    void assign(int rr, int gg, int bb, int aa);
    int equals(Pixel other);
    int is_painted(void);
};

Pixel::Pixel() {
    this->r = 0;
    this->g = 0;
    this->b = 0;
    this->a = 0;
}

Pixel::Pixel(int rr, int gg, int bb, int aa) {
    this->r = rr;
    this->g = gg;
    this->b = bb;
    this->a = aa;
}

void Pixel::assign(int rr, int gg, int bb, int aa) {
    this->r = rr;
    this->g = gg;
    this->b = bb;
    this->a = aa;
}

int Pixel::equals(Pixel other) {
    return this->r == other.r && this->g == other.g && this->b == other.b && this->a == other.a;
}

int Pixel::is_painted(void) {
    return this->a > 0;
}

class Snapshot {
public:
    int grid_n;
    Pixel pixels[MAX_CELLS];

    Snapshot();
    void take(Pixel *src, int n_cells, int grid);
    void restore(Pixel *dst, int n_cells, int *grid_out);
};

Snapshot::Snapshot() {
    this->grid_n = 0;
}

void Snapshot::take(Pixel *src, int n_cells, int grid) {
    this->grid_n = grid;
    for (int i = 0; i < n_cells; i++)
        this->pixels[i] = src[i];
}

void Snapshot::restore(Pixel *dst, int n_cells, int *grid_out) {
    *grid_out = this->grid_n;
    for (int i = 0; i < n_cells; i++)
        dst[i] = this->pixels[i];
}

/* ---------------- studio state machine ---------------- */

class PixelStudio {
public:
    int grid_n;
    Pixel pixels[MAX_CELLS];
    int tool;
    int brush_size;
    int mirror_x;
    int show_grid;
    int col_r, col_g, col_b;
    Snapshot history[MAX_HIST];
    int hist_len;
    int hist_pos;
    int stroke_active;
    string status;

    PixelStudio();
    void set_status(const char *s);
    const char *status_c(void);
    Pixel palette_color(int idx);
    void push_snapshot(void);
    int undo(void);
    int redo(void);
    void clear_canvas(void);
    void set_pixel(int x, int y, Pixel col);
    void apply_brush(int cx, int cy, Pixel col);
    int flood_fill(int sx, int sy, Pixel fill_col);
    void load_goose_sprite(void);
    void init(void);
    void hex_byte(int v, char *out);
    const char *tool_name(int tool_id);
    const char *fmt_name(int fmt);
    int build_ppm_bytes(unsigned char *out, int max_len);
    CPLUS_NULLABLE unsigned char *build_rgba_bytes(int scale, int *out_dim);
    int export_sprite_file(const char *full_path, int fmt);
};

PixelStudio::PixelStudio() {
    this->grid_n = 16;
    this->tool = TOOL_BRUSH;
    this->brush_size = 1;
    this->mirror_x = 0;
    this->show_grid = 1;
    this->col_r = 249;
    this->col_g = 115;
    this->col_b = 22;
    this->hist_len = 0;
    this->hist_pos = 0;
    this->stroke_active = 0;
}

void PixelStudio::set_status(const char *s) {
    this->status.clear();
    this->status.append(s);
}

const char *PixelStudio::status_c(void) {
    return this->status.c_str();
}

Pixel PixelStudio::palette_color(int idx) {
    if (idx == 0) return Pixel(20, 24, 34, 255);
    if (idx == 1) return Pixel(255, 255, 255, 255);
    if (idx == 2) return Pixel(165, 178, 198, 255);
    if (idx == 3) return Pixel(78, 92, 118, 255);
    if (idx == 4) return Pixel(239, 68, 68, 255);
    if (idx == 5) return Pixel(249, 115, 22, 255);
    if (idx == 6) return Pixel(250, 204, 21, 255);
    if (idx == 7) return Pixel(132, 204, 22, 255);
    if (idx == 8) return Pixel(16, 185, 129, 255);
    if (idx == 9) return Pixel(6, 182, 212, 255);
    if (idx == 10) return Pixel(59, 130, 246, 255);
    if (idx == 11) return Pixel(139, 92, 246, 255);
    if (idx == 12) return Pixel(236, 72, 153, 255);
    if (idx == 13) return Pixel(180, 112, 64, 255);
    if (idx == 14) return Pixel(254, 215, 170, 255);
    return Pixel(56, 189, 248, 255);
}

void PixelStudio::push_snapshot(void) {
    Snapshot snap;
    snap.take(this->pixels, MAX_CELLS, this->grid_n);
    if (this->hist_pos < this->hist_len)
        this->hist_len = this->hist_pos;
    if (this->hist_len < MAX_HIST) {
        this->history[this->hist_len] = snap;
        this->hist_len++;
        this->hist_pos = this->hist_len;
    } else {
        for (int i = 0; i < MAX_HIST - 1; i++)
            this->history[i] = this->history[i + 1];
        this->history[MAX_HIST - 1] = snap;
        this->hist_len = MAX_HIST;
        this->hist_pos = MAX_HIST;
    }
}

int PixelStudio::undo(void) {
    if (this->hist_pos <= 1)
        return 0;
    this->hist_pos--;
    this->history[this->hist_pos - 1].restore(this->pixels, MAX_CELLS, &this->grid_n);
    this->set_status("Undo applied.");
    return 1;
}

int PixelStudio::redo(void) {
    if (this->hist_pos >= this->hist_len)
        return 0;
    this->history[this->hist_pos].restore(this->pixels, MAX_CELLS, &this->grid_n);
    this->hist_pos++;
    this->set_status("Redo applied.");
    return 1;
}

void PixelStudio::clear_canvas(void) {
    Pixel z = Pixel();
    for (int i = 0; i < MAX_CELLS; i++)
        this->pixels[i] = z;
    this->push_snapshot();
    this->set_status("Canvas cleared.");
}

void PixelStudio::set_pixel(int x, int y, Pixel col) {
    if (x < 0 || x >= this->grid_n || y < 0 || y >= this->grid_n)
        return;
    this->pixels[y * this->grid_n + x] = col;
    if (this->mirror_x) {
        int mx = this->grid_n - 1 - x;
        this->pixels[y * this->grid_n + mx] = col;
    }
}

void PixelStudio::apply_brush(int cx, int cy, Pixel col) {
    this->set_pixel(cx, cy, col);
    if (this->brush_size >= 2) {
        this->set_pixel(cx + 1, cy, col);
        this->set_pixel(cx, cy + 1, col);
        this->set_pixel(cx + 1, cy + 1, col);
    }
}

/* Non-recursive flood fill with an explicit FIFO of (x, y) pairs. */
int PixelStudio::flood_fill(int sx, int sy, Pixel fill_col) {
    if (sx < 0 || sx >= this->grid_n || sy < 0 || sy >= this->grid_n)
        return 0;
    Pixel target = this->pixels[sy * this->grid_n + sx];
    if (target.equals(fill_col))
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
        if (x < 0 || x >= this->grid_n || y < 0 || y >= this->grid_n)
            continue;
        int idx = y * this->grid_n + x;
        if (!this->pixels[idx].equals(target))
            continue;
        this->pixels[idx] = fill_col;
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

void PixelStudio::load_goose_sprite(void) {
    this->grid_n = 16;
    Pixel z = Pixel();
    for (int i = 0; i < MAX_CELLS; i++)
        this->pixels[i] = z;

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
    Pixel c_red = Pixel(239, 68, 68, 255);
    Pixel c_blk = Pixel(22, 26, 38, 255);
    Pixel c_wht = Pixel(248, 250, 252, 255);
    Pixel c_shd = Pixel(203, 213, 225, 255);
    Pixel c_org = Pixel(249, 115, 22, 255);
    Pixel c_sky = Pixel(30, 41, 62, 255);

    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            char ch = rows[y][x];
            Pixel col = c_sky;
            if (ch == 'R') col = c_red;
            else if (ch == 'K') col = c_blk;
            else if (ch == 'W') col = c_wht;
            else if (ch == 'S') col = c_shd;
            else if (ch == 'O') col = c_org;
            this->pixels[y * 16 + x] = col;
        }
    }
    this->push_snapshot();
    this->set_status("Loaded 16x16 Goose Mascot preset.");
}

void PixelStudio::init(void) {
    this->grid_n = 16;
    this->tool = TOOL_BRUSH;
    this->brush_size = 1;
    this->mirror_x = 0;
    this->show_grid = 1;
    this->col_r = 249;
    this->col_g = 115;
    this->col_b = 22;
    this->hist_len = 0;
    this->hist_pos = 0;
    this->stroke_active = 0;
    this->set_status("Ready - Click & drag to paint.");
    this->load_goose_sprite();
}

void PixelStudio::hex_byte(int v, char *out) {
    static const char hex[] = "0123456789ABCDEF";
    int c = clamp_int(v, 0, 255);
    out[0] = hex[c / 16];
    out[1] = hex[c % 16];
    out[2] = 0;
}

const char *PixelStudio::tool_name(int tool_id) {
    if (tool_id == TOOL_ERASER) return "eraser";
    if (tool_id == TOOL_FILL) return "fill";
    if (tool_id == TOOL_PICKER) return "picker";
    return "brush";
}

const char *PixelStudio::fmt_name(int fmt) {
    if (fmt == FMT_PNG_1X) return "png1";
    if (fmt == FMT_PPM) return "ppm";
    return "png16";
}

int PixelStudio::build_ppm_bytes(unsigned char *out, int max_len) {
    char hdr[32];
    int hl = snprintf(hdr, sizeof(hdr), "P6\n%d %d\n255\n", this->grid_n, this->grid_n);
    int total = hl + this->grid_n * this->grid_n * 3;
    if (total > max_len)
        return -1;
    memcpy(out, hdr, (size_t)hl);
    int p = hl;
    for (int y = 0; y < this->grid_n; y++) {
        for (int x = 0; x < this->grid_n; x++) {
            Pixel px = this->pixels[y * this->grid_n + x];
            if (px.a == 0) {
                out[p++] = 18;
                out[p++] = 22;
                out[p++] = 32;
            } else {
                out[p++] = (unsigned char)px.r;
                out[p++] = (unsigned char)px.g;
                out[p++] = (unsigned char)px.b;
            }
        }
    }
    return p;
}

CPLUS_NULLABLE unsigned char *PixelStudio::build_rgba_bytes(int scale, int *out_dim) {
    int s = scale < 1 ? 1 : scale;
    int dim = this->grid_n * s;
    unsigned char *out = (unsigned char *)malloc((size_t)dim * (size_t)dim * 4u);
    if (out == NULL)
        return NULL;
    for (int oy = 0; oy < dim; oy++) {
        int sy = oy / s;
        for (int ox = 0; ox < dim; ox++) {
            int sx = ox / s;
            Pixel px = this->pixels[sy * this->grid_n + sx];
            unsigned char *d = out + ((size_t)oy * (size_t)dim + (size_t)ox) * 4u;
            d[0] = (unsigned char)px.r;
            d[1] = (unsigned char)px.g;
            d[2] = (unsigned char)px.b;
            d[3] = (unsigned char)px.a;
        }
    }
    *out_dim = dim;
    return out;
}

/* ---------------- file helpers ---------------- */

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

int PixelStudio::export_sprite_file(const char *full_path, int fmt) {
    if (fmt == FMT_PPM) {
        unsigned char *ppm = (unsigned char *)malloc(2048);
        if (ppm == NULL)
            return 0;
        int n = this->build_ppm_bytes(ppm, 2048);
        int ok = n > 0 ? write_bytes(full_path, ppm, n) : 0;
        free(ppm);
        return ok;
    }
    int sc = fmt == FMT_PNG_1X ? 1 : 16;
    int dim = 0;
    unsigned char *rgba = this->build_rgba_bytes(sc, &dim);
    if (rgba == NULL)
        return 0;
    int ok = stbi_write_png(full_path, dim, dim, 4, rgba, dim * 4) ? 1 : 0;
    free(rgba);
    return ok;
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
    PixelStudio st;
    st.init();
    check(st.grid_n == 16 && st.hist_len >= 1, "studio initialization loads the 16x16 Goose sprite");

    /* Mirror-X brush + undo/redo */
    st.clear_canvas();
    st.mirror_x = 1;
    st.apply_brush(2, 3, Pixel(255, 0, 0, 255));
    st.push_snapshot();
    check(st.pixels[3 * 16 + 2].r == 255 && st.pixels[3 * 16 + 13].r == 255,
          "mirror-X brush symmetry");
    check(st.undo() && st.pixels[3 * 16 + 2].a == 0, "undo clears the painted stroke");
    check(st.redo() && st.pixels[3 * 16 + 2].r == 255, "redo restores the painted stroke");

    /* Non-recursive flood fill */
    st.clear_canvas();
    int filled = st.flood_fill(0, 0, Pixel(10, 20, 30, 255));
    check(filled == 256, "flood fill on blank 16x16 paints 256 cells");

    /* PPM P6 header & exact payload size */
    unsigned char ppm[2048];
    int ppm_len = st.build_ppm_bytes(ppm, 2048);
    const char *hdr = "P6\n16 16\n255\n";
    int hdr_len = (int)strlen(hdr);
    check(ppm_len == hdr_len + 16 * 16 * 3 && memcmp(ppm, hdr, (size_t)hdr_len) == 0,
          "PPM export size/header valid");

    /* RGBA 16x upscale payload */
    int dim = 0;
    unsigned char *rgba = st.build_rgba_bytes(16, &dim);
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
    int ppm_ok = st.export_sprite_file(tmp_ppm, FMT_PPM);
    struct stat sb;
    long ppm_size = 0;
    if (ppm_ok && stat(tmp_ppm, &sb) == 0)
        ppm_size = (long)sb.st_size;
    check(ppm_ok && ppm_size == hdr_len + 16 * 16 * 3, "PPM file export writes header + payload");
    remove(tmp_ppm);

    const char *tmp_png = "/tmp/pixel_studio_test.png";
    int png_ok = st.export_sprite_file(tmp_png, FMT_PNG_16X);
    unsigned char sig[8];
    for (int i = 0; i < 8; i++)
        sig[i] = 0;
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

/* ---------------- application ---------------- */

class StudioApp {
public:
    PixelStudio studio;
    int demo;
    int show_export_dialog;
    int export_fmt;
    int export_to_desktop;
    CuiEdit export_name;
    int pending_export;
    string export_feedback;
    int export_feedback_err;
    char desktop_dir[512];

    StudioApp();
    void set_feedback(const char *s, int err);
    int has_feedback(void);
    void command(char **tok, int nt);
    void do_export(void);
    int sbtn(Cui *c, double x, double y, double w, double h, const char *label, int px,
             CuiButtonStyle *st, int enabled);
    void ui(Cui *c);
};

StudioApp::StudioApp() {
    this->studio = PixelStudio();
    this->demo = 0;
    this->show_export_dialog = 0;
    this->export_fmt = FMT_PNG_16X;
    this->export_to_desktop = 1;
    this->export_name = CuiEdit();
    this->export_name.init(0);
    this->pending_export = 0;
    this->export_feedback_err = 0;
    this->desktop_dir[0] = 0;
}

void StudioApp::set_feedback(const char *s, int err) {
    this->export_feedback.clear();
    this->export_feedback.append(s);
    this->export_feedback_err = err;
}

int StudioApp::has_feedback(void) {
    return this->export_feedback.size() > 0;
}

void StudioApp::command(char **tok, int nt) {
    PixelStudio *st = &this->studio;
    if (nt >= 1 && strcmp(tok[0], "state") == 0) {
        int painted = 0;
        unsigned int h = 2166136261u;
        int n = st->grid_n * st->grid_n;
        for (int i = 0; i < n; i++) {
            Pixel p = st->pixels[i];
            if (p.a > 0)
                painted++;
            h ^= (unsigned int)p.r; h *= 16777619u;
            h ^= (unsigned int)p.g; h *= 16777619u;
            h ^= (unsigned int)p.b; h *= 16777619u;
            h ^= (unsigned int)p.a; h *= 16777619u;
        }
        printf("STATE {\"grid\":%d,\"tool\":\"%s\",\"brush_size\":%d,\"mirror_x\":%s,\"show_grid\":%s,"
               "\"r\":%d,\"g\":%d,\"b\":%d,\"hex\":\"#%02X%02X%02X\",\"hist_pos\":%d,\"hist_len\":%d,"
               "\"painted\":%d,\"hash\":%u,\"dialog\":%s,\"fmt\":\"%s\",\"to_desktop\":%s,"
               "\"name\":\"%s\",\"status\":\"%s\"}\n",
               st->grid_n, st->tool_name(st->tool), st->brush_size,
               st->mirror_x ? "true" : "false", st->show_grid ? "true" : "false",
               st->col_r, st->col_g, st->col_b, st->col_r, st->col_g, st->col_b,
               st->hist_pos, st->hist_len, painted, h,
               this->show_export_dialog ? "true" : "false", st->fmt_name(this->export_fmt),
               this->export_to_desktop ? "true" : "false", this->export_name.text(),
               st->status_c());
        fflush(stdout);
    }
}

void StudioApp::do_export(void) {
    PixelStudio *st = &this->studio;
    const char *save_dir = this->export_to_desktop ? this->desktop_dir : ".";
    char target[1024];
    build_export_path(save_dir, this->export_name.text(), this->export_fmt, target, sizeof(target));
    if (st->export_sprite_file(target, this->export_fmt)) {
        char fb[320];
        snprintf(fb, sizeof(fb), "Saved: %s", target);
        this->set_feedback(fb, 0);
        char stb[128];
        snprintf(stb, sizeof(stb), "Exported -> %s", target);
        st->set_status(stb);
        printf("Exported sprite: %s\n", target);
        fflush(stdout);
    } else {
        char fb[320];
        snprintf(fb, sizeof(fb), "Export failed: %s", target);
        this->set_feedback(fb, 1);
        st->set_status("Export failed.");
    }
}

/* Button that is render-only while a modal dialog is open. */
int StudioApp::sbtn(Cui *c, double x, double y, double w, double h, const char *label, int px,
                    CuiButtonStyle *st, int enabled) {
    int clicked = c->button(x, y, w, h, label, px, st);
    return enabled ? clicked : 0;
}

void StudioApp::ui(Cui *c) {
    PixelStudio *st = &this->studio;

    CuiButtonStyle btn_idle;
    btn_idle.set(cui_rgb(34, 40, 54), cui_rgb(48, 56, 76), cui_rgb(28, 33, 44),
                 cui_rgb(248, 250, 252), cui_rgb(52, 62, 82));
    CuiButtonStyle btn_active;
    btn_active.set(cui_rgb(37, 99, 235), cui_rgb(59, 130, 246), cui_rgb(29, 78, 216),
                   cui_rgb(248, 250, 252), cui_rgb(96, 165, 250));
    CuiButtonStyle btn_ok;
    btn_ok.set(cui_rgb(16, 150, 104), cui_rgb(20, 175, 120), cui_rgb(12, 120, 84),
               cui_rgb(248, 250, 252), cui_rgb(52, 211, 153));
    CuiButtonStyle btn_warn;
    btn_warn.set(cui_rgb(155, 48, 56), cui_rgb(185, 58, 68), cui_rgb(125, 36, 44),
                 cui_rgb(248, 250, 252), cui_rgb(248, 113, 113));
    CuiColor white = cui_rgb(248, 250, 252);
    CuiColor dim = cui_rgb(148, 163, 184);
    CuiColor ok_c = cui_rgb(52, 211, 153);
    CuiColor err_c = cui_rgb(248, 113, 113);
    CuiColor border_c = cui_rgb(52, 62, 82);
    CuiColor pane_bg = cui_rgb(23, 28, 39);
    CuiColor pane_border = cui_rgb(48, 56, 74);

    c->clear(cui_rgb(20, 23, 31));

    if (c->key_pressed(SDLK_ESCAPE)) {
        if (this->show_export_dialog)
            this->show_export_dialog = 0;
        else
            c->quit = 1;
    }

    double px = 12.0, py = 10.0, gap = 8.0;
    double left = px;
    double inner_w = (double)c->lw - px * 2.0;
    double inner_h = (double)c->lh - py * 2.0;
    double top_h = 34.0;
    int enabled = !this->show_export_dialog;

    /* ---- Top bar ---- */
    double top_ratios[8];
    top_ratios[0] = 0.22; top_ratios[1] = 0.11; top_ratios[2] = 0.11; top_ratios[3] = 0.11;
    top_ratios[4] = 0.10; top_ratios[5] = 0.10; top_ratios[6] = 0.10; top_ratios[7] = 0.15;
    double top_avail = inner_w - gap * 7.0;
    double top_x[8];
    double cur_x = left;
    for (int i = 0; i < 8; i++) {
        top_x[i] = cur_x;
        cur_x += top_avail * top_ratios[i] + gap;
    }
    c->text((int)top_x[0], (int)(py + 9.0), 16, "Goose Pixel Studio", white);
    if (this->sbtn(c, top_x[1], py, top_avail * top_ratios[1], top_h, "16x16", 14,
                   st->grid_n == 16 ? &btn_active : &btn_idle, enabled)) {
        if (st->grid_n != 16) {
            st->grid_n = 16;
            st->push_snapshot();
        }
    }
    if (this->sbtn(c, top_x[2], py, top_avail * top_ratios[2], top_h, "24x24", 14,
                   st->grid_n == 24 ? &btn_active : &btn_idle, enabled)) {
        if (st->grid_n != 24) {
            st->grid_n = 24;
            st->push_snapshot();
        }
    }
    if (this->sbtn(c, top_x[3], py, top_avail * top_ratios[3], top_h, "Grid", 14,
                   st->show_grid ? &btn_active : &btn_idle, enabled))
        st->show_grid = !st->show_grid;
    if (this->sbtn(c, top_x[4], py, top_avail * top_ratios[4], top_h, "Undo", 14, &btn_idle, enabled))
        st->undo();
    if (this->sbtn(c, top_x[5], py, top_avail * top_ratios[5], top_h, "Redo", 14, &btn_idle, enabled))
        st->redo();
    if (this->sbtn(c, top_x[6], py, top_avail * top_ratios[6], top_h, "Clear", 14, &btn_warn, enabled))
        st->clear_canvas();
    if (this->sbtn(c, top_x[7], py, top_avail * top_ratios[7], top_h, "Export...", 14, &btn_ok, enabled)) {
        this->show_export_dialog = !this->show_export_dialog;
        this->export_feedback_err = 0;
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

    c->rrect(lx, body_y, lw0, body_h, 8.0, pane_bg, 255);
    c->rframe(lx, body_y, lw0, body_h, 8.0, 1.0, pane_border, 255);
    c->rrect(cx0, body_y, cw0, body_h, 8.0, pane_bg, 255);
    c->rframe(cx0, body_y, cw0, body_h, 8.0, 1.0, pane_border, 255);
    c->rrect(rx, body_y, rw0, body_h, 8.0, pane_bg, 255);
    c->rframe(rx, body_y, rw0, body_h, 8.0, 1.0, pane_border, 255);

    /* ---- Left tool rail ---- */
    double gx = lx + 10.0;
    double gw = lw0 - 20.0;
    double gy = body_y + 10.0;
    c->text((int)gx, (int)gy, 12, "Tools", dim);
    gy += 22.0 + gap;
    if (this->sbtn(c, gx, gy, gw, 36.0, "Brush", 14, st->tool == TOOL_BRUSH ? &btn_active : &btn_idle, enabled))
        st->tool = TOOL_BRUSH;
    gy += 36.0 + gap;
    if (this->sbtn(c, gx, gy, gw, 36.0, "Eraser", 14, st->tool == TOOL_ERASER ? &btn_active : &btn_idle, enabled))
        st->tool = TOOL_ERASER;
    gy += 36.0 + gap;
    if (this->sbtn(c, gx, gy, gw, 36.0, "Fill Bucket", 14, st->tool == TOOL_FILL ? &btn_active : &btn_idle, enabled))
        st->tool = TOOL_FILL;
    gy += 36.0 + gap;
    if (this->sbtn(c, gx, gy, gw, 36.0, "Eyedropper", 14, st->tool == TOOL_PICKER ? &btn_active : &btn_idle, enabled))
        st->tool = TOOL_PICKER;
    gy += 36.0 + gap;
    c->text((int)gx, (int)gy, 12, "Options", dim);
    gy += 22.0 + gap;
    double half_w = (gw - gap) * 0.5;
    if (this->sbtn(c, gx, gy, half_w, 34.0, "1px", 14, st->brush_size == 1 ? &btn_active : &btn_idle, enabled))
        st->brush_size = 1;
    if (this->sbtn(c, gx + half_w + gap, gy, half_w, 34.0, "2px", 14,
                   st->brush_size == 2 ? &btn_active : &btn_idle, enabled))
        st->brush_size = 2;
    gy += 34.0 + gap;
    if (this->sbtn(c, gx, gy, gw, 34.0, st->mirror_x ? "Mirror X: ON" : "Mirror X: OFF", 14,
                   st->mirror_x ? &btn_active : &btn_idle, enabled))
        st->mirror_x = !st->mirror_x;
    gy += 34.0 + gap;
    c->text((int)gx, (int)gy, 12, "Preset", dim);
    gy += 22.0 + gap;
    if (this->sbtn(c, gx, gy, gw, 36.0, "Goose Sprite", 14, &btn_idle, enabled))
        st->load_goose_sprite();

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

    c->rframe(gx0 - 2.0, gy0 - 2.0, grid_px + 4.0, grid_px + 4.0, 2.0, 2.0, cui_rgb(68, 82, 108), 255);

    for (int py_i = 0; py_i < st->grid_n; py_i++) {
        for (int px_i = 0; px_i < st->grid_n; px_i++) {
            double rxx = gx0 + (double)px_i * cell;
            double ryy = gy0 + (double)py_i * cell;
            Pixel p = st->pixels[py_i * st->grid_n + px_i];
            if (p.a == 0) {
                CuiColor chk = ((px_i + py_i) % 2 == 0) ? cui_rgb(30, 35, 48) : cui_rgb(38, 44, 60);
                c->fill(rxx, ryy, cell, cell, chk, 255);
            } else {
                c->fill(rxx, ryy, cell, cell, cui_rgb(p.r, p.g, p.b), p.a);
            }
            if (st->show_grid) {
                c->fill(rxx, ryy, cell, 1.0, cui_rgb(255, 255, 255), 16);
                c->fill(rxx, ryy, 1.0, cell, cui_rgb(255, 255, 255), 16);
                c->fill(rxx + cell - 1.0, ryy, 1.0, cell, cui_rgb(255, 255, 255), 16);
                c->fill(rxx, ryy + cell - 1.0, cell, 1.0, cui_rgb(255, 255, 255), 16);
            }
        }
    }

    double mx = (double)c->mx;
    double my = (double)c->my;
    int over_grid = mx >= gx0 && mx < gx0 + grid_px && my >= gy0 && my < gy0 + grid_px;
    if (enabled && over_grid) {
        int hx = clamp_int((int)((mx - gx0) / cell), 0, st->grid_n - 1);
        int hy = clamp_int((int)((my - gy0) / cell), 0, st->grid_n - 1);
        c->rframe(gx0 + (double)hx * cell, gy0 + (double)hy * cell, cell, cell, 0.0, 2.0,
                  cui_rgb(255, 255, 255), 255);
        if (c->left_pressed) {
            if (st->tool == TOOL_FILL) {
                Pixel fill_c = Pixel(st->col_r, st->col_g, st->col_b, 255);
                int n = st->flood_fill(hx, hy, fill_c);
                if (n > 0) {
                    st->push_snapshot();
                    char sb[64];
                    snprintf(sb, sizeof(sb), "Flood filled %d cells.", n);
                    st->set_status(sb);
                }
            } else if (st->tool == TOOL_PICKER) {
                Pixel picked = st->pixels[hy * st->grid_n + hx];
                if (picked.a > 0) {
                    st->col_r = picked.r;
                    st->col_g = picked.g;
                    st->col_b = picked.b;
                    st->tool = TOOL_BRUSH;
                    char hr[4], hg[4], hb[4];
                    st->hex_byte(st->col_r, hr);
                    st->hex_byte(st->col_g, hg);
                    st->hex_byte(st->col_b, hb);
                    char sb[64];
                    snprintf(sb, sizeof(sb), "Picked #%s%s%s", hr, hg, hb);
                    st->set_status(sb);
                }
            } else {
                st->stroke_active = 1;
            }
        }
        if ((c->left_down || c->left_pressed) && (st->tool == TOOL_BRUSH || st->tool == TOOL_ERASER)) {
            Pixel col = st->tool == TOOL_ERASER ? Pixel(0, 0, 0, 0)
                                                : Pixel(st->col_r, st->col_g, st->col_b, 255);
            st->apply_brush(hx, hy, col);
        } else if (c->right_down || c->right_pressed) {
            if (!st->stroke_active)
                st->stroke_active = 1;
            st->apply_brush(hx, hy, Pixel(0, 0, 0, 0));
        }
    }
    if (st->stroke_active && !c->left_down && !c->right_down) {
        st->stroke_active = 0;
        st->push_snapshot();
    }

    /* ---- Right preview / palette / sliders ---- */
    double ix = rx + 10.0;
    double iw = rw0 - 20.0;
    double ry = body_y + 10.0;
    c->text((int)ix, (int)ry, 12, "Live Sprite Preview (1:1)", dim);
    ry += 20.0 + gap;

    /* preview box */
    double pbox_h = 132.0;
    double p_side = iw - 16.0;
    if (pbox_h - 8.0 < p_side)
        p_side = pbox_h - 8.0;
    double p_cell = p_side / (double)st->grid_n;
    double px0 = ix + (iw - p_cell * st->grid_n) * 0.5;
    double py0 = ry + (pbox_h - p_cell * st->grid_n) * 0.5;
    c->rrect(px0 - 4.0, py0 - 4.0, p_cell * st->grid_n + 8.0, p_cell * st->grid_n + 8.0, 6.0,
             cui_rgb(14, 17, 25), 255);
    for (int y = 0; y < st->grid_n; y++) {
        for (int x = 0; x < st->grid_n; x++) {
            Pixel p = st->pixels[y * st->grid_n + x];
            if (p.a > 0)
                c->fill(px0 + (double)x * p_cell, py0 + (double)y * p_cell, p_cell + 0.5, p_cell + 0.5,
                        cui_rgb(p.r, p.g, p.b), p.a);
        }
    }
    ry += pbox_h + gap;

    char hex_lbl[16];
    snprintf(hex_lbl, sizeof(hex_lbl), "#%02X%02X%02X", st->col_r, st->col_g, st->col_b);
    c->text((int)ix, (int)ry, 12, "Active Color", dim);
    c->text_r((int)(ix + iw), (int)ry, 13, hex_lbl, white);
    ry += 26.0 + gap;

    c->rrect(ix, ry, iw, 26.0, 6.0, cui_rgb(st->col_r, st->col_g, st->col_b), 255);
    c->rframe(ix, ry, iw, 26.0, 6.0, 1.0, border_c, 255);
    ry += 26.0 + gap;

    c->text((int)ix, (int)ry, 12, "Palette", dim);
    ry += 20.0 + gap;
    double pal_gap = 8.0;
    double pal_w = (iw - pal_gap * 3.0) / 4.0;
    double pal_h = 26.0;
    for (int row = 0; row < 4; row++) {
        for (int col_i = 0; col_i < 4; col_i++) {
            Pixel pc = st->palette_color(row * 4 + col_i);
            double bx = ix + (double)col_i * (pal_w + pal_gap);
            double by = ry + (double)row * (pal_h + pal_gap);
            int hov = enabled && c->in_rect(bx, by, pal_w, pal_h);
            CuiColor pcol = cui_rgb(pc.r, pc.g, pc.b);
            if (hov)
                pcol = pcol.mix(cui_rgb(255, 255, 255), 0.2);
            c->rrect(bx, by, pal_w, pal_h, 6.0, pcol, 255);
            int selected = (st->col_r == pc.r && st->col_g == pc.g && st->col_b == pc.b);
            c->rframe(bx, by, pal_w, pal_h, 6.0, selected ? 2.0 : 1.0,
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
    int *chans[3];
    chans[0] = &st->col_r;
    chans[1] = &st->col_g;
    chans[2] = &st->col_b;
    const char *chan_lbl[3];
    chan_lbl[0] = "Red:";
    chan_lbl[1] = "Green:";
    chan_lbl[2] = "Blue:";
    CuiColor chan_col[3];
    chan_col[0] = cui_rgb(239, 68, 68);
    chan_col[1] = cui_rgb(52, 211, 153);
    chan_col[2] = cui_rgb(59, 130, 246);
    CuiColor track_c = cui_rgb(42, 50, 68);
    double sl_x = ix + 52.0;
    double sl_w = iw - 52.0 - 36.0;
    for (int i = 0; i < 3; i++) {
        double sy = ry + (double)i * 32.0;
        char nbuf[8];
        c->text((int)ix, (int)(sy + 5.0), 12, chan_lbl[i], dim);
        c->slider(i + 1, sl_x, sy + 7.0, sl_w, 10.0, chans[i], track_c, chan_col[i], white);
        snprintf(nbuf, sizeof(nbuf), "%d", *chans[i]);
        c->text_r((int)(ix + iw), (int)(sy + 5.0), 12, nbuf, white);
    }

    /* ---- Bottom status bar ---- */
    char status_line[224];
    snprintf(status_line, sizeof(status_line), "%s  |  Left Click: Paint  |  Right Click: Erase", st->status_c());
    CuiColor status_c2 = (!this->export_feedback_err && this->has_feedback()) ? ok_c : dim;
    c->text((int)left, (int)(status_y + 3.0), 12, status_line, status_c2);

    /* ---- Export dialog popup ---- */
    if (this->show_export_dialog) {
        double pop_w = 500.0;
        double pop_h = 300.0;
        double pop_x = ((double)c->lw - pop_w) * 0.5;
        double pop_y = ((double)c->lh - pop_h) * 0.5;
        if (pop_x < 16.0) pop_x = 16.0;
        if (pop_y < 16.0) pop_y = 16.0;
        c->fill(0.0, 0.0, (double)c->lw, (double)c->lh, cui_rgb(0, 0, 0), 110);
        c->rrect(pop_x, pop_y, pop_w, pop_h, 10.0, cui_rgb(27, 32, 44), 255);
        c->rframe(pop_x, pop_y, pop_w, pop_h, 10.0, 1.5, cui_rgb(68, 82, 108), 255);
        double pix = pop_x + 14.0;
        double piw = pop_w - 28.0;
        c->text((int)pix, (int)(pop_y + 12.0), 16, "Export Sprite", white);

        double y = pop_y + 42.0;
        double name_lw = piw * 0.24;
        c->text((int)pix, (int)(y + 8.0), 13, "File Name", dim);
        c->edit_draw(&this->export_name, 900, pix + name_lw + 8.0, y, piw - name_lw - 8.0, 32.0, 14,
                     cui_rgb(30, 36, 48), white, cui_rgb(68, 82, 108), cui_rgb(96, 165, 250));

        y = pop_y + 82.0;
        c->text((int)pix, (int)y, 12, "Format", dim);
        y = pop_y + 102.0;
        double fw = (piw - 16.0) / 3.0;
        if (this->sbtn(c, pix, y, fw, 32.0, "PNG (16x Crisp)", 13,
                       this->export_fmt == FMT_PNG_16X ? &btn_active : &btn_idle, 1))
            this->export_fmt = FMT_PNG_16X;
        if (this->sbtn(c, pix + fw + 8.0, y, fw, 32.0, "PNG (1:1)", 13,
                       this->export_fmt == FMT_PNG_1X ? &btn_active : &btn_idle, 1))
            this->export_fmt = FMT_PNG_1X;
        if (this->sbtn(c, pix + (fw + 8.0) * 2.0, y, fw, 32.0, "PPM (P6)", 13,
                       this->export_fmt == FMT_PPM ? &btn_active : &btn_idle, 1))
            this->export_fmt = FMT_PPM;

        y = pop_y + 144.0;
        c->text((int)pix, (int)y, 12, "Destination", dim);
        y = pop_y + 164.0;
        double dw = (piw - 8.0) * 0.5;
        if (this->sbtn(c, pix, y, dw, 32.0, "Desktop", 13,
                       this->export_to_desktop ? &btn_active : &btn_idle, 1))
            this->export_to_desktop = 1;
        if (this->sbtn(c, pix + dw + 8.0, y, dw, 32.0, "Current Folder", 13,
                       this->export_to_desktop ? &btn_idle : &btn_active, 1))
            this->export_to_desktop = 0;

        y = pop_y + 206.0;
        char preview[900];
        char preview_path[700];
        build_export_path(this->export_to_desktop ? this->desktop_dir : ".",
                          this->export_name.text(), this->export_fmt, preview_path,
                          sizeof(preview_path));
        snprintf(preview, sizeof(preview), "Save to: %s", preview_path);
        char preview_fit[300];
        c->ellipsize(12, preview, (int)piw, preview_fit, sizeof(preview_fit));
        c->text((int)pix, (int)y, 12, preview_fit, dim);

        y = pop_y + 234.0;
        double bw = (piw - 8.0) * 0.5;
        if (this->sbtn(c, pix, y, bw, 34.0, "Save Now", 14, &btn_ok, 1))
            this->pending_export = 1;
        if (this->sbtn(c, pix + bw + 8.0, y, bw, 34.0, "Close", 14, &btn_idle, 1)) {
            this->show_export_dialog = 0;
        }

        if (this->has_feedback()) {
            char fit[300];
            c->ellipsize(12, this->export_feedback.c_str(), (int)piw, fit, sizeof(fit));
            c->text((int)pix, (int)(pop_y + 278.0), 12, fit,
                    this->export_feedback_err ? err_c : ok_c);
        }
    }
}

static void studio_cmd(void *ctx, char **tok, int nt) {
    StudioApp *app = (StudioApp *)ctx;
    app->command(tok, nt);
}

int main(int argc, char **argv) {
    if (argc >= 2 && (strcmp(argv[1], "--selftest") == 0 || strcmp(argv[1], "--test") == 0))
        return run_selftest();

    StudioApp app;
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
            app.demo = 1;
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

    app.studio.init();
    app.export_name.set("goose_sprite");
    app.export_fmt = FMT_PNG_16X;
    app.export_to_desktop = 1;
    default_export_dir(app.desktop_dir, sizeof(app.desktop_dir));
    if (app.demo)
        app.studio.set_status("16x16 Goose Mascot - Ready to paint or export PNG/PPM.");

    if (export_test != nullptr) {
        int ok = app.studio.export_sprite_file(export_test, FMT_PNG_16X);
        if (!ok) {
            fprintf(stderr, "pixel-studio: failed --export-test %s\n", export_test);
            return 1;
        }
        printf("exported %s\n", export_test);
        return 0;
    }

    Cui c = Cui();
    if (!c.open_mode("C+ Pixel Studio", 980, 640, 1, bench > 0 ? 0 : 1)) {
        fprintf(stderr, "pixel-studio: failed to open the SDL3 window\n");
        return 1;
    }
    if (shot != nullptr && script == nullptr && frames <= 0)
        frames = 2;
    c.frames_limit = frames > 0 ? frames : -1;
    c.bench = bench > 0 ? 1 : 0;
    c.on_command = studio_cmd;
    c.cmd_ctx = &app;
    if (shot != nullptr)
        snprintf(c.shot_path, sizeof(c.shot_path), "%s", shot);
    if (script != nullptr)
        c.script_load(script);

    Uint64 bench_start = SDL_GetPerformanceCounter();
    while (!c.quit) {
        c.begin_frame();
        if (c.script_active)
            c.script_step();
        c.pump();
        c.sync_size();
        app.ui(&c);
        if (app.pending_export) {
            app.pending_export = 0;
            app.do_export();
        }
        if (shot != nullptr && !c.script_active && c.frame_count == c.frames_limit - 1)
            c.shot_pending = 1;
        c.end_frame();
        if (c.frames_limit > 0 && c.frame_count >= c.frames_limit)
            break;
    }
    double bench_sec = (double)(SDL_GetPerformanceCounter() - bench_start) / (double)c.freq;
    if (bench > 0) {
        int rendered = c.frame_count > 0 ? c.frame_count : 1;
        double ms = bench_sec * 1000.0 / (double)rendered;
        printf("{\"frames\":%d,\"ms_per_frame\":%.4f,\"fps\":%.2f}\n", rendered, ms, 1000.0 / ms);
    }
    c.close();
    return 0;
}
