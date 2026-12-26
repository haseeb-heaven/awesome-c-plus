/*
 * cwriter.h — public API of the cwriter core: document model, importers and
 * exporters (cwd / Markdown / HTML / RTF), find & replace, undo/redo and the
 * paginated layout engine. The SDL3 window lives in cwriter_render.cp.
 */
#ifndef CWRITER_H
#define CWRITER_H

#include <stdint.h>
#include <stddef.h>
#include "cplus/cplus.h"

/* allocation helpers (cwriter_mem.cp) */
void *cw_mem_alloc(size_t n);
void *cw_mem_alloc0(size_t n);
void cw_mem_free(void *p);

#define CW_STYLE_BOLD 1
#define CW_STYLE_ITALIC 2
#define CW_STYLE_UNDERLINE 4

#define CW_KIND_PARA 0
#define CW_KIND_HEADING 1
#define CW_KIND_BULLET 2
#define CW_KIND_NUMBERED 3
#define CW_KIND_TABLE 4
#define CW_KIND_IMAGE 5

#define CW_ALIGN_LEFT 0
#define CW_ALIGN_CENTER 1
#define CW_ALIGN_RIGHT 2

#define CW_PAGE_W 794
#define CW_PAGE_H 1123
#define CW_MARGIN 72

#define CW_MAX_UNDO 200

typedef struct {
    char *text;
    unsigned char *style;
    int len;
    int cap;
} CwText;

typedef struct {
    int kind;
    int level;
    int align;
    CwText text;
    int rows;
    int cols;
    CwText *cells;
    int cells_cap;
    char *src;
    int img_width;
} CwBlock;

typedef struct {
    CwBlock *blocks;
    int nblocks;
    int cap;
    char path[1024];
    int dirty;
    char **undo;
    int nundo;
    int undo_cap;
    char **redo;
    int nredo;
    int redo_cap;
} CwDoc;

typedef struct {
    int block;
    int cell;
    int pos;
} CwPos;

typedef struct {
    int block;
    int cell;
    int pos;
    int len;
} CwMatch;

typedef struct {
    int blocks;
    int headings;
    int paragraphs;
    int bullets;
    int numbered;
    int tables;
    int images;
    int words;
    int chars;
    int pages;
} CwStats;

/* ---- text helpers ---- */
void cw_text_init(CwText *t);
void cw_text_free(CwText *t);
int cw_text_reserve(CwText *t, int need);
int cw_text_insert(CwText *t, int pos, const char *s, int n, unsigned char style);
void cw_text_delete(CwText *t, int start, int end);
int cw_text_set_flag(CwText *t, int start, int end, unsigned char flag, int on);
int cw_text_span_has_flag(const CwText *t, int start, int end, unsigned char flag);

/* ---- document ---- */
void cw_doc_init(CwDoc *d);
void cw_doc_free(CwDoc *d);
void cw_doc_clear(CwDoc *d);
CwBlock *cw_block_new(CwDoc *d, int at, int kind);
void cw_block_free(CwBlock *b);
void cw_block_clear(CwBlock *b);
CwText *cw_doc_text(CwDoc *d, int block, int cell);
int cw_block_cell_index(const CwBlock *b, int row, int col);
int cw_block_ensure_cells(CwDoc *d, int block, int rows, int cols);
int cw_block_set_cell(CwBlock *b, int row, int col, const char *text, unsigned char style);

/* ---- history ---- */
int cw_doc_snapshot(CwDoc *d);
int cw_doc_undo(CwDoc *d);
int cw_doc_redo(CwDoc *d);

/* ---- editing ---- */
int cw_doc_insert(CwDoc *d, int block, int cell, int pos, const char *s, int n, unsigned char style);
int cw_doc_delete_range(CwDoc *d, int block, int cell, int start, int end);
int cw_doc_enter(CwDoc *d, int block, int cell, int pos);
int cw_doc_backspace_block(CwDoc *d, int block);
int cw_doc_toggle_style(CwDoc *d, int block, int cell, int start, int end, int flag);
int cw_doc_set_align(CwDoc *d, int block, int align);
int cw_doc_set_kind(CwDoc *d, int block, int kind, int level);
int cw_doc_insert_table(CwDoc *d, int after, int rows, int cols);
int cw_doc_insert_image(CwDoc *d, int after, const char *src, int width);
int cw_doc_delete_selection(CwDoc *d, CwPos a, CwPos b);
int cw_pos_compare(CwPos a, CwPos b);

/* ---- serialization / import / export ---- */
char *cw_doc_to_cwd(const CwDoc *d);
int cw_doc_from_cwd(CwDoc *d, const char *json, char *err, int errsz);
char *cw_doc_to_markdown(const CwDoc *d);
char *cw_doc_to_html(const CwDoc *d);
char *cw_doc_to_rtf(const CwDoc *d);
char *cw_doc_to_text(const CwDoc *d);
int cw_doc_import_markdown(CwDoc *d, const char *src);
int cw_doc_import_html(CwDoc *d, const char *src);
int cw_doc_import_auto(CwDoc *d, const char *name, const char *src, char *err, int errsz);
int cw_doc_load_file(CwDoc *d, const char *path, char *err, int errsz);
int cw_doc_save_file(CwDoc *d, const char *path, const char *fmt, char *err, int errsz);
CPLUS_NULLABLE char *cw_read_file(const char *path, int *len_out, char *err, int errsz);
int cw_write_file(const char *path, const char *data, int len, char *err, int errsz);

/* ---- search, replace, stats ---- */
int cw_doc_find(const CwDoc *d, const char *needle, int from_block, int from_cell, int from_pos,
                CwMatch *out, int max);
int cw_doc_replace_all(CwDoc *d, const char *needle, const char *repl, int *count);
void cw_doc_stats(const CwDoc *d, CwStats *st);

/* ---- fonts & layout ---- */
void cw_fonts_init(void);
int cw_fonts_ready(void);
const char *cw_font_path(int face);
int cw_face_for_style(unsigned char style, int family);
float cw_measure(const char *s, int n, int face, int size);
float cw_measure_styled(const CwText *t, int a, int b, int family, int size);
float cw_face_ascent(int face, int size);
float cw_face_descent(int face, int size);

typedef struct {
    int block;
    int cell;
    int pos;
    int len;
    int text_off;
    int text_len;
    float x;
    float baseline;
    float w;
    int face;
    int size;
    unsigned char style;
} CwSpan;

typedef struct {
    int page;
    int block;
    int cell;
    int pos_start;
    int pos_end;
    float x;
    float y;
    float w;
    float h;
    float baseline;
    float content_x;
    int span_first;
    int span_count;
    int size;
    int family;
    int align;
    int in_table;
} CwLine;

typedef struct {
    int kind; /* 0 = rect (outline or fill), 1 = bullet dot, 2 = table cell fill */
    int page;
    float x;
    float y;
    float w;
    float h;
    int block;
    int cell;
    unsigned char r;
    unsigned char g;
    unsigned char b;
    int outline;
} CwRect;

typedef struct {
    int page;
    float x;
    float y;
    float w;
    float h;
    int block;
    char *src;
    char path[1024];
    int ok;
    int nat_w;
    int nat_h;
} CwImageBox;

typedef struct {
    const CwDoc *doc;
    int page_count;
    int page_w;
    int page_h;
    CwLine *lines;
    int nlines;
    int lines_cap;
    CwSpan *spans;
    int nspans;
    int spans_cap;
    CwRect *rects;
    int nrects;
    int rects_cap;
    CwImageBox *images;
    int nimages;
    int images_cap;
    char *scratch;
    int scratch_len;
    int scratch_cap;
} CwLayout;

int cw_layout_build(const CwDoc *d, CwLayout *L);
void cw_layout_free(CwLayout *L);
int cw_layout_line_at(const CwLayout *L, int block, int cell, int pos);
int cw_layout_caret(const CwLayout *L, CwPos pos, int *page, float *x, float *y, float *h);
int cw_layout_hit(const CwLayout *L, int page, float px, float py, CwPos *out, int *out_line);
int cw_layout_page_of_block(const CwLayout *L, int block);

/* ---- rendering ---- */
int cw_render_png(const CwDoc *d, int page /* 0 = print-preview grid of all pages */,
                  const char *out, float zoom, char *err, int errsz);
int cw_run_gui(CwDoc *d, const char *open_path, const char *shot_path);

#endif
