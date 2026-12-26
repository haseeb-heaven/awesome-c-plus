/* cgimp_core — editor core facade for the WebAssembly browser build.
 *
 * Includes the same cgimp_doc.hp (layers, selections, brush engine, filters,
 * geometry and 32-state history) that drives the native SDL3 editor and CLI,
 * and adds a small stateful facade the browser canvas drives: load RGBA pixels,
 * paint strokes, select (rect / lasso), fill, filter, crop, resize, rotate,
 * flip, layer operations, undo/redo and a flattened RGBA composite.
 *
 * No SDL3 and no file IO: pixel codecs live in the browser (canvas ImageData),
 * everything else is the shared C+ editor core.
 */
#define CGIMP_WASM_CORE 1
#include "cgimp_doc.hp"

#define CG_CORE_HISTORY_MAX 16

#define CG_TOOL_BRUSH 0
#define CG_TOOL_PENCIL 1
#define CG_TOOL_ERASER 2
#define CG_TOOL_RECT 3
#define CG_TOOL_LASSO 4
#define CG_TOOL_FILL 5
#define CG_TOOL_CROP 6

#define CG_LASSO_MAX 4096

typedef struct {
    int ready;
    CPLUS_NULLABLE CgDoc *doc;
    CgHist hist;
    CgImage composite;
    int composite_dirty;
    /* paint settings */
    double paint_size;
    int paint_soft;
    int paint_erase;
    CgRgba fg;
    /* live stroke */
    CgStroke stroke;
    int stroke_active;
    double stroke_x;
    double stroke_y;
    /* live lasso */
    double lasso_x[CG_LASSO_MAX];
    double lasso_y[CG_LASSO_MAX];
    int lasso_n;
} CgCore;

static CgCore g_core;

int cg_core_selection_count(void);

/* ---------------- internal helpers ---------------- */

static void cg_core_reset_state(void) {
    if (g_core.stroke_active) {
        cg_stroke_free(&g_core.stroke);
        g_core.stroke_active = 0;
    }
    if (g_core.doc != nullptr) {
        cg_doc_free(g_core.doc);
        g_core.doc = nullptr;
    }
    cg_hist_free(&g_core.hist);
    if (g_core.composite.px != nullptr)
        cg_img_free(&g_core.composite);
    g_core.composite = cg_img_empty();
    g_core.composite_dirty = 1;
    g_core.lasso_n = 0;
    g_core.ready = 0;
}

static void cg_core_sync(void) {
    if (!g_core.composite_dirty)
        return;
    if (g_core.composite.px != nullptr)
        cg_img_free(&g_core.composite);
    g_core.composite = cg_img_empty();
    if (g_core.doc != nullptr)
        cg_doc_render(g_core.doc, &g_core.composite);
    g_core.composite_dirty = 0;
}

static void cg_core_put(CgImage *im, int x, int y, int r, int g, int b, int a) {
    cg_set_px(im, x, y, cg_rgba((unsigned char)r, (unsigned char)g, (unsigned char)b, (unsigned char)a));
}

/* Starter canvas: a dusk landscape (sky gradient, sun, hills, sea) painted
 * procedurally so the editor is usable even without loading an image. */
static void cg_core_draw_starter(CgDoc *d) {
    if (d == nullptr || d->n <= 0)
        return;
    CgImage *im = &d->layers[0].img;
    int w = im->w;
    int h = im->h;
    int horizon = (int)((double)h * 0.56);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            double u = (double)x / (double)(w > 1 ? w - 1 : 1);
            if (y < horizon) {
                double t = (double)y / (double)(horizon > 0 ? horizon : 1);
                int r = (int)(36.0 + (238.0 - 36.0) * t + 18.0 * (u - 0.5));
                int g = (int)(62.0 + (176.0 - 62.0) * t - 10.0 * u * (1.0 - t));
                int b = (int)(122.0 + (140.0 - 122.0) * t + 60.0 * (1.0 - t) * (1.0 - u));
                cg_core_put(im, x, y, r, g, b, 255);
            } else {
                double t = (double)(y - horizon) / (double)(h - horizon > 0 ? h - horizon : 1);
                int r = (int)(22.0 + 26.0 * t);
                int g = (int)(58.0 + 44.0 * t);
                int b = (int)(106.0 - 34.0 * t);
                cg_core_put(im, x, y, r, g, b, 255);
            }
        }
    }
    /* sun */
    int sx = (int)((double)w * 0.70);
    int sy = (int)((double)h * 0.30);
    int sr = (int)((double)h * 0.11);
    for (int y = sy - sr; y <= sy + sr; y++) {
        for (int x = sx - sr; x <= sx + sr; x++) {
            double dx = (double)(x - sx);
            double dy = (double)(y - sy);
            double dist = sqrt(dx * dx + dy * dy);
            if (dist > (double)sr + 12.0)
                continue;
            double a = cg_clamp_d(((double)sr + 12.0 - dist) / 12.0, 0.0, 1.0);
            CgRgba base = cg_get_px(im, x, y);
            CgRgba sun = cg_rgba(255, 236, 168, 255);
            cg_set_px(im, x, y, cg_over_rgba(base, sun, a));
        }
    }
    /* distant hills */
    for (int x = 0; x < w; x++) {
        double u = (double)x / (double)(w > 1 ? w - 1 : 1);
        int top1 = horizon - (int)(h * 0.13 * (0.55 + 0.45 * sin(u * 9.0 + 0.4)));
        int top2 = horizon - (int)(h * 0.07 * (0.50 + 0.50 * sin(u * 15.0 + 2.1)));
        for (int y = top1; y < horizon; y++)
            cg_core_put(im, x, y, 38, 66, 96, 255);
        for (int y = top2; y < horizon; y++)
            cg_core_put(im, x, y, 24, 48, 76, 255);
    }
    /* foreground shore */
    int shore = h - (int)((double)h * 0.10);
    for (int y = shore; y < h; y++) {
        double t = (double)(y - shore) / (double)(h - shore > 0 ? h - shore : 1);
        for (int x = 0; x < w; x++) {
            int r = (int)(18.0 + 14.0 * t);
            int g = (int)(34.0 + 22.0 * t);
            int b = (int)(50.0 + 20.0 * t);
            cg_core_put(im, x, y, r, g, b, 255);
        }
    }
}

static int cg_core_replace_doc(CPLUS_NULLABLE CgDoc *d) {
    if (d == nullptr)
        return 0;
    if (g_core.stroke_active) {
        cg_stroke_free(&g_core.stroke);
        g_core.stroke_active = 0;
    }
    if (g_core.doc != nullptr)
        cg_doc_free(g_core.doc);
    cg_hist_free(&g_core.hist);
    g_core.doc = d;
    g_core.lasso_n = 0;
    if (cg_hist_init(&g_core.hist, d, CG_CORE_HISTORY_MAX) != 0) {
        cg_doc_free(d);
        g_core.doc = nullptr;
        g_core.ready = 0;
        return 0;
    }
    g_core.ready = 1;
    g_core.composite_dirty = 1;
    return 1;
}

/* ---------------- lifecycle ---------------- */

int cg_core_init(void) {
    cg_core_reset_state();
    CgDoc *d = cg_doc_new(640, 420, cg_rgba(24, 28, 38, 255));
    if (d == nullptr)
        return 0;
    cg_core_draw_starter(d);
    g_core.fg = cg_rgba(255, 92, 92, 255);
    g_core.paint_size = 12.0;
    g_core.paint_soft = 1;
    g_core.paint_erase = 0;
    if (cg_core_replace_doc(d) == 0)
        return 0;
    cg_core_sync();
    return 1;
}

int cg_core_reset(void) {
    return cg_core_init();
}

int cg_core_load_rgba(const unsigned char *px, int w, int h) {
    if (px == nullptr || w <= 0 || h <= 0 || w > 4096 || h > 4096)
        return 0;
    if ((size_t)w * (size_t)h > 16000000u)
        return 0;
    CgImage im = cg_img_new(w, h);
    if (!cg_img_valid(&im))
        return 0;
    memcpy(im.px, px, (size_t)w * (size_t)h * 4u);
    CgDoc *d = cg_doc_from_image(&im);
    if (d == nullptr) {
        cg_img_free(&im);
        return 0;
    }
    return cg_core_replace_doc(d);
}

/* ---------------- paint ---------------- */

void cg_core_set_paint(double size, int soft, int erase, int r, int g, int b, int a) {
    if (size < 1.0) size = 1.0;
    if (size > 200.0) size = 200.0;
    g_core.paint_size = size;
    g_core.paint_soft = soft != 0 ? 1 : 0;
    g_core.paint_erase = erase != 0 ? 1 : 0;
    g_core.fg = cg_rgba(cg_clamp_i(r), cg_clamp_i(g), cg_clamp_i(b), cg_clamp_i(a));
}

void cg_core_set_color(int r, int g, int b, int a) {
    g_core.fg = cg_rgba(cg_clamp_i(r), cg_clamp_i(g), cg_clamp_i(b), cg_clamp_i(a));
}

int cg_core_stroke_begin(double x, double y) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    CgLayer *l = cg_doc_active_layer(g_core.doc);
    if (l == nullptr)
        return 0;
    if (g_core.stroke_active != 0) {
        cg_stroke_free(&g_core.stroke);
        g_core.stroke_active = 0;
    }
    if (cg_stroke_begin(&g_core.stroke, &l->img) != 0)
        return 0;
    g_core.stroke_active = 1;
    g_core.stroke_x = x;
    g_core.stroke_y = y;
    cg_stroke_segment(&g_core.stroke, &l->img, x, y, x, y, g_core.paint_size,
                      g_core.paint_soft, g_core.fg, g_core.paint_erase, g_core.doc->sel);
    g_core.composite_dirty = 1;
    return 1;
}

void cg_core_stroke_to(double x, double y) {
    if (!g_core.stroke_active || g_core.doc == nullptr)
        return;
    CgLayer *l = cg_doc_active_layer(g_core.doc);
    if (l == nullptr)
        return;
    cg_stroke_segment(&g_core.stroke, &l->img, g_core.stroke_x, g_core.stroke_y, x, y,
                      g_core.paint_size, g_core.paint_soft, g_core.fg, g_core.paint_erase, g_core.doc->sel);
    g_core.stroke_x = x;
    g_core.stroke_y = y;
    g_core.composite_dirty = 1;
}

int cg_core_stroke_end(void) {
    if (!g_core.stroke_active || g_core.doc == nullptr)
        return 0;
    cg_stroke_free(&g_core.stroke);
    g_core.stroke_active = 0;
    const char *label = "Brush";
    if (g_core.paint_erase != 0)
        label = "Eraser";
    else if (g_core.paint_soft == 0)
        label = "Pencil";
    cg_hist_commit(&g_core.hist, g_core.doc, label);
    g_core.composite_dirty = 1;
    return 1;
}

/* ---------------- selection ---------------- */

int cg_core_rect_select(int x0, int y0, int x1, int y1) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    int xa = x0 < x1 ? x0 : x1;
    int ya = y0 < y1 ? y0 : y1;
    int xb = x0 > x1 ? x0 : x1;
    int yb = y0 > y1 ? y0 : y1;
    if (xb < 0 || yb < 0 || xa >= g_core.doc->w || ya >= g_core.doc->h)
        return 0;
    cg_doc_sel_rect(g_core.doc, xa, ya, xb - xa + 1, yb - ya + 1);
    g_core.composite_dirty = 1;
    return cg_core_selection_count();
}

void cg_core_select_none(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return;
    cg_doc_sel_none(g_core.doc);
    g_core.composite_dirty = 1;
}

void cg_core_select_all(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return;
    cg_doc_sel_all(g_core.doc);
    g_core.composite_dirty = 1;
}

void cg_core_select_invert(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return;
    cg_doc_sel_invert(g_core.doc);
    g_core.composite_dirty = 1;
}

void cg_core_lasso_begin(void) {
    g_core.lasso_n = 0;
}

void cg_core_lasso_add(double x, double y) {
    if (g_core.lasso_n >= CG_LASSO_MAX)
        return;
    g_core.lasso_x[g_core.lasso_n] = x;
    g_core.lasso_y[g_core.lasso_n] = y;
    g_core.lasso_n++;
}

int cg_core_lasso_commit(void) {
    if (!g_core.ready || g_core.doc == nullptr || g_core.lasso_n < 3)
        return 0;
    cg_doc_sel_lasso(g_core.doc, g_core.lasso_x, g_core.lasso_y, g_core.lasso_n);
    g_core.lasso_n = 0;
    g_core.composite_dirty = 1;
    return cg_core_selection_count();
}

int cg_core_selection_active(void) {
    return g_core.ready && g_core.doc != nullptr && g_core.doc->sel != nullptr ? 1 : 0;
}

int cg_core_selection_count(void) {
    if (!g_core.ready || g_core.doc == nullptr || g_core.doc->sel == nullptr)
        return 0;
    return (int)cg_mask_count(g_core.doc->sel, g_core.doc->w, g_core.doc->h);
}

const unsigned char *cg_core_sel_ptr(void) {
    if (!g_core.ready || g_core.doc == nullptr || g_core.doc->sel == nullptr)
        return nullptr;
    return g_core.doc->sel;
}

/* ---------------- filling / clearing ---------------- */

int cg_core_fill_at(int x, int y) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    CgLayer *l = cg_doc_active_layer(g_core.doc);
    if (l == nullptr)
        return 0;
    int n = cg_flood_fill(&l->img, x, y, g_core.fg, 16, g_core.doc->sel);
    if (n <= 0)
        return 0;
    cg_hist_commit(&g_core.hist, g_core.doc, "Fill");
    g_core.composite_dirty = 1;
    return n;
}

int cg_core_fill_selection(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    CgLayer *l = cg_doc_active_layer(g_core.doc);
    if (l == nullptr)
        return 0;
    int n = cg_fill_area(&l->img, g_core.fg, g_core.doc->sel);
    if (n <= 0)
        return 0;
    cg_hist_commit(&g_core.hist, g_core.doc, "Fill");
    g_core.composite_dirty = 1;
    return n;
}

int cg_core_clear_selection(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    CgLayer *l = cg_doc_active_layer(g_core.doc);
    if (l == nullptr)
        return 0;
    int n = cg_clear_area(&l->img, g_core.doc->sel);
    if (n <= 0)
        return 0;
    cg_hist_commit(&g_core.hist, g_core.doc, "Clear");
    g_core.composite_dirty = 1;
    return n;
}

/* ---------------- filters ---------------- */

static const char *cg_core_fx_label(int which) {
    switch (which) {
        case CG_FX_BLUR: return "Blur";
        case CG_FX_SHARPEN: return "Sharpen";
        case CG_FX_LEVELS: return "Levels";
        case CG_FX_THRESHOLD: return "Threshold";
        case CG_FX_GRAYSCALE: return "Grayscale";
        case CG_FX_INVERT: return "Invert";
        case CG_FX_BRIGHTNESS: return "Brightness";
        case CG_FX_CONTRAST: return "Contrast";
        default: return "Filter";
    }
}

int cg_core_apply_filter(int which, double a, double b, double c) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    if (which < CG_FX_BLUR || which > CG_FX_CONTRAST)
        return 0;
    CgLayer *l = cg_doc_active_layer(g_core.doc);
    if (l == nullptr)
        return 0;
    cg_doc_fx_layer(&l->img, which, a, b, c, g_core.doc->sel);
    cg_hist_commit(&g_core.hist, g_core.doc, cg_core_fx_label(which));
    g_core.composite_dirty = 1;
    return 1;
}

/* ---------------- geometry ---------------- */

int cg_core_crop(int x, int y, int w, int h) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    if (cg_doc_crop(g_core.doc, x, y, w, h) != 0)
        return 0;
    cg_hist_commit(&g_core.hist, g_core.doc, "Crop");
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_crop_to_selection(void) {
    if (!g_core.ready || g_core.doc == nullptr || g_core.doc->sel == nullptr)
        return 0;
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    if (cg_mask_bbox(g_core.doc->sel, g_core.doc->w, g_core.doc->h, &bx0, &by0, &bx1, &by1) == 0)
        return 0;
    if (cg_doc_crop(g_core.doc, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1) != 0)
        return 0;
    cg_hist_commit(&g_core.hist, g_core.doc, "Crop to Selection");
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_resize(int nw, int nh) {
    if (!g_core.ready || g_core.doc == nullptr || nw <= 0 || nh <= 0 || nw > 4096 || nh > 4096)
        return 0;
    if ((size_t)nw * (size_t)nh > 16000000u)
        return 0;
    cg_doc_resize(g_core.doc, nw, nh, CG_FILTER_BILINEAR);
    cg_hist_commit(&g_core.hist, g_core.doc, "Resize");
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_rotate90(int turns) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    cg_doc_rotate(g_core.doc, (double)turns * 90.0, cg_rgba(0, 0, 0, 0));
    cg_hist_commit(&g_core.hist, g_core.doc, "Rotate");
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_rotate_deg(double degrees) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    cg_doc_rotate(g_core.doc, degrees, cg_rgba(0, 0, 0, 0));
    cg_hist_commit(&g_core.hist, g_core.doc, "Rotate");
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_flip(int horizontal) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    cg_doc_flip(g_core.doc, horizontal != 0 ? 1 : 0);
    cg_hist_commit(&g_core.hist, g_core.doc, horizontal != 0 ? "Flip Horizontal" : "Flip Vertical");
    g_core.composite_dirty = 1;
    return 1;
}

/* ---------------- layers ---------------- */

int cg_core_layer_count(void) {
    return g_core.ready && g_core.doc != nullptr ? g_core.doc->n : 0;
}

int cg_core_active_layer(void) {
    return g_core.ready && g_core.doc != nullptr ? g_core.doc->active : -1;
}

int cg_core_set_layer_active(int i) {
    if (!g_core.ready || g_core.doc == nullptr || i < 0 || i >= g_core.doc->n)
        return 0;
    g_core.doc->active = i;
    return 1;
}

int cg_core_layer_visible(int i) {
    if (!g_core.ready || g_core.doc == nullptr || i < 0 || i >= g_core.doc->n)
        return 0;
    return g_core.doc->layers[i].visible != 0 ? 1 : 0;
}

const char *cg_core_layer_name(int i) {
    if (!g_core.ready || g_core.doc == nullptr || i < 0 || i >= g_core.doc->n)
        return "";
    return g_core.doc->layers[i].name;
}

int cg_core_toggle_layer(int i) {
    if (!g_core.ready || g_core.doc == nullptr || i < 0 || i >= g_core.doc->n)
        return 0;
    g_core.doc->layers[i].visible = g_core.doc->layers[i].visible != 0 ? 0 : 1;
    cg_hist_commit(&g_core.hist, g_core.doc, "Toggle Visibility");
    g_core.composite_dirty = 1;
    return g_core.doc->layers[i].visible;
}

int cg_core_add_layer(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return -1;
    int at = cg_doc_add_layer(g_core.doc, nullptr);
    if (at < 0)
        return -1;
    cg_hist_commit(&g_core.hist, g_core.doc, "Add Layer");
    g_core.composite_dirty = 1;
    return at;
}

int cg_core_duplicate_layer(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return -1;
    int at = cg_doc_duplicate_layer(g_core.doc);
    if (at < 0)
        return -1;
    cg_hist_commit(&g_core.hist, g_core.doc, "Duplicate Layer");
    g_core.composite_dirty = 1;
    return at;
}

int cg_core_delete_layer(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    if (cg_doc_delete_layer(g_core.doc) != 0)
        return 0;
    cg_hist_commit(&g_core.hist, g_core.doc, "Delete Layer");
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_move_layer(int dir) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    if (cg_doc_move_layer(g_core.doc, dir >= 0 ? 1 : -1) == 0)
        return 0;
    cg_hist_commit(&g_core.hist, g_core.doc, dir >= 0 ? "Raise Layer" : "Lower Layer");
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_merge_down(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    if (cg_doc_merge_down(g_core.doc) != 0)
        return 0;
    cg_hist_commit(&g_core.hist, g_core.doc, "Merge Down");
    g_core.composite_dirty = 1;
    return 1;
}

/* ---------------- history ---------------- */

int cg_core_undo(void) {
    if (!g_core.ready || cg_hist_can_undo(&g_core.hist) == 0)
        return 0;
    CgDoc *snap = cg_hist_undo(&g_core.hist);
    if (snap == nullptr)
        return 0;
    if (g_core.stroke_active) {
        cg_stroke_free(&g_core.stroke);
        g_core.stroke_active = 0;
    }
    if (g_core.doc != nullptr)
        cg_doc_free(g_core.doc);
    g_core.doc = snap;
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_redo(void) {
    if (!g_core.ready || cg_hist_can_redo(&g_core.hist) == 0)
        return 0;
    CgDoc *snap = cg_hist_redo(&g_core.hist);
    if (snap == nullptr)
        return 0;
    if (g_core.doc != nullptr)
        cg_doc_free(g_core.doc);
    g_core.doc = snap;
    g_core.composite_dirty = 1;
    return 1;
}

int cg_core_can_undo(void) {
    return g_core.ready && cg_hist_can_undo(&g_core.hist) ? 1 : 0;
}

int cg_core_can_redo(void) {
    return g_core.ready && cg_hist_can_redo(&g_core.hist) ? 1 : 0;
}

const char *cg_core_undo_label(void) {
    if (!g_core.ready)
        return "";
    return cg_hist_undo_label(&g_core.hist);
}

const char *cg_core_redo_label(void) {
    if (!g_core.ready)
        return "";
    return cg_hist_redo_label(&g_core.hist);
}

/* ---------------- composite output ---------------- */

const unsigned char *cg_core_fb(void) {
    if (!g_core.ready)
        return nullptr;
    cg_core_sync();
    return g_core.composite.px;
}

int cg_core_w(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    return g_core.doc->w;
}

int cg_core_h(void) {
    if (!g_core.ready || g_core.doc == nullptr)
        return 0;
    return g_core.doc->h;
}

unsigned cg_core_hash(void) {
    if (!g_core.ready)
        return 0u;
    cg_core_sync();
    if (!cg_img_valid(&g_core.composite))
        return 0u;
    unsigned h = 2166136261u;
    size_t n = (size_t)g_core.composite.w * (size_t)g_core.composite.h * 4u;
    for (size_t i = 0; i < n; i++) {
        h ^= (unsigned)g_core.composite.px[i];
        h *= 16777619u;
    }
    return h;
}

void *cg_core_alloc(unsigned int bytes) {
    return malloc((size_t)bytes);
}

void cg_core_free(void *p) {
    if (p != nullptr)
        free(p);
}
