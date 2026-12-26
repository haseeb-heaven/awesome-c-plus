/*
 * cgimp_wasm — WebAssembly canvas wrapper for the cgimp image editor.
 *
 * The lowered source is apps/cgimp/wasm/cgimp_core.cp, which includes the same
 * cgimp_doc.hp editor core (image, filters, selection, ops, layers, history)
 * that drives the native SDL3 editor and CLI. Every export below is called by
 * web/cgimp.js; pixels travel as RGBA8888 buffers.
 */
#include <stdint.h>
#include <string.h>

#include CP_LOWERED_SOURCE

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return cg_core_init(); }
__attribute__((export_name("cp_reset"))) int cp_wasm_reset(void) { return cg_core_reset(); }

__attribute__((export_name("cp_load_rgba"))) int cp_wasm_load_rgba(const uint8_t *px, int w, int h) {
    return cg_core_load_rgba(px, w, h);
}

__attribute__((export_name("cp_alloc"))) void *cp_wasm_alloc(unsigned int bytes) { return cg_core_alloc(bytes); }
__attribute__((export_name("cp_free"))) void cp_wasm_free(void *p) { cg_core_free(p); }

__attribute__((export_name("cp_set_paint"))) void cp_wasm_set_paint(double size, int soft, int erase, int r, int g, int b, int a) {
    cg_core_set_paint(size, soft, erase, r, g, b, a);
}
__attribute__((export_name("cp_set_color"))) void cp_wasm_set_color(int r, int g, int b, int a) {
    cg_core_set_color(r, g, b, a);
}

__attribute__((export_name("cp_begin_stroke"))) int cp_wasm_begin_stroke(double x, double y) {
    return cg_core_stroke_begin(x, y);
}
__attribute__((export_name("cp_stroke_to"))) void cp_wasm_stroke_to(double x, double y) {
    cg_core_stroke_to(x, y);
}
__attribute__((export_name("cp_end_stroke"))) int cp_wasm_end_stroke(void) { return cg_core_stroke_end(); }

__attribute__((export_name("cp_rect_select"))) int cp_wasm_rect_select(int x0, int y0, int x1, int y1) {
    return cg_core_rect_select(x0, y0, x1, y1);
}
__attribute__((export_name("cp_select_none"))) void cp_wasm_select_none(void) { cg_core_select_none(); }
__attribute__((export_name("cp_select_all"))) void cp_wasm_select_all(void) { cg_core_select_all(); }
__attribute__((export_name("cp_select_invert"))) void cp_wasm_select_invert(void) { cg_core_select_invert(); }

__attribute__((export_name("cp_lasso_begin"))) void cp_wasm_lasso_begin(void) { cg_core_lasso_begin(); }
__attribute__((export_name("cp_lasso_add"))) void cp_wasm_lasso_add(double x, double y) { cg_core_lasso_add(x, y); }
__attribute__((export_name("cp_lasso_commit"))) int cp_wasm_lasso_commit(void) { return cg_core_lasso_commit(); }

__attribute__((export_name("cp_selection_active"))) int cp_wasm_selection_active(void) { return cg_core_selection_active(); }
__attribute__((export_name("cp_selection_count"))) int cp_wasm_selection_count(void) { return cg_core_selection_count(); }
__attribute__((export_name("cp_sel_ptr"))) const uint8_t *cp_wasm_sel_ptr(void) { return cg_core_sel_ptr(); }

__attribute__((export_name("cp_fill_at"))) int cp_wasm_fill_at(int x, int y) { return cg_core_fill_at(x, y); }
__attribute__((export_name("cp_fill_selection"))) int cp_wasm_fill_selection(void) { return cg_core_fill_selection(); }
__attribute__((export_name("cp_clear_selection"))) int cp_wasm_clear_selection(void) { return cg_core_clear_selection(); }

__attribute__((export_name("cp_apply_filter"))) int cp_wasm_apply_filter(int which, double a, double b, double c) {
    return cg_core_apply_filter(which, a, b, c);
}

__attribute__((export_name("cp_crop"))) int cp_wasm_crop(int x, int y, int w, int h) { return cg_core_crop(x, y, w, h); }
__attribute__((export_name("cp_crop_to_selection"))) int cp_wasm_crop_to_selection(void) { return cg_core_crop_to_selection(); }
__attribute__((export_name("cp_resize"))) int cp_wasm_resize(int w, int h) { return cg_core_resize(w, h); }
__attribute__((export_name("cp_rotate90"))) int cp_wasm_rotate90(int turns) { return cg_core_rotate90(turns); }
__attribute__((export_name("cp_rotate_deg"))) int cp_wasm_rotate_deg(double deg) { return cg_core_rotate_deg(deg); }
__attribute__((export_name("cp_flip"))) int cp_wasm_flip(int horizontal) { return cg_core_flip(horizontal); }

__attribute__((export_name("cp_layer_count"))) int cp_wasm_layer_count(void) { return cg_core_layer_count(); }
__attribute__((export_name("cp_active_layer"))) int cp_wasm_active_layer(void) { return cg_core_active_layer(); }
__attribute__((export_name("cp_set_layer_active"))) int cp_wasm_set_layer_active(int i) { return cg_core_set_layer_active(i); }
__attribute__((export_name("cp_layer_visible"))) int cp_wasm_layer_visible(int i) { return cg_core_layer_visible(i); }
__attribute__((export_name("cp_layer_name"))) const char *cp_wasm_layer_name(int i) { return cg_core_layer_name(i); }
__attribute__((export_name("cp_toggle_layer"))) int cp_wasm_toggle_layer(int i) { return cg_core_toggle_layer(i); }
__attribute__((export_name("cp_add_layer"))) int cp_wasm_add_layer(void) { return cg_core_add_layer(); }
__attribute__((export_name("cp_duplicate_layer"))) int cp_wasm_duplicate_layer(void) { return cg_core_duplicate_layer(); }
__attribute__((export_name("cp_delete_layer"))) int cp_wasm_delete_layer(void) { return cg_core_delete_layer(); }
__attribute__((export_name("cp_move_layer"))) int cp_wasm_move_layer(int dir) { return cg_core_move_layer(dir); }
__attribute__((export_name("cp_merge_down"))) int cp_wasm_merge_down(void) { return cg_core_merge_down(); }

__attribute__((export_name("cp_undo"))) int cp_wasm_undo(void) { return cg_core_undo(); }
__attribute__((export_name("cp_redo"))) int cp_wasm_redo(void) { return cg_core_redo(); }
__attribute__((export_name("cp_can_undo"))) int cp_wasm_can_undo(void) { return cg_core_can_undo(); }
__attribute__((export_name("cp_can_redo"))) int cp_wasm_can_redo(void) { return cg_core_can_redo(); }
__attribute__((export_name("cp_undo_label"))) const char *cp_wasm_undo_label(void) { return cg_core_undo_label(); }
__attribute__((export_name("cp_redo_label"))) const char *cp_wasm_redo_label(void) { return cg_core_redo_label(); }

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return cg_core_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return cg_core_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return cg_core_h(); }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return cg_core_hash(); }
