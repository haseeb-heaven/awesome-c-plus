/*
 * theos_core.h — public C API of the theos-reader Modern C+ core: mmap-backed
 * text documents (text/Markdown/HTML/EPUB), paged line + wrap index,
 * pagination, persisted bookmarks/highlights, library/recent list, settings
 * and search.  The state lives in C+ classes (Document, Settings, Library,
 * Reader, ReaderUi) inside theos_core.cp; the functions below are the thin
 * C shims over them.  The SDL3 window lives in theos_run_gui().
 */
#ifndef THEOS_CORE_H
#define THEOS_CORE_H
#include <stdint.h>
#include <stddef.h>
#include "cplus/cplus.h"

#define THEOS_MAX_MATCHES 65536
#define THEOS_MAX_DOC_BYTES ((size_t)512u * 1024u * 1024u)
#define THEOS_VERSION "3.0.0"

/* One laid-out row of the visible page (borrowed pointer into the document). */
typedef struct {
    const char *ptr;
    uint32_t len;
    uint32_t col;
    int style;
    int line;
    int row;
} TheosRow;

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
