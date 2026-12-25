/*
 * theos_core.h — public API of the theos-reader C+ core: an mmap-backed text
 * index with paged line metadata, arena-laid row descriptors and search.
 * The SDL3 window lives in theos_run_gui().
 */
#ifndef THEOS_CORE_H
#define THEOS_CORE_H
#include <stdint.h>
#include <stddef.h>
#include "cplus/cplus.h"

#define THEOS_LINES_PER_PAGE 1024
#define THEOS_ARENA_PAGE 16384
#define THEOS_MAX_MATCHES 4096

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
} TheosChapter;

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
    int style;
    int line;
} TheosRow;

typedef struct {
    const char *data;
    size_t size;
    int fd;
    TheosLinePage *line_pages;
    uint32_t nlines;
    TheosChapter *chapters;
    uint32_t nchapters;
    uint32_t chapters_cap;
    TheosArena arena;
    TheosRow rows[256];
    int row_count;
    int match_lines[THEOS_MAX_MATCHES];
    int match_count;
    char path[512];
    char chapter_buf[256];
} Theos;

int theos_open(const char *path);
int theos_total_lines(void);
int theos_total_chapters(void);
int theos_chapter_line(int i);
void theos_chapter_info(int i, const char **title, uint32_t *len);
int theos_chapter_of_line(int line);
const char *theos_path(void);
size_t theos_file_size(void);
int theos_fill_rows(int first_line, int max_rows);
const TheosRow *theos_rows(void);
int theos_row_line(int i);
int theos_row_len(int i);
const char *theos_row_ptr(int i);
int theos_row_style(int i);
int theos_search(const char *term, int from_line, int max_results);
int theos_match_total(void);
int theos_match_line(int i);
int theos_highlight_line(void);
void theos_clear_highlight(void);
int theos_run_gui(const char *path);

#endif
