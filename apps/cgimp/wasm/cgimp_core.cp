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

class CgCore {
    int ready;
    CPLUS_NULLABLE CgDoc *doc;
    CgHistory hist;
    CgImage composite;
    int composite_dirty;
    /* paint settings */
    double paint_size;
    int paint_soft;
    int paint_erase;
    CgColor fg;
    /* live stroke */
    CgStroke stroke;
    int stroke_active;
    double stroke_x;
    double stroke_y;
    /* live lasso */
    double lasso_x[CG_LASSO_MAX];
    double lasso_y[CG_LASSO_MAX];
    int lasso_n;

    CgCore(void);
    void cg_core_reset_state(void);
    void cg_core_sync(void);
    void cg_core_put(CgImage *im, int x, int y, int r, int g, int b, int a);
    void cg_core_draw_starter(CgDoc *d);
    int cg_core_replace_doc(CPLUS_NULLABLE CgDoc *d);
    int cg_core_init(void);
    int cg_core_reset(void);
    int cg_core_load_rgba(const unsigned char *px, int w, int h);
    void cg_core_set_paint(double size, int soft, int erase, int r, int g, int b, int a);
    void cg_core_set_color(int r, int g, int b, int a);
    int cg_core_stroke_begin(double x, double y);
    void cg_core_stroke_to(double x, double y);
    int cg_core_stroke_end(void);
    int cg_core_rect_select(int x0, int y0, int x1, int y1);
    void cg_core_select_none(void);
    void cg_core_select_all(void);
    void cg_core_select_invert(void);
    void cg_core_lasso_begin(void);
    void cg_core_lasso_add(double x, double y);
    int cg_core_lasso_commit(void);
    int cg_core_selection_active(void);
    CPLUS_NULLABLE const unsigned char *cg_core_sel_ptr(void);
    CPLUS_NULLABLE const char *cg_core_layer_name(int i);
    CPLUS_NULLABLE const char *cg_core_undo_label(void);
    CPLUS_NULLABLE const char *cg_core_redo_label(void);
    CPLUS_NULLABLE const unsigned char *cg_core_fb(void);
    void *cg_core_alloc(unsigned int bytes);
        int cg_core_fill_at(int x, int y);
    int cg_core_fill_selection(void);
    int cg_core_clear_selection(void);
    int cg_core_apply_filter(int which, double a, double b, double c);
    int cg_core_crop(int x, int y, int w, int h);
    int cg_core_crop_to_selection(void);
    int cg_core_resize(int nw, int nh);
    int cg_core_rotate90(int turns);
    int cg_core_rotate_deg(double degrees);
    int cg_core_flip(int horizontal);
    int cg_core_layer_count(void);
    int cg_core_active_layer(void);
    int cg_core_set_layer_active(int i);
    int cg_core_layer_visible(int i);
    int cg_core_toggle_layer(int i);
    int cg_core_add_layer(void);
    int cg_core_duplicate_layer(void);
    int cg_core_delete_layer(void);
    int cg_core_move_layer(int dir);
    int cg_core_merge_down(void);
    int cg_core_undo(void);
    int cg_core_redo(void);
    int cg_core_can_undo(void);
    int cg_core_can_redo(void);
    int cg_core_w(void);
    int cg_core_h(void);
    unsigned cg_core_hash(void);
    void cg_core_free(void *p);

};

CgCore::CgCore(void) {
    memset(&this, 0, sizeof(this));
}


static CgCore g_core;


/* ---------------- internal helpers ---------------- */

void CgCore::cg_core_reset_state(void) {
    if (self->stroke_active) {
        self->stroke.drop();
        self->stroke_active = 0;
    }
    if (self->doc != nullptr) {
        cg_doc_free(self->doc);
        self->doc = nullptr;
    }
    self->hist.drop();
    if (self->composite.px != nullptr)
        self->composite.drop();
    self->composite = CgImage();
    self->composite_dirty = 1;
    self->lasso_n = 0;
    self->ready = 0;
}

void CgCore::cg_core_sync(void) {
    if (!self->composite_dirty)
        return;
    if (self->composite.px != nullptr)
        self->composite.drop();
    self->composite = CgImage();
    if (self->doc != nullptr)
        self->doc->render(&self->composite);
    self->composite_dirty = 0;
}

void CgCore::cg_core_put(CgImage *im, int x, int y, int r, int g, int b, int a) {
    im->set(x, y, cg_make_color((unsigned char)r, (unsigned char)g, (unsigned char)b, (unsigned char)a));
}

/* Starter canvas: a dusk landscape (sky gradient, sun, hills, sea) painted
 * procedurally so the editor is usable even without loading an image. */
void CgCore::cg_core_draw_starter(CgDoc *d) {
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
                self->cg_core_put(im, x, y, r, g, b, 255);
            } else {
                double t = (double)(y - horizon) / (double)(h - horizon > 0 ? h - horizon : 1);
                int r = (int)(22.0 + 26.0 * t);
                int g = (int)(58.0 + 44.0 * t);
                int b = (int)(106.0 - 34.0 * t);
                self->cg_core_put(im, x, y, r, g, b, 255);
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
            CgColor base = im->get(x, y);
            CgColor sun = cg_make_color(255, 236, 168, 255);
            im->set(x, y, cg_over(base, sun, a));
        }
    }
    /* distant hills */
    for (int x = 0; x < w; x++) {
        double u = (double)x / (double)(w > 1 ? w - 1 : 1);
        int top1 = horizon - (int)(h * 0.13 * (0.55 + 0.45 * sin(u * 9.0 + 0.4)));
        int top2 = horizon - (int)(h * 0.07 * (0.50 + 0.50 * sin(u * 15.0 + 2.1)));
        for (int y = top1; y < horizon; y++)
            self->cg_core_put(im, x, y, 38, 66, 96, 255);
        for (int y = top2; y < horizon; y++)
            self->cg_core_put(im, x, y, 24, 48, 76, 255);
    }
    /* foreground shore */
    int shore = h - (int)((double)h * 0.10);
    for (int y = shore; y < h; y++) {
        double t = (double)(y - shore) / (double)(h - shore > 0 ? h - shore : 1);
        for (int x = 0; x < w; x++) {
            int r = (int)(18.0 + 14.0 * t);
            int g = (int)(34.0 + 22.0 * t);
            int b = (int)(50.0 + 20.0 * t);
            self->cg_core_put(im, x, y, r, g, b, 255);
        }
    }
}

int CgCore::cg_core_replace_doc(CPLUS_NULLABLE CgDoc *d) {
    if (d == nullptr)
        return 0;
    if (self->stroke_active) {
        self->stroke.drop();
        self->stroke_active = 0;
    }
    if (self->doc != nullptr)
        cg_doc_free(self->doc);
    self->hist.drop();
    self->doc = d;
    self->lasso_n = 0;
    if (self->hist.init(d, CG_CORE_HISTORY_MAX) != 0) {
        cg_doc_free(d);
        self->doc = nullptr;
        self->ready = 0;
        return 0;
    }
    self->ready = 1;
    self->composite_dirty = 1;
    return 1;
}

/* ---------------- lifecycle ---------------- */

int CgCore::cg_core_init(void) {
    self->cg_core_reset_state();
    CgDoc *d = cg_doc_new_rgba(640, 420, 24, 28, 38, 255);
    if (d == nullptr)
        return 0;
    self->cg_core_draw_starter(d);
    self->fg = cg_make_color(255, 92, 92, 255);
    self->paint_size = 12.0;
    self->paint_soft = 1;
    self->paint_erase = 0;
    if (self->cg_core_replace_doc(d) == 0)
        return 0;
    self->cg_core_sync();
    return 1;
}

int CgCore::cg_core_reset(void) {
    return self->cg_core_init();
}

int CgCore::cg_core_load_rgba(const unsigned char *px, int w, int h) {
    if (px == nullptr || w <= 0 || h <= 0 || w > 4096 || h > 4096)
        return 0;
    if ((size_t)w * (size_t)h > 16000000u)
        return 0;
    CgImage im = cg_image_new(w, h);
    if (!im.valid())
        return 0;
    memcpy(im.px, px, (size_t)w * (size_t)h * 4u);
    CgDoc *d = cg_doc_from_image(&im);
    if (d == nullptr) {
        im.drop();
        return 0;
    }
    return self->cg_core_replace_doc(d);
}

/* ---------------- paint ---------------- */

void CgCore::cg_core_set_paint(double size, int soft, int erase, int r, int g, int b, int a) {
    if (size < 1.0) size = 1.0;
    if (size > 200.0) size = 200.0;
    self->paint_size = size;
    self->paint_soft = soft != 0 ? 1 : 0;
    self->paint_erase = erase != 0 ? 1 : 0;
    self->fg = cg_make_color(cg_clamp_i(r), cg_clamp_i(g), cg_clamp_i(b), cg_clamp_i(a));
}

void CgCore::cg_core_set_color(int r, int g, int b, int a) {
    self->fg = cg_make_color(cg_clamp_i(r), cg_clamp_i(g), cg_clamp_i(b), cg_clamp_i(a));
}

int CgCore::cg_core_stroke_begin(double x, double y) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    CgLayer *l = self->doc->active_layer();
    if (l == nullptr)
        return 0;
    if (self->stroke_active != 0) {
        self->stroke.drop();
        self->stroke_active = 0;
    }
    if (self->stroke.begin(&l->img) != 0)
        return 0;
    self->stroke_active = 1;
    self->stroke_x = x;
    self->stroke_y = y;
    self->stroke.segment(&l->img, x, y, x, y, self->paint_size,
                      self->paint_soft, self->fg, self->paint_erase, self->doc->sel_ptr());
    self->composite_dirty = 1;
    return 1;
}

void CgCore::cg_core_stroke_to(double x, double y) {
    if (!self->stroke_active || self->doc == nullptr)
        return;
    CgLayer *l = self->doc->active_layer();
    if (l == nullptr)
        return;
    self->stroke.segment(&l->img, self->stroke_x, self->stroke_y, x, y,
                      self->paint_size, self->paint_soft, self->fg, self->paint_erase, self->doc->sel_ptr());
    self->stroke_x = x;
    self->stroke_y = y;
    self->composite_dirty = 1;
}

int CgCore::cg_core_stroke_end(void) {
    if (!self->stroke_active || self->doc == nullptr)
        return 0;
    self->stroke.drop();
    self->stroke_active = 0;
    const char *label = "Brush";
    if (self->paint_erase != 0)
        label = "Eraser";
    else if (self->paint_soft == 0)
        label = "Pencil";
    self->hist.commit(self->doc, label);
    self->composite_dirty = 1;
    return 1;
}

/* ---------------- selection ---------------- */

int CgCore::cg_core_rect_select(int x0, int y0, int x1, int y1) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    int xa = x0 < x1 ? x0 : x1;
    int ya = y0 < y1 ? y0 : y1;
    int xb = x0 > x1 ? x0 : x1;
    int yb = y0 > y1 ? y0 : y1;
    if (xb < 0 || yb < 0 || xa >= self->doc->w || ya >= self->doc->h)
        return 0;
    self->doc->sel_rect( xa, ya, xb - xa + 1, yb - ya + 1);
    self->composite_dirty = 1;
    return self->cg_core_selection_count();
}

void CgCore::cg_core_select_none(void) {
    if (!self->ready || self->doc == nullptr)
        return;
    self->doc->sel_none();
    self->composite_dirty = 1;
}

void CgCore::cg_core_select_all(void) {
    if (!self->ready || self->doc == nullptr)
        return;
    self->doc->sel_all();
    self->composite_dirty = 1;
}

void CgCore::cg_core_select_invert(void) {
    if (!self->ready || self->doc == nullptr)
        return;
    self->doc->sel_invert();
    self->composite_dirty = 1;
}

void CgCore::cg_core_lasso_begin(void) {
    self->lasso_n = 0;
}

void CgCore::cg_core_lasso_add(double x, double y) {
    if (self->lasso_n >= CG_LASSO_MAX)
        return;
    self->lasso_x[self->lasso_n] = x;
    self->lasso_y[self->lasso_n] = y;
    self->lasso_n++;
}

int CgCore::cg_core_lasso_commit(void) {
    if (!self->ready || self->doc == nullptr || self->lasso_n < 3)
        return 0;
    self->doc->sel_lasso( self->lasso_x, self->lasso_y, self->lasso_n);
    self->lasso_n = 0;
    self->composite_dirty = 1;
    return self->cg_core_selection_count();
}

int CgCore::cg_core_selection_active(void) {
    return self->ready && self->doc != nullptr && self->doc->sel_ptr() != nullptr ? 1 : 0;
}

int CgCore::cg_core_selection_count(void) {
    if (!self->ready || self->doc == nullptr || self->doc->sel_ptr() == nullptr)
        return 0;
    return self->doc->sel_count();
}

CPLUS_NULLABLE const unsigned char *CgCore::cg_core_sel_ptr(void) {
    if (!self->ready || self->doc == nullptr || self->doc->sel_ptr() == nullptr)
        return nullptr;
    return self->doc->sel_ptr();
}

/* ---------------- filling / clearing ---------------- */

int CgCore::cg_core_fill_at(int x, int y) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    CgLayer *l = self->doc->active_layer();
    if (l == nullptr)
        return 0;
    int n = l->img.flood_fill( x, y, self->fg, 16, self->doc->sel_ptr());
    if (n <= 0)
        return 0;
    self->hist.commit(self->doc, "Fill");
    self->composite_dirty = 1;
    return n;
}

int CgCore::cg_core_fill_selection(void) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    CgLayer *l = self->doc->active_layer();
    if (l == nullptr)
        return 0;
    int n = l->img.fill_area( self->fg, self->doc->sel_ptr());
    if (n <= 0)
        return 0;
    self->hist.commit(self->doc, "Fill");
    self->composite_dirty = 1;
    return n;
}

int CgCore::cg_core_clear_selection(void) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    CgLayer *l = self->doc->active_layer();
    if (l == nullptr)
        return 0;
    int n = l->img.clear_area( self->doc->sel_ptr());
    if (n <= 0)
        return 0;
    self->hist.commit(self->doc, "Clear");
    self->composite_dirty = 1;
    return n;
}

/* ---------------- filters ---------------- */

static CPLUS_NULLABLE const char *cg_core_fx_label(int which) {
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

int CgCore::cg_core_apply_filter(int which, double a, double b, double c) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    if (which < CG_FX_BLUR || which > CG_FX_CONTRAST)
        return 0;
    CgLayer *l = self->doc->active_layer();
    if (l == nullptr)
        return 0;
    self->doc->fx_layer(&l->img, which, a, b, c);
    self->hist.commit(self->doc, cg_core_fx_label(which));
    self->composite_dirty = 1;
    return 1;
}

/* ---------------- geometry ---------------- */

int CgCore::cg_core_crop(int x, int y, int w, int h) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    if (self->doc->crop(x, y, w, h) != 0)
        return 0;
    self->hist.commit(self->doc, "Crop");
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_crop_to_selection(void) {
    if (!self->ready || self->doc == nullptr || self->doc->sel_ptr() == nullptr)
        return 0;
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    if (self->doc->sel_bbox(&bx0, &by0, &bx1, &by1) == 0)
        return 0;
    if (self->doc->crop(bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1) != 0)
        return 0;
    self->hist.commit(self->doc, "Crop to Selection");
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_resize(int nw, int nh) {
    if (!self->ready || self->doc == nullptr || nw <= 0 || nh <= 0 || nw > 4096 || nh > 4096)
        return 0;
    if ((size_t)nw * (size_t)nh > 16000000u)
        return 0;
    self->doc->resize(nw, nh, CG_FILTER_BILINEAR);
    self->hist.commit(self->doc, "Resize");
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_rotate90(int turns) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    self->doc->rotate((double)turns * 90.0, cg_make_color(0, 0, 0, 0));
    self->hist.commit(self->doc, "Rotate");
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_rotate_deg(double degrees) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    self->doc->rotate(degrees, cg_make_color(0, 0, 0, 0));
    self->hist.commit(self->doc, "Rotate");
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_flip(int horizontal) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    self->doc->flip(horizontal != 0 ? 1 : 0);
    self->hist.commit(self->doc, horizontal != 0 ? "Flip Horizontal" : "Flip Vertical");
    self->composite_dirty = 1;
    return 1;
}

/* ---------------- layers ---------------- */

int CgCore::cg_core_layer_count(void) {
    return self->ready && self->doc != nullptr ? self->doc->n : 0;
}

int CgCore::cg_core_active_layer(void) {
    return self->ready && self->doc != nullptr ? self->doc->active : -1;
}

int CgCore::cg_core_set_layer_active(int i) {
    if (!self->ready || self->doc == nullptr || i < 0 || i >= self->doc->n)
        return 0;
    self->doc->active = i;
    return 1;
}

int CgCore::cg_core_layer_visible(int i) {
    if (!self->ready || self->doc == nullptr || i < 0 || i >= self->doc->n)
        return 0;
    return self->doc->layers[i].visible != 0 ? 1 : 0;
}

CPLUS_NULLABLE const char *CgCore::cg_core_layer_name(int i) {
    if (!self->ready || self->doc == nullptr || i < 0 || i >= self->doc->n)
        return "";
    return self->doc->layers[i].name;
}

int CgCore::cg_core_toggle_layer(int i) {
    if (!self->ready || self->doc == nullptr || i < 0 || i >= self->doc->n)
        return 0;
    self->doc->layers[i].visible = self->doc->layers[i].visible != 0 ? 0 : 1;
    self->hist.commit(self->doc, "Toggle Visibility");
    self->composite_dirty = 1;
    return self->doc->layers[i].visible;
}

int CgCore::cg_core_add_layer(void) {
    if (!self->ready || self->doc == nullptr)
        return -1;
    int at = self->doc->add_layer(nullptr);
    if (at < 0)
        return -1;
    self->hist.commit(self->doc, "Add Layer");
    self->composite_dirty = 1;
    return at;
}

int CgCore::cg_core_duplicate_layer(void) {
    if (!self->ready || self->doc == nullptr)
        return -1;
    int at = self->doc->duplicate_layer();
    if (at < 0)
        return -1;
    self->hist.commit(self->doc, "Duplicate Layer");
    self->composite_dirty = 1;
    return at;
}

int CgCore::cg_core_delete_layer(void) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    if (self->doc->delete_layer() != 0)
        return 0;
    self->hist.commit(self->doc, "Delete Layer");
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_move_layer(int dir) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    if (self->doc->move_layer(dir >= 0 ? 1 : -1) == 0)
        return 0;
    self->hist.commit(self->doc, dir >= 0 ? "Raise Layer" : "Lower Layer");
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_merge_down(void) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    if (self->doc->merge_down() != 0)
        return 0;
    self->hist.commit(self->doc, "Merge Down");
    self->composite_dirty = 1;
    return 1;
}

/* ---------------- history ---------------- */

int CgCore::cg_core_undo(void) {
    if (!self->ready || self->hist.can_undo() == 0)
        return 0;
    CgDoc *snap = self->hist.undo();
    if (snap == nullptr)
        return 0;
    if (self->stroke_active) {
        self->stroke.drop();
        self->stroke_active = 0;
    }
    if (self->doc != nullptr)
        cg_doc_free(self->doc);
    self->doc = snap;
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_redo(void) {
    if (!self->ready || self->hist.can_redo() == 0)
        return 0;
    CgDoc *snap = self->hist.redo();
    if (snap == nullptr)
        return 0;
    if (self->doc != nullptr)
        cg_doc_free(self->doc);
    self->doc = snap;
    self->composite_dirty = 1;
    return 1;
}

int CgCore::cg_core_can_undo(void) {
    return self->ready && self->hist.can_undo() ? 1 : 0;
}

int CgCore::cg_core_can_redo(void) {
    return self->ready && self->hist.can_redo() ? 1 : 0;
}

CPLUS_NULLABLE const char *CgCore::cg_core_undo_label(void) {
    if (!self->ready)
        return "";
    return self->hist.undo_label();
}

CPLUS_NULLABLE const char *CgCore::cg_core_redo_label(void) {
    if (!self->ready)
        return "";
    return self->hist.redo_label();
}

/* ---------------- composite output ---------------- */

CPLUS_NULLABLE const unsigned char *CgCore::cg_core_fb(void) {
    if (!self->ready)
        return nullptr;
    self->cg_core_sync();
    return self->composite.px;
}

int CgCore::cg_core_w(void) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    return self->doc->w;
}

int CgCore::cg_core_h(void) {
    if (!self->ready || self->doc == nullptr)
        return 0;
    return self->doc->h;
}

unsigned CgCore::cg_core_hash(void) {
    if (!self->ready)
        return 0u;
    self->cg_core_sync();
    if (!self->composite.valid())
        return 0u;
    unsigned h = 2166136261u;
    size_t n = (size_t)self->composite.w * (size_t)self->composite.h * 4u;
    for (size_t i = 0; i < n; i++) {
        h ^= (unsigned)self->composite.px[i];
        h *= 16777619u;
    }
    return h;
}

void *CgCore::cg_core_alloc(unsigned int bytes) {
    return malloc((size_t)bytes);
}

void CgCore::cg_core_free(void *p) {
    if (p != nullptr)
        free(p);
}

/* exported C ABI facade for the WebAssembly wrapper */
int cg_core_init(void) { return g_core.cg_core_init(); }
int cg_core_reset(void) { return g_core.cg_core_reset(); }
int cg_core_load_rgba(const unsigned char *px, int w, int h) { return g_core.cg_core_load_rgba(px, w, h); }
void cg_core_set_paint(double size, int soft, int erase, int r, int g, int b, int a) { return g_core.cg_core_set_paint(size, soft, erase, r, g, b, a); }
void cg_core_set_color(int r, int g, int b, int a) { return g_core.cg_core_set_color(r, g, b, a); }
int cg_core_stroke_begin(double x, double y) { return g_core.cg_core_stroke_begin(x, y); }
void cg_core_stroke_to(double x, double y) { return g_core.cg_core_stroke_to(x, y); }
int cg_core_stroke_end(void) { return g_core.cg_core_stroke_end(); }
int cg_core_rect_select(int x0, int y0, int x1, int y1) { return g_core.cg_core_rect_select(x0, y0, x1, y1); }
void cg_core_select_none(void) { return g_core.cg_core_select_none(); }
void cg_core_select_all(void) { return g_core.cg_core_select_all(); }
void cg_core_select_invert(void) { return g_core.cg_core_select_invert(); }
void cg_core_lasso_begin(void) { return g_core.cg_core_lasso_begin(); }
void cg_core_lasso_add(double x, double y) { return g_core.cg_core_lasso_add(x, y); }
int cg_core_lasso_commit(void) { return g_core.cg_core_lasso_commit(); }
int cg_core_selection_active(void) { return g_core.cg_core_selection_active(); }
int cg_core_selection_count(void) { return g_core.cg_core_selection_count(); }
int cg_core_fill_at(int x, int y) { return g_core.cg_core_fill_at(x, y); }
int cg_core_fill_selection(void) { return g_core.cg_core_fill_selection(); }
int cg_core_clear_selection(void) { return g_core.cg_core_clear_selection(); }
int cg_core_apply_filter(int which, double a, double b, double c) { return g_core.cg_core_apply_filter(which, a, b, c); }
int cg_core_crop(int x, int y, int w, int h) { return g_core.cg_core_crop(x, y, w, h); }
int cg_core_crop_to_selection(void) { return g_core.cg_core_crop_to_selection(); }
int cg_core_resize(int nw, int nh) { return g_core.cg_core_resize(nw, nh); }
int cg_core_rotate90(int turns) { return g_core.cg_core_rotate90(turns); }
int cg_core_rotate_deg(double degrees) { return g_core.cg_core_rotate_deg(degrees); }
int cg_core_flip(int horizontal) { return g_core.cg_core_flip(horizontal); }
int cg_core_layer_count(void) { return g_core.cg_core_layer_count(); }
int cg_core_active_layer(void) { return g_core.cg_core_active_layer(); }
int cg_core_set_layer_active(int i) { return g_core.cg_core_set_layer_active(i); }
int cg_core_layer_visible(int i) { return g_core.cg_core_layer_visible(i); }
int cg_core_toggle_layer(int i) { return g_core.cg_core_toggle_layer(i); }
int cg_core_add_layer(void) { return g_core.cg_core_add_layer(); }
int cg_core_duplicate_layer(void) { return g_core.cg_core_duplicate_layer(); }
int cg_core_delete_layer(void) { return g_core.cg_core_delete_layer(); }
int cg_core_move_layer(int dir) { return g_core.cg_core_move_layer(dir); }
int cg_core_merge_down(void) { return g_core.cg_core_merge_down(); }
int cg_core_undo(void) { return g_core.cg_core_undo(); }
int cg_core_redo(void) { return g_core.cg_core_redo(); }
int cg_core_can_undo(void) { return g_core.cg_core_can_undo(); }
int cg_core_can_redo(void) { return g_core.cg_core_can_redo(); }
int cg_core_w(void) { return g_core.cg_core_w(); }
int cg_core_h(void) { return g_core.cg_core_h(); }
unsigned cg_core_hash(void) { return g_core.cg_core_hash(); }
void cg_core_free(void *p) { return g_core.cg_core_free(p); }
CPLUS_NULLABLE const unsigned char *cg_core_sel_ptr(void) { return g_core.cg_core_sel_ptr(); }
CPLUS_NULLABLE const char *cg_core_layer_name(int i) { return g_core.cg_core_layer_name(i); }
CPLUS_NULLABLE const char *cg_core_undo_label(void) { return g_core.cg_core_undo_label(); }
CPLUS_NULLABLE const char *cg_core_redo_label(void) { return g_core.cg_core_redo_label(); }
CPLUS_NULLABLE const unsigned char *cg_core_fb(void) { return g_core.cg_core_fb(); }
void *cg_core_alloc(unsigned int bytes) { return g_core.cg_core_alloc(bytes); }
