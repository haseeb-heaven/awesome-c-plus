/* theos-reader - fast reader
 * Memory-mapped text index + arena-backed line layout for fast scrolling,
 * chapter navigation and search.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <strings.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include "cplus/cplus.h"

#include "theos_core.h"
#include "stdlib/gfx_sdl3.hp"
#include "stdlib/input.hp"

static Theos g_theos;
static int g_theos_open = 0;
static int g_highlight_line = -1;
static char g_query[256];

/* ---------- arena ---------- */

static CPLUS_NULLABLE void *theos_arena_alloc(TheosArena *a, size_t n) {
    if (n == 0) n = 1;
    size_t need = (n + 7u) & ~(size_t)7u;
    if (a->cur == NULL || (size_t)a->cur->used + need > (size_t)a->cur->cap) {
        uint32_t cap = THEOS_ARENA_PAGE;
        if (need > (size_t)cap) cap = (uint32_t)need;
        TheosArenaPage *p = (TheosArenaPage *)malloc(sizeof(TheosArenaPage));
        if (p == NULL) return NULL;
        p->data = (unsigned char *)malloc(cap);
        if (p->data == NULL) {
            free(p);
            return NULL;
        }
        p->next = NULL;
        p->used = 0;
        p->cap = cap;
        if (a->cur != NULL) a->cur->next = p;
        else a->head = p;
        a->cur = p;
        a->pages++;
    }
    unsigned char *ptr = a->cur->data + a->cur->used;
    a->cur->used += (uint32_t)need;
    a->live_allocs++;
    return ptr;
}

static void theos_arena_reset(TheosArena *a) {
    TheosArenaPage *p = a->head;
    while (p != NULL) {
        p->used = 0;
        p = p->next;
    }
    a->cur = a->head;
    a->live_allocs = 0;
}

static void theos_arena_free(TheosArena *a) {
    TheosArenaPage *p = a->head;
    while (p != NULL) {
        TheosArenaPage *next = p->next;
        free(p->data);
        free(p);
        p = next;
    }
    a->head = NULL;
    a->cur = NULL;
    a->pages = 0;
    a->live_allocs = 0;
}

/* ---------- paged line index ---------- */

static void theos_lines_free(Theos *t) {
    TheosLinePage *p = t->line_pages;
    while (p != NULL) {
        TheosLinePage *next = p->next;
        free(p);
        p = next;
    }
    t->line_pages = NULL;
    t->nlines = 0;
}

static CPLUS_NULLABLE TheosLine *theos_line_at(const Theos *t, uint32_t i) {
    uint32_t page_idx = i / THEOS_LINES_PER_PAGE;
    uint32_t within = i % THEOS_LINES_PER_PAGE;
    TheosLinePage *p = t->line_pages;
    while (p != NULL && p->first != page_idx * THEOS_LINES_PER_PAGE) p = p->next;
    if (p == NULL) return NULL;
    return &p->lines[within];
}

static int theos_lines_push(Theos *t, uint32_t off, uint32_t len) {
    uint32_t idx = t->nlines;
    uint32_t page_idx = idx / THEOS_LINES_PER_PAGE;
    TheosLinePage *p = t->line_pages;
    while (p != NULL && p->next != NULL) p = p->next;
    if (p == NULL || p->count == THEOS_LINES_PER_PAGE) {
        TheosLinePage *np = (TheosLinePage *)calloc(1, sizeof(TheosLinePage));
        if (np == NULL) return 0;
        np->first = page_idx * THEOS_LINES_PER_PAGE;
        np->count = 0;
        if (p != NULL) p->next = np;
        else t->line_pages = np;
        p = np;
    }
    p->lines[p->count].off = off;
    p->lines[p->count].len = len;
    p->count++;
    t->nlines++;
    return 1;
}

/* ---------- chapters ---------- */

static uint32_t theos_trim_len(const char *s, uint32_t len) {
    const char *p = s;
    while (len > 0 && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
    return len;
}

static void theos_add_chapter(Theos *t, uint32_t line, uint32_t off, uint32_t len) {
    if (t->nchapters == t->chapters_cap) {
        uint32_t nc = t->chapters_cap == 0 ? 64 : t->chapters_cap * 2;
        TheosChapter *arr = (TheosChapter *)malloc(sizeof(TheosChapter) * nc);
        if (arr == NULL) return;
        for (uint32_t i = 0; i < t->nchapters; i++) arr[i] = t->chapters[i];
        if (t->chapters != NULL) free(t->chapters);
        t->chapters = arr;
        t->chapters_cap = nc;
    }
    t->chapters[t->nchapters].line = line;
    t->chapters[t->nchapters].title_off = off;
    t->chapters[t->nchapters].title_len = len;
    t->nchapters++;
}

static int theos_is_heading(const char *line, uint32_t len, uint32_t *prefix_len) {
    const char *l = line;
    if (len >= 2 && l[0] == '#') {
        uint32_t n = 0;
        while (n < len && l[n] == '#') n++;
        if (n >= 1 && n <= 2 && n < len && l[n] == ' ') {
            *prefix_len = n + 1;
            return 1;
        }
    }
    if (len >= 9 && strncasecmp(l, "Chapter ", 8) == 0 && l[8] >= '0' && l[8] <= '9') {
        *prefix_len = 0;
        return 1;
    }
    return 0;
}

static int theos_build_index(Theos *t) {
    const char *data = t->data;
    size_t size = t->size;
    size_t line_start = 0;
    uint32_t line_no = 0;
    for (size_t i = 0; i <= size; i++) {
        if (i == size || data[i] == '\n') {
            uint32_t len = (uint32_t)(i - line_start);
            uint32_t trim = theos_trim_len(data + line_start, len);
            if (!theos_lines_push(t, (uint32_t)line_start, len)) return 0;
            uint32_t prefix_len = 0;
            if (trim > 0 && theos_is_heading(data + line_start, trim, &prefix_len)) {
                uint32_t tlen = trim - prefix_len;
                while (tlen > 0 && data[line_start + prefix_len] == ' ') {
                    prefix_len++;
                    tlen--;
                }
                theos_add_chapter(t, line_no, (uint32_t)(line_start + prefix_len), tlen);
            }
            line_no++;
            line_start = i + 1;
        }
    }
    if (size > 0 && data[size - 1] == '\n' && t->nlines > 0) {
        /* file ended with newline: drop the trailing empty line */
        t->nlines--;
        TheosLinePage *lp = t->line_pages;
        while (lp != NULL && lp->next != NULL) lp = lp->next;
        if (lp != NULL && lp->count > 0) lp->count--;
    }
    return 1;
}

/* ---------- open / close ---------- */

int theos_open(const char *path) {
    if (g_theos_open) {
        if (g_theos.data != NULL && g_theos.data != MAP_FAILED) munmap((void *)g_theos.data, g_theos.size);
        if (g_theos.fd >= 0) close(g_theos.fd);
        theos_lines_free(&g_theos);
        free(g_theos.chapters);
        theos_arena_free(&g_theos.arena);
        memset(&g_theos, 0, sizeof(g_theos));
        g_theos.fd = -1;
        g_theos_open = 0;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) {
        close(fd);
        return 0;
    }
    void *map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) {
        close(fd);
        return 0;
    }
    memset(&g_theos, 0, sizeof(g_theos));
    g_theos.fd = fd;
    g_theos.data = (const char *)map;
    g_theos.size = (size_t)st.st_size;
    snprintf(g_theos.path, sizeof(g_theos.path), "%s", path);
    if (!theos_build_index(&g_theos)) {
        munmap(map, g_theos.size);
        close(fd);
        memset(&g_theos, 0, sizeof(g_theos));
        g_theos.fd = -1;
        return 0;
    }
    g_highlight_line = -1;
    g_theos_open = 1;
    return 1;
}

static void theos_close(void) {
    if (!g_theos_open) return;
    if (g_theos.data != NULL) munmap((void *)g_theos.data, g_theos.size);
    if (g_theos.fd >= 0) close(g_theos.fd);
    theos_lines_free(&g_theos);
    free(g_theos.chapters);
    theos_arena_free(&g_theos.arena);
    memset(&g_theos, 0, sizeof(g_theos));
    g_theos.fd = -1;
    g_theos_open = 0;
}

/* ---------- layout ---------- */

/* Layout rows for lines [first_line, first_line+max_rows) into the arena.
 * Each frame resets the arena and allocates row descriptors from it. */
static int theos_layout(const Theos *t, TheosArena *arena, int first_line, int max_rows, TheosRow *out) {
    if (first_line < 0) first_line = 0;
    if (max_rows > 256) max_rows = 256;
    TheosRow *dst = out;
    int n = 0;
    for (int i = 0; i < max_rows && (uint32_t)(first_line + i) < t->nlines; i++) {
        uint32_t li = (uint32_t)(first_line + i);
        TheosLine *ln = theos_line_at(t, li);
        if (ln == NULL) break;
        TheosRow *r = (TheosRow *)theos_arena_alloc(arena, sizeof(TheosRow));
        if (r == NULL) break;
        uint32_t len = theos_trim_len(t->data + ln->off, ln->len);
        r->ptr = t->data + ln->off;
        r->len = len;
        r->line = (int)li;
        uint32_t prefix = 0;
        if (len > 0 && r->ptr[0] == '#') r->style = 2;
        else if (len > 0 && theos_is_heading(r->ptr, len, &prefix)) r->style = 2;
        else if (len == 0) r->style = 1;
        else if (g_highlight_line == (int)li) r->style = 3;
        else r->style = 0;
        dst[n] = *r;
        n++;
    }
    return n;
}

/* ---------- search ---------- */

static int theos_line_of_offset(const Theos *t, size_t off) {
    uint32_t lo = 0;
    uint32_t hi = t->nlines;
    while (lo + 1 < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        TheosLine *ln = theos_line_at(t, mid);
        if (ln != NULL && ln->off <= off) lo = mid;
        else hi = mid;
    }
    return (int)lo;
}

static int theos_search_all(Theos *t, CPLUS_NULLABLE const char *term, int *out, int max_out) {
    const char *q = term;
    int n = 0;
    if (q == NULL || q[0] == '\0') return 0;
    int *dst = out;
    size_t tl = strlen(q);
    snprintf(g_query, sizeof(g_query), "%s", q);
    int last_line = -1;
    for (size_t i = 0; i + tl <= t->size; i++) {
        if (tolower((unsigned char)t->data[i]) != tolower((unsigned char)q[0])) continue;
        if (strncasecmp(t->data + i, q, tl) != 0) continue;
        int ln = theos_line_of_offset(t, i);
        if (ln != last_line) {
            if (n < max_out) dst[n] = ln;
            n++;
            last_line = ln;
            if (n >= THEOS_MAX_MATCHES) break;
        }
    }
    return n;
}

/* ---------- GUI bridge ---------- */

int theos_total_lines(void) {
    return (int)g_theos.nlines;
}

int theos_total_chapters(void) {
    return (int)g_theos.nchapters;
}

int theos_chapter_line(int i) {
    if (i < 0 || (uint32_t)i >= g_theos.nchapters) return 0;
    return (int)g_theos.chapters[i].line;
}

void theos_chapter_info(int i, const char **title, uint32_t *len) {
    if (i < 0 || (uint32_t)i >= g_theos.nchapters) {
        if (title != NULL) *title = "";
        if (len != NULL) *len = 0;
        return;
    }
    if (title != NULL) *title = g_theos.data + g_theos.chapters[i].title_off;
    if (len != NULL) *len = g_theos.chapters[i].title_len;
}

int theos_chapter_of_line(int line) {
    int found = 0;
    for (uint32_t i = 0; i < g_theos.nchapters; i++) {
        if ((int)g_theos.chapters[i].line <= line) found = (int)i;
        else break;
    }
    return found;
}

const char *theos_path(void) {
    return g_theos.path;
}

size_t theos_file_size(void) {
    return g_theos.size;
}

int theos_fill_rows(int first_line, int max_rows) {
    theos_arena_reset(&g_theos.arena);
    g_theos.row_count = theos_layout(&g_theos, &g_theos.arena, first_line, max_rows, g_theos.rows);
    return g_theos.row_count;
}

const TheosRow *theos_rows(void) {
    return g_theos.rows;
}

int theos_row_line(int i) {
    if (i < 0 || i >= g_theos.row_count) return -1;
    return g_theos.rows[i].line;
}

int theos_row_len(int i) {
    if (i < 0 || i >= g_theos.row_count) return 0;
    return (int)g_theos.rows[i].len;
}

const char *theos_row_ptr(int i) {
    if (i < 0 || i >= g_theos.row_count) return "";
    return g_theos.rows[i].ptr;
}

int theos_row_style(int i) {
    if (i < 0 || i >= g_theos.row_count) return 0;
    return g_theos.rows[i].style;
}

int theos_search(const char *term, int from_line, int max_results) {
    int total = theos_search_all(&g_theos, term, g_theos.match_lines, THEOS_MAX_MATCHES);
    g_theos.match_count = total < THEOS_MAX_MATCHES ? total : THEOS_MAX_MATCHES;
    if (total == 0) {
        g_highlight_line = -1;
        return 0;
    }
    int pick = 0;
    if (from_line >= 0) {
        for (int i = 0; i < g_theos.match_count; i++) {
            if (g_theos.match_lines[i] > from_line) {
                pick = i;
                break;
            }
        }
    }
    g_highlight_line = g_theos.match_lines[pick];
    return total;
}

int theos_match_total(void) {
    return g_theos.match_count;
}

int theos_match_line(int i) {
    if (i < 0 || i >= g_theos.match_count) return -1;
    return g_theos.match_lines[i];
}

int theos_highlight_line(void) {
    return g_highlight_line;
}

void theos_clear_highlight(void) {
    g_highlight_line = -1;
}

/* ---------- bench ---------- */

static int theos_cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    if (da < db) return -1;
    if (da > db) return 1;
    return 0;
}

static int theos_bench_scroll(int frames) {
    if (!g_theos_open) {
        fprintf(stderr, "theos: no file loaded\n");
        return 1;
    }
    if (frames < 1000) frames = 1000;
    const int batch = 100;
    int nsamples = frames / batch;
    double *samples = (double *)malloc(sizeof(double) * (size_t)nsamples);
    if (samples == NULL) return 1;
    TheosRow rows[64];
    int viewport_rows = 42;
    uint32_t span = g_theos.nlines > (uint32_t)(viewport_rows + 1) ? g_theos.nlines - (uint32_t)(viewport_rows + 1) : 1;
    struct timespec t0;
    struct timespec t1;
    int rows_total = 0;
    int junk = 0;
    int first = 0;
    for (int s = 0; s < nsamples; s++) {
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int b = 0; b < batch; b++) {
            theos_arena_reset(&g_theos.arena);
            int n = theos_layout(&g_theos, &g_theos.arena, first, viewport_rows, rows);
            for (int r = 0; r < n; r++) {
                rows_total++;
                junk += (int)rows[r].len + rows[r].style;
            }
            first += 37;
            while (first >= (int)span) first -= (int)span;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double us = (double)(t1.tv_sec - t0.tv_sec) * 1e6 + (double)(t1.tv_nsec - t0.tv_nsec) / 1000.0;
        samples[s] = us / (double)batch;
    }
    double sum = 0;
    for (int i = 0; i < nsamples; i++) sum += samples[i];
    double avg = sum / (double)nsamples;
    qsort(samples, (size_t)nsamples, sizeof(double), theos_cmp_double);
    double p50 = samples[nsamples / 2];
    double p95 = samples[(int)(nsamples * 0.95)];
    double mx = samples[nsamples - 1];
    int total_frames = nsamples * batch;
    printf("frames=%d rows_per_frame=%d avg_us=%.3f p50_us=%.3f p95_us=%.3f max_us=%.3f rows_per_sec=%.1f\n",
           total_frames, viewport_rows, avg, p50, p95, mx, (double)rows_total / (sum * batch) * 1e6);
    free(samples);
    return 0 + (junk & 0);
}

static int theos_selftest(const char *path) {
    int pass = 0;
    int total = 0;
    int ok = theos_open(path);
    total++;
    if (ok && g_theos.nlines > 0 && g_theos.size > 0 && g_theos.data != NULL) pass++;
    else printf("FAIL: open %s\n", path);
    total++;
    if (g_theos.nchapters >= 3) pass++;
    else printf("FAIL: chapters=%u\n", g_theos.nchapters);
    total++;
    static const char *needle = "fuzzy";
    int found = theos_search_all(&g_theos, needle, g_theos.match_lines, THEOS_MAX_MATCHES);
    if (found > 0) pass++;
    else printf("FAIL: search '%s' returned 0\n", needle);
    total++;
    TheosRow rows[64];
    theos_arena_reset(&g_theos.arena);
    int n = theos_layout(&g_theos, &g_theos.arena, 0, 20, rows);
    if (n == 20 && rows[0].line == 0 && rows[0].ptr >= g_theos.data && rows[0].ptr < g_theos.data + g_theos.size) pass++;
    else printf("FAIL: layout n=%d\n", n);
    total++;
    /* every line's byte range must be inside the mmap and increasing */
    int mono = 1;
    uint32_t prev = 0;
    for (uint32_t i = 0; i < g_theos.nlines; i++) {
        TheosLine *ln = theos_line_at(&g_theos, i);
        if (ln == NULL || ln->off < prev || (size_t)ln->off + ln->len > g_theos.size) {
            mono = 0;
            break;
        }
        prev = ln->off;
    }
    if (mono) pass++;
    else printf("FAIL: line index not monotonic\n");
    total++;
    /* crossing a page boundary of the paged line index */
    if (g_theos.nlines > THEOS_LINES_PER_PAGE + 10) {
        TheosLine *a = theos_line_at(&g_theos, THEOS_LINES_PER_PAGE - 1);
        TheosLine *b = theos_line_at(&g_theos, THEOS_LINES_PER_PAGE);
        if (a != NULL && b != NULL && a->off < b->off) pass++;
        else printf("FAIL: page boundary lookup\n");
    } else {
        pass++;
    }
    total++;
    theos_fill_rows(0, 30);
    uint32_t pages_before = g_theos.arena.pages;
    theos_fill_rows(0, 30);
    int after = g_theos.arena.live_allocs;
    uint32_t pages_after = g_theos.arena.pages;
    if (after == 30 && pages_before == pages_after) pass++;
    else printf("FAIL: arena reuse live=%d pages_before=%u pages_after=%u\n", after, pages_before, pages_after);
    theos_close();
    printf("theos-reader selftest: %d/%d checks\n", pass, total);
    if (pass == total) {
        printf("SELFTEST PASS %d/%d\n", pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d\n", pass, total);
    return 1;
}


int theos_run_gui(const char *path) {
    (void)path;
    cplus_gfx_window g = {0};
    if (!cplus_gfx_open(&g, "theos-reader", 940, 640)) return 1;
    int first = 0;
    int line_h = 15;
    int rows = 36;
    int running = 1;
    int search_mode = 0;
    char query[128];
    query[0] = '\0';
    int bookmarks[64];
    int nbookmarks = 0;
    int toc_open = 0;
    int toc_sel = 0;
    for (int frame = 0; running; frame++) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                const char *t = ev.text.text;
                if (search_mode && t != NULL) {
                    size_t l = strlen(query);
                    size_t tl = strlen(t);
                    if (l + tl < sizeof(query) - 1) strcat(query, t);
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                if (search_mode) {
                    if (key == SDLK_ESCAPE) {
                        search_mode = 0;
                        query[0] = '\0';
                        theos_clear_highlight();
                    } else if (key == SDLK_BACKSPACE) {
                        size_t l = strlen(query);
                        if (l > 0) query[l - 1] = '\0';
                    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                        if (query[0] != '\0') {
                            int total = theos_search(query, first + rows - 1, 64);
                            int hl = theos_highlight_line();
                            if (total > 0 && hl >= 0) first = hl > 3 ? hl - 3 : 0;
                        }
                        search_mode = 0;
                    }
                    continue;
                }
                if (toc_open) {
                    int nc = theos_total_chapters();
                    if (key == SDLK_ESCAPE || key == SDLK_T) toc_open = 0;
                    else if (key == SDLK_DOWN) { if (toc_sel + 1 < nc) toc_sel++; }
                    else if (key == SDLK_UP) { if (toc_sel > 0) toc_sel--; }
                    else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                        first = theos_chapter_line(toc_sel);
                        toc_open = 0;
                    }
                    continue;
                }
                if (key == SDLK_ESCAPE) running = 0;
                else if (key == SDLK_PAGEDOWN || key == SDLK_SPACE) first += rows - 2;
                else if (key == SDLK_PAGEUP) { first -= rows - 2; if (first < 0) first = 0; }
                else if (key == SDLK_DOWN || key == SDLK_J) first++;
                else if (key == SDLK_UP || key == SDLK_K) { if (first > 0) first--; }
                else if (key == SDLK_HOME || key == SDLK_G) first = 0;
                else if (key == SDLK_END || key == SDLK_G) { int tot = theos_total_lines(); if (tot > rows) first = tot - rows; }
                else if (key == SDLK_N) {
                    int cur = theos_chapter_of_line(first);
                    int nc = theos_total_chapters();
                    if (nc > 0) {
                        int target = cur + 1 < nc ? cur + 1 : cur;
                        if (first != theos_chapter_line(target) || cur + 1 < nc) first = theos_chapter_line(target);
                    }
                } else if (key == SDLK_P) {
                    int cur = theos_chapter_of_line(first);
                    /* if the chapter already starts at `first`, go to the previous one */
                    if (theos_chapter_line(cur) == first && cur > 0) cur--;
                    if (cur >= 0) first = theos_chapter_line(cur);
                } else if (key == SDLK_T) {
                    toc_open = 1;
                    toc_sel = theos_chapter_of_line(first);
                } else if (key == SDLK_SLASH) {
                    search_mode = 1;
                    query[0] = '\0';
                } else if (key == SDLK_M) {
                    /* next search match after the top visible line */
                    int hl = theos_highlight_line();
                    if (query[0] != '\0') {
                        theos_search(query, hl >= 0 ? hl : first, 64);
                        hl = theos_highlight_line();
                        if (hl >= 0) first = hl > 3 ? hl - 3 : 0;
                    }
                } else if (key == SDLK_LEFTBRACKET || key == SDLK_RIGHTBRACKET) {
                    /* [ / ] jump between bookmarks */
                    if (nbookmarks > 0) {
                        int dir = (key == SDLK_RIGHTBRACKET) ? 1 : -1;
                        int pick = bookmarks[0];
                        for (int bi = 0; bi < nbookmarks; bi++) {
                            if (dir > 0 && bookmarks[bi] > first) { pick = bookmarks[bi]; break; }
                            if (dir < 0 && bookmarks[bi] < first) pick = bookmarks[bi];
                        }
                        first = pick;
                    }
                } else if (key == SDLK_B) {
                    int idx = -1;
                    for (int bi = 0; bi < nbookmarks; bi++) {
                        if (bookmarks[bi] == first) { idx = bi; break; }
                    }
                    if (idx >= 0) {
                        for (int bi = idx; bi + 1 < nbookmarks; bi++) bookmarks[bi] = bookmarks[bi + 1];
                        nbookmarks--;
                    } else if (nbookmarks < 64) {
                        bookmarks[nbookmarks++] = first;
                    }
                } else if (key == SDLK_EQUALS || key == SDLK_PLUS) {
                    if (line_h < 24) line_h += 1;
                } else if (key == SDLK_MINUS) {
                    if (line_h > 12) line_h -= 1;
                }
                rows = (640 - 74) / line_h;
                if (rows < 4) rows = 4;
            }
        }
        int total = theos_total_lines();
        if (total < rows) first = 0;
        if (first > total - rows && total > rows) first = total - rows;
        int n = theos_fill_rows(first, rows);
        cplus_gfx_clear(&g, 246, 244, 238);
        cplus_gfx_rect(&g, 0, 0, 940, 40, 34, 38, 48);
        cplus_gfx_color(&g, 232, 234, 240);
        char line[320];
        int pct = total > 0 ? (int)((long long)(first + rows) * 100 / total) : 100;
        if (pct > 100) pct = 100;
        snprintf(line, sizeof(line), "theos-reader  %s  %d / %d lines  %d%%  bookmarks:%d", theos_path(), first + 1, total, pct, nbookmarks);
        cplus_gfx_text(&g, 12, 10, line);
        if (search_mode) {
            snprintf(line, sizeof(line), "/%s", query);
            cplus_gfx_color(&g, 30, 90, 170);
            cplus_gfx_text(&g, 12, 26, line);
        } else if (query[0] != '\0') {
            snprintf(line, sizeof(line), "find: %s  (m next, / new)", query);
            cplus_gfx_color(&g, 120, 130, 150);
            cplus_gfx_text(&g, 12, 26, line);
        }
        int hl = theos_highlight_line();
        cplus_gfx_color(&g, 26, 26, 32);
        for (int i = 0; i < n; i++) {
            const char *rptr = theos_row_ptr(i);
            int rlen = theos_row_len(i);
            int style = theos_row_style(i);
            int ln = theos_row_line(i);
            if (ln == hl) cplus_gfx_rect(&g, 0, 42 + i * line_h, 940, line_h, 255, 240, 180);
            int marked = 0;
            for (int bi = 0; bi < nbookmarks; bi++) {
                if (bookmarks[bi] == ln) marked = 1;
            }
            if (marked) {
                cplus_gfx_color(&g, 200, 120, 30);
                cplus_gfx_text(&g, 2, 42 + i * line_h, "*");
            }
            int copy = rlen;
            if (copy > (int)sizeof(line) - 1) copy = (int)sizeof(line) - 1;
            if (copy > 0) memcpy(line, rptr, (size_t)copy);
            line[copy] = '\0';
            if (style == 2) cplus_gfx_color(&g, 150, 44, 38);
            else if (style == 3) cplus_gfx_color(&g, 30, 90, 170);
            else if (style == 1) cplus_gfx_color(&g, 170, 170, 170);
            else cplus_gfx_color(&g, 34, 34, 40);
            cplus_gfx_text(&g, 14, 42 + i * line_h, line);
        }
        if (toc_open) {
            cplus_gfx_rect(&g, 120, 60, 700, 520, 255, 255, 255);
            cplus_gfx_color(&g, 30, 30, 40);
            cplus_gfx_text(&g, 140, 72, "Contents  (Up/Down, Return, Esc)");
            int nc = theos_total_chapters();
            for (int ci = 0; ci < nc && ci < 26; ci++) {
                const char *ctitle = "";
                uint32_t clen = 0;
                theos_chapter_info(toc_sel - 13 + ci, &ctitle, &clen);
                int show_idx = toc_sel - 13 + ci;
                if (show_idx < 0 || show_idx >= nc) continue;
                theos_chapter_info(show_idx, &ctitle, &clen);
                if (show_idx == toc_sel) cplus_gfx_rect(&g, 130, 94 + ci * 18 - 2, 680, 17, 219, 228, 245);
                cplus_gfx_color(&g, 40, 40, 50);
                int cp = clen > 90 ? 90 : (int)clen;
                memcpy(line, ctitle, (size_t)cp);
                line[cp] = '\0';
                cplus_gfx_text(&g, 140, 94 + ci * 18, line);
            }
        }
        cplus_gfx_color(&g, 110, 110, 120);
        cplus_gfx_text(&g, 14, 622, "Space/PgDn scroll · n/p chapter · t contents · / find · m next · b bookmark · [/] jump · +/- text size · Esc quit");
        cplus_gfx_present(&g);
        SDL_Delay(16);
    }
    cplus_gfx_close(&g);
    return 0;
}
int main(int argc, char **argv) {
    char **args = argv;
    CPLUS_NULLABLE const char *file = NULL;
    CPLUS_NULLABLE const char *search = NULL;
    int bench = 0;
    int frames = 20000;
    int do_stats = 0, do_chapters = 0, do_selftest = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--search") == 0 && i + 1 < argc) {
            search = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--bench-scroll") == 0) {
            bench = 1;
            if (i + 1 < argc && args[i + 1][0] != '-') {
                frames = atoi(args[i + 1]);
                i++;
            }
        } else if (strcmp(args[i], "--stats") == 0) {
            do_stats = 1;
        } else if (strcmp(args[i], "--chapters") == 0) {
            do_chapters = 1;
        } else if (strcmp(args[i], "--selftest") == 0) {
            do_selftest = 1;
        } else if (strcmp(args[i], "--version") == 0) {
            printf("theos-reader 2.0.0 (C+ mmap reader: chapters, TOC, search, bookmarks)\n");
            return 0;
        } else if (strcmp(args[i], "--help") == 0 || strcmp(args[i], "-h") == 0) {
            printf("usage: theos-reader <file>                 open the reader GUI\n");
            printf("       theos-reader <file> --stats         file/line/chapter stats\n");
            printf("       theos-reader <file> --chapters      list chapters\n");
            printf("       theos-reader <file> --search <q>    print matching lines\n");
            printf("       theos-reader <file> --bench-scroll [N]  measure frame layout time\n");
            printf("       theos-reader --selftest <file>      headless index/layout checks\n");
            printf("       theos-reader --version\n");
            return 0;
        } else if (args[i][0] != '-') {
            file = args[i];
        }
    }
    if (do_selftest) {
        if (file == NULL) file = "apps/theos-reader/samples/sample.txt";
        return theos_selftest(file);
    }
    if (file == NULL) {
        file = "apps/theos-reader/samples/sample.txt";
    }
    if (!theos_open(file)) {
        fprintf(stderr, "theos-reader: cannot open %s\n", file);
        return 1;
    }
    if (do_stats) {
        printf("file=%s\nbytes=%zu\nlines=%u\nchapters=%u\n", g_theos.path, g_theos.size, g_theos.nlines, g_theos.nchapters);
        theos_close();
        return 0;
    }
    if (do_chapters) {
        for (uint32_t i = 0; i < g_theos.nchapters; i++) {
            printf("%u\t%.*s\n", g_theos.chapters[i].line, (int)g_theos.chapters[i].title_len,
                   g_theos.data + g_theos.chapters[i].title_off);
        }
        theos_close();
        return 0;
    }
    if (search != NULL) {
        int n = theos_search_all(&g_theos, search, g_theos.match_lines, THEOS_MAX_MATCHES);
        for (int i = 0; i < n && i < THEOS_MAX_MATCHES; i++) {
            TheosLine *ln = theos_line_at(&g_theos, (uint32_t)g_theos.match_lines[i]);
            if (ln == NULL) continue;
            printf("%d\t%.*s\n", g_theos.match_lines[i] + 1, (int)ln->len, g_theos.data + ln->off);
        }
        printf("matches=%d\n", n);
        theos_close();
        return 0;
    }
    if (bench) {
        int rc = theos_bench_scroll(frames);
        theos_close();
        return rc;
    }
    int rc = theos_run_gui(file);
    theos_close();
    return rc;
}
