/*
 * theos_core.h — public API of the theos-reader C+ core: mmap-backed text
 * documents (text/Markdown/HTML/EPUB), paged line + wrap index, pagination,
 * persisted bookmarks/highlights, library/recent list, settings and search.
 * The SDL3 window lives in theos_run_gui().
 */
#ifndef THEOS_CORE_H
#define THEOS_CORE_H
#include <stdint.h>
#include <stddef.h>
#include "cplus/cplus.h"

#define THEOS_LINES_PER_PAGE 1024
#define THEOS_ARENA_PAGE 16384
#define THEOS_MAX_MATCHES 65536
#define THEOS_MAX_DOC_BYTES ((size_t)512u * 1024u * 1024u)
#define THEOS_VERSION "3.0.0"

typedef struct {
    uint32_t off;
    uint32_t len;
} TheosLine;

typedef struct TheosLinePage {
    struct TheosLinePage *next;
    uint32_t first;
    uint32_t count;
    TheosLine lines[THEOS_LINES_PER_PAGE];
} TheosLinePage;

typedef struct {
    uint32_t line;
    uint32_t title_off;
    uint32_t title_len;
    uint8_t level;
} TheosChapter;

typedef struct {
    int line;
    int color;
} TheosHighlight;

typedef struct TheosArenaPage {
    struct TheosArenaPage *next;
    uint32_t used;
    uint32_t cap;
    unsigned char *data;
} TheosArenaPage;

typedef struct {
    TheosArenaPage *head;
    TheosArenaPage *cur;
    uint32_t pages;
    uint32_t live_allocs;
} TheosArena;

typedef struct {
    const char *ptr;
    uint32_t len;
    uint32_t col;
    int style;
    int line;
    int row;
} TheosRow;

typedef struct {
    const char *data;
    size_t size;
    int fd;
    int owns_data;
    TheosLinePage *line_pages;
    TheosLinePage **page_index;
    uint32_t npages;
    uint32_t page_cap;
    uint32_t nlines;
    TheosChapter *chapters;
    uint32_t nchapters;
    uint32_t chapters_cap;
    TheosArena arena;
    TheosRow rows[256];
    int row_count;
    int match_lines[THEOS_MAX_MATCHES];
    int match_count;
    int match_index;
    uint32_t *row_cum;
    uint32_t row_cum_cap;
    int wrap_cols;
    uint32_t total_rows;
    int *bookmarks;
    int nbookmarks;
    int bookmarks_cap;
    TheosHighlight *highlights;
    int nhighlights;
    int highlights_cap;
    int cur_line;
    int cur_row_off;
    int highlight_line;
    char query[256];
    char path[1024];
    char title[256];
    char format[16];
    char doc_key[24];
    char error[256];
} Theos;

typedef struct {
    int font_scale;
    int line_spacing;
    char theme[16];
    int page_mode;
    int wrap;
    int window_x;
    int window_y;
    int window_w;
    int window_h;
    int window_maximized;
    char last_document[1024];
} TheosSettings;

/* open / close */
int theos_open(const char *path);
int theos_open_ex(const char *path, int restore_position);
void theos_close(void);
const char *theos_error(void);
const char *theos_path(void);
const char *theos_title(void);
const char *theos_format(void);
size_t theos_file_size(void);

/* navigation */
int theos_total_lines(void);
int theos_total_chapters(void);
int theos_chapter_line(int i);
void theos_chapter_info(int i, const char **title, uint32_t *len);
int theos_chapter_level(int i);
int theos_chapter_of_line(int line);

/* wrap index, rows and pagination */
int theos_set_wrap(int cols);
uint32_t theos_total_rows(void);
int theos_line_row_index(int line, int row_off);
int theos_row_to_line(int row, int *row_off);
int theos_fill_rows(int first_row, int max_rows);
const TheosRow *theos_rows(void);
int theos_row_count(void);
int theos_page_count(int rows_per_page);
int theos_page_start_row(int page, int rows_per_page);
int theos_page_of_row(int row, int rows_per_page);

/* search */
int theos_search(const char *term, int from_line, int max_results);
int theos_search_step(int delta);
int theos_match_total(void);
int theos_match_line(int i);
int theos_highlight_line(void);
void theos_clear_highlight(void);

/* bookmarks and highlights (persisted per document) */
int theos_bookmark_add(int line);
int theos_bookmark_remove(int line);
int theos_bookmark_toggle(int line);
int theos_bookmark_at(int line);
int theos_bookmark_count(void);
int theos_bookmark_at_index(int i);
int theos_bookmark_next(int line);
int theos_bookmark_prev(int line);
int theos_highlight_add(int line, int color);
int theos_highlight_remove(int line);
int theos_highlight_toggle(int line, int color);
int theos_highlight_color(int line);
int theos_highlight_count(void);
void theos_highlight_info(int i, int *line, int *color);
void theos_marks_clear(void);

/* reading position */
void theos_set_position(int line, int row_off);
int theos_position_line(void);
int theos_position_row_off(void);
double theos_position_percent(void);
int theos_goto_line(int line1);
int theos_goto_percent(double pct);
void theos_position_save(void);

/* state: settings, library, marks */
void theos_state_init(void);
const char *theos_state_dir(void);
void theos_settings_load(void);
void theos_settings_save(void);
void theos_settings_defaults(void);
void theos_settings_print(void);
CPLUS_NULLABLE const char *theos_setting_get(const char *key);
int theos_setting_set(const char *key, const char *value, char *err, size_t errcap);
int theos_library_count(void);
const char *theos_library_path(int i);
const char *theos_library_title(int i);
const char *theos_library_format(int i);
double theos_library_percent(int i);
int theos_library_exists(int i);
int theos_library_add(const char *path, char *err, size_t errcap);
int theos_library_remove(const char *path);
void theos_library_print(int recent_only, int limit);
void theos_library_reload(void);
int theos_open_library_document(int index);
int theos_import_path(const char *path, char *err, size_t errcap);

/* gui + cli */
int theos_run_gui(const char *path);

#endif
