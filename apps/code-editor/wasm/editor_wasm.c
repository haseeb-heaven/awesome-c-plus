/*
 * editor_wasm.c — WebAssembly export layer for the C+ code editor.
 *
 * The lowered source (apps/code-editor/wasm/editor_core.cp) compiles the same
 * editor_core.hp classes the native GTK4 editor uses: text buffers, undo/redo,
 * literal find/replace, language detection and the line highlighter. Every
 * export below is called by web/code-editor.js: documents live in the core,
 * the page paints the rows returned by cp_render() and sends edits back.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include CP_LOWERED_SOURCE

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return edt_init(); }

__attribute__((export_name("cp_alloc"))) void *cp_wasm_alloc(int bytes) {
    return malloc((size_t)(bytes > 0 ? bytes : 1));
}
__attribute__((export_name("cp_free"))) void cp_wasm_free(void *ptr) { free(ptr); }

/* documents */
__attribute__((export_name("cp_doc_count"))) int cp_wasm_doc_count(void) { return edt_doc_count(); }
__attribute__((export_name("cp_active"))) int cp_wasm_active(void) { return edt_active(); }
__attribute__((export_name("cp_select"))) int cp_wasm_select(int idx) { return edt_select(idx); }
__attribute__((export_name("cp_new_doc"))) int cp_wasm_new_doc(const char *name, const char *text, int len) {
    return edt_new_doc(name, text, len);
}
__attribute__((export_name("cp_close_doc"))) int cp_wasm_close_doc(int idx) { return edt_close_doc(idx); }
__attribute__((export_name("cp_doc_name"))) const char *cp_wasm_doc_name(int idx) { return edt_doc_name(idx); }
__attribute__((export_name("cp_doc_text"))) const char *cp_wasm_doc_text(int idx) { return edt_doc_text(idx); }
__attribute__((export_name("cp_doc_len"))) int cp_wasm_doc_len(int idx) { return edt_doc_len(idx); }
__attribute__((export_name("cp_doc_lang"))) const char *cp_wasm_doc_lang(int idx) { return edt_doc_lang(idx); }
__attribute__((export_name("cp_doc_lang_name"))) const char *cp_wasm_doc_lang_name(int idx) { return edt_doc_lang_name(idx); }
__attribute__((export_name("cp_line_count"))) int cp_wasm_line_count(int idx) { return edt_line_count(idx); }

/* editing */
__attribute__((export_name("cp_insert"))) int cp_wasm_insert(int idx, int offset, const char *text, int len) {
    return edt_insert(idx, offset, text, len);
}
__attribute__((export_name("cp_erase"))) int cp_wasm_erase(int idx, int offset, int len) {
    return edt_erase(idx, offset, len);
}
__attribute__((export_name("cp_replace"))) int cp_wasm_replace(int idx, int offset, int len, const char *text, int tlen) {
    return edt_replace(idx, offset, len, text, tlen);
}
__attribute__((export_name("cp_undo"))) int cp_wasm_undo(int idx) { return edt_undo(idx); }
__attribute__((export_name("cp_redo"))) int cp_wasm_redo(int idx) { return edt_redo(idx); }
__attribute__((export_name("cp_can_undo"))) int cp_wasm_can_undo(int idx) { return edt_can_undo(idx); }
__attribute__((export_name("cp_can_redo"))) int cp_wasm_can_redo(int idx) { return edt_can_redo(idx); }

/* search */
__attribute__((export_name("cp_find"))) int cp_wasm_find(int idx, const char *query, int from, int flags) {
    return edt_find(idx, query, from, flags);
}
__attribute__((export_name("cp_find_back"))) int cp_wasm_find_back(int idx, const char *query, int before, int flags) {
    return edt_find_back(idx, query, before, flags);
}
__attribute__((export_name("cp_count"))) int cp_wasm_count(int idx, const char *query, int flags) {
    return edt_count(idx, query, flags);
}
__attribute__((export_name("cp_index_of"))) int cp_wasm_index_of(int idx, const char *query, int offset, int flags) {
    return edt_index_of(idx, query, offset, flags);
}
__attribute__((export_name("cp_replace_all"))) int cp_wasm_replace_all(int idx, const char *query, const char *repl, int flags) {
    return edt_replace_all(idx, query, repl, flags);
}

/* line/column mapping */
__attribute__((export_name("cp_line_of"))) int cp_wasm_line_of(int idx, int offset) { return edt_line_of(idx, offset); }
__attribute__((export_name("cp_col_of"))) int cp_wasm_col_of(int idx, int offset) { return edt_col_of(idx, offset); }
__attribute__((export_name("cp_offset_at"))) int cp_wasm_offset_at(int idx, int line, int col) {
    return edt_offset_at(idx, line, col);
}

/* rendering */
__attribute__((export_name("cp_render"))) int cp_wasm_render(int idx, int first_line, int rows, int cols,
                                                             char *out_text, unsigned char *out_styles) {
    return edt_render(idx, first_line, rows, cols, out_text, out_styles);
}
