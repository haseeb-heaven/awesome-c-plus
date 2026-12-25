/* batatui — a terminal UI toolkit in C+ (Ratatui-equivalent subset).
 *
 * Core pieces:
 *   - double-buffered cell grid (flat arena of cells)
 *   - widgets: block, paragraph, list, gauge, sparkline, table (+ Rect layout splits)
 *   - ANSI diff writer (only changed cells are emitted)
 *   - resource-managed terminal guard restoring termios / screen on exit or error
 *   - interactive dashboard demo and non-interactive snapshot / bench modes
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <signal.h>
#include <termios.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <time.h>

#define BT_DEFAULT 16
#define BT_BTNONE  255

enum {
    BT_BLACK = 0, BT_RED, BT_GREEN, BT_YELLOW, BT_BLUE, BT_MAGENTA, BT_CYAN, BT_GRAY,
    BT_DGRAY, BT_LRED, BT_LGREEN, BT_LYELLOW, BT_LBLUE, BT_LMAGENTA, BT_LCYAN, BT_WHITE
};

#define ATTR_BOLD      1
#define ATTR_DIM       2
#define ATTR_UNDERLINE 4
#define ATTR_REVERSE   8

typedef struct {
    uint8_t fg;
    uint8_t bg;
    uint8_t attrs;
} Style;

static Style st_make(uint8_t fg, uint8_t bg, uint8_t attrs) {
    Style s;
    s.fg = fg;
    s.bg = bg;
    s.attrs = attrs;
    return s;
}

typedef struct {
    uint32_t cp;
    uint8_t fg;
    uint8_t bg;
    uint8_t attrs;
    uint8_t _pad;
} Cell;

typedef struct {
    Cell *cells;
    int w;
    int h;
} Buffer;

typedef struct {
    int x;
    int y;
    int w;
    int h;
} Rect;

static int bt_utf8_encode(uint32_t cp, char *out);

/* ------------------------------------------------------------------ */
/* Byte buffer with printf-style append                                */
/* ------------------------------------------------------------------ */

class Out {
    char *data;
    size_t len;
    size_t cap;

    Out() {
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void drop(void) {
        free(this->data);
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void reset(void) {
        this->len = 0;
        if (this->data != (char *)0) this->data[0] = 0;
    }

    void reserve(size_t extra) {
        size_t need = this->len + extra + 1u;
        if (need <= this->cap) return;
        size_t ncap = this->cap == 0u ? 4096u : this->cap;
        while (ncap < need) ncap *= 2u;
        char *next = (char *)realloc(this->data, ncap);
        if (next == (char *)0) abort();
        this->data = next;
        this->cap = ncap;
        this->data[this->len] = 0;
    }

    void append_n(const char *p, size_t n) {
        this->reserve(n);
        if (n > 0u) memcpy(this->data + this->len, p, n);
        this->len += n;
        this->data[this->len] = 0;
    }

    void append(const char *s) {
        this->append_n(s, strlen(s));
    }

    void append_cp(uint32_t cp) {
        char tmp[4];
        int n = bt_utf8_encode(cp, tmp);
        this->append_n(tmp, (size_t)n);
    }

    void printf(const char *fmt, ...) {
        char tmp[512];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        if (n < 0) return;
        if ((size_t)n < sizeof(tmp)) {
            this->append_n(tmp, (size_t)n);
            return;
        }
        char *big = (char *)malloc((size_t)n + 1u);
        if (big == (char *)0) abort();
        va_list ap2;
        va_start(ap2, fmt);
        vsnprintf(big, (size_t)n + 1u, fmt, ap2);
        va_end(ap2);
        this->append_n(big, (size_t)n);
        free(big);
    }

    const char *cstr(void) {
        return this->data == (char *)0 ? "" : this->data;
    }

    size_t size(void) {
        return this->len;
    }
};

/* ------------------------------------------------------------------ */
/* UTF-8 helpers                                                       */
/* ------------------------------------------------------------------ */

static int bt_utf8_encode(uint32_t cp, char *out) {
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    } else if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    } else if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

static int bt_utf8_decode(const char *s, uint32_t *cp_out) {
    unsigned char c = (unsigned char)s[0];
    if (c < 0x80u) { *cp_out = c; return 1; }
    if ((c & 0xE0u) == 0xC0u && ((unsigned char)s[1] & 0xC0u) == 0x80u) {
        *cp_out = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)((unsigned char)s[1] & 0x3Fu);
        return 2;
    }
    if ((c & 0xF0u) == 0xE0u && ((unsigned char)s[1] & 0xC0u) == 0x80u &&
        ((unsigned char)s[2] & 0xC0u) == 0x80u) {
        *cp_out = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)((unsigned char)s[1] & 0x3Fu) << 6) |
                  (uint32_t)((unsigned char)s[2] & 0x3Fu);
        return 3;
    }
    if ((c & 0xF8u) == 0xF0u && ((unsigned char)s[1] & 0xC0u) == 0x80u &&
        ((unsigned char)s[2] & 0xC0u) == 0x80u && ((unsigned char)s[3] & 0xC0u) == 0x80u) {
        *cp_out = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)((unsigned char)s[1] & 0x3Fu) << 12) |
                  ((uint32_t)((unsigned char)s[2] & 0x3Fu) << 6) | (uint32_t)((unsigned char)s[3] & 0x3Fu);
        return 4;
    }
    *cp_out = '?';
    return 1;
}

/* Display width for the common wide glyphs (CJK); 1 otherwise. */
static int bt_cp_width(uint32_t cp) {
    if (cp >= 0x1100u && cp <= 0x115Fu) return 2;
    if (cp >= 0x2E80u && cp <= 0xA4CFu) return 2;
    if (cp >= 0xAC00u && cp <= 0xD7A3u) return 2;
    if (cp >= 0xF900u && cp <= 0xFAFFu) return 2;
    if (cp >= 0x1F300u && cp <= 0x1FAFFu) return 2;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Buffer (flat arena of cells)                                        */
/* ------------------------------------------------------------------ */

static int bt_buf_init(Buffer *b, int w, int h) {
    if (w <= 0 || h <= 0) return -1;
    b->cells = (Cell *)malloc((size_t)w * (size_t)h * sizeof(Cell));
    if (b->cells == (Cell *)0) return -1;
    b->w = w;
    b->h = h;
    for (int i = 0; i < w * h; i++) {
        b->cells[i].cp = ' ';
        b->cells[i].fg = BT_DEFAULT;
        b->cells[i].bg = BT_DEFAULT;
        b->cells[i].attrs = 0;
        b->cells[i]._pad = 0;
    }
    return 0;
}

static void bt_buf_free(Buffer *b) {
    free(b->cells);
    b->cells = (Cell *)0;
    b->w = 0;
    b->h = 0;
}

static void bt_buf_clear(Buffer *b) {
    for (int i = 0; i < b->w * b->h; i++) {
        b->cells[i].cp = ' ';
        b->cells[i].fg = BT_DEFAULT;
        b->cells[i].bg = BT_DEFAULT;
        b->cells[i].attrs = 0;
    }
}

static void bt_buf_put(Buffer *b, int x, int y, uint32_t cp, Style st) {
    if (x < 0 || y < 0 || x >= b->w || y >= b->h) return;
    Cell *c = &b->cells[y * b->w + x];
    c->cp = cp;
    c->fg = st.fg;
    c->bg = st.bg;
    c->attrs = st.attrs;
    int w = bt_cp_width(cp);
    if (w == 2 && x + 1 < b->w) {
        Cell *c2 = &b->cells[y * b->w + x + 1];
        c2->cp = 0; /* continuation cell */
        c2->fg = st.fg;
        c2->bg = st.bg;
        c2->attrs = st.attrs;
    }
}

static void bt_buf_fill(Buffer *b, Rect r, uint32_t cp, Style st) {
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            bt_buf_put(b, x, y, cp, st);
}

/* Draw UTF-8 text clipped to [x, x+maxw). Returns cells consumed. */
static int bt_buf_text(Buffer *b, int x, int y, int maxw, const char *s, Style st) {
    if (maxw <= 0) return 0;
    int col = 0;
    const char *p = s;
    while (*p != 0) {
        uint32_t cp = 0;
        int n = bt_utf8_decode(p, &cp);
        p += n;
        if (cp == '\n') break;
        if (cp == '\t') cp = ' ';
        int cw = bt_cp_width(cp);
        if (col + cw > maxw) break;
        bt_buf_put(b, x + col, y, cp, st);
        col += cw;
    }
    return col;
}

/* Draw right-aligned text within maxw. */
static int bt_buf_text_right(Buffer *b, int x, int y, int maxw, const char *s, Style st) {
    int len = (int)strlen(s);
    if (len > maxw) return bt_buf_text(b, x, y, maxw, s, st);
    bt_buf_text(b, x + maxw - len, y, len, s, st);
    return len;
}

static int bt_rect_contains(Rect r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static Rect bt_rect_intersect(Rect a, Rect b) {
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    Rect r;
    r.x = x0;
    r.y = y0;
    r.w = x1 - x0;
    r.h = y1 - y0;
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

/* Split `r` vertically (stacked) or horizontally (side by side) leaving a gap,
 * placing the first `first` cells in the returned rect and shrinking `r`. */
#define BT_SPLIT_H 0
#define BT_SPLIT_V 1

static Rect bt_split(Rect *r, int dir, int first, int gap) {
    Rect out;
    if (dir == BT_SPLIT_V) {
        if (first < 0) first = 0;
        if (first > r->h - gap) first = r->h - gap;
        if (first < 0) first = 0;
        out.x = r->x; out.y = r->y; out.w = r->w; out.h = first;
        r->y += first + gap;
        r->h -= first + gap;
        if (r->h < 0) r->h = 0;
    } else {
        if (first < 0) first = 0;
        if (first > r->w - gap) first = r->w - gap;
        if (first < 0) first = 0;
        out.x = r->x; out.y = r->y; out.w = first; out.h = r->h;
        r->x += first + gap;
        r->w -= first + gap;
        if (r->w < 0) r->w = 0;
    }
    return out;
}

/* ------------------------------------------------------------------ */
/* Widgets                                                             */
/* ------------------------------------------------------------------ */

static Style wt_plain(void) { return st_make(BT_DEFAULT, BT_DEFAULT, 0); }
static Style wt_dim(void) { return st_make(BT_DGRAY, BT_DEFAULT, 0); }
static Style wt_title(void) { return st_make(BT_LBLUE, BT_DEFAULT, ATTR_BOLD); }

/* Block: draws a single-line border around `area` with an optional title and
 * returns the inner rect available to child widgets. */
static Rect bt_block(Buffer *b, Rect area, const char *title, Style border) {
    if (area.w <= 0 || area.h <= 0) {
        Rect z = {area.x, area.y, 0, 0};
        return z;
    }
    if (area.w < 2 || area.h < 2) {
        bt_buf_fill(b, area, ' ', st_make(BT_DEFAULT, BT_DEFAULT, 0));
        Rect z = {area.x, area.y, 0, 0};
        return z;
    }
    int x0 = area.x, y0 = area.y, x1 = area.x + area.w - 1, y1 = area.y + area.h - 1;
    bt_buf_put(b, x0, y0, 0x250Cu, border);
    bt_buf_put(b, x1, y0, 0x2510u, border);
    bt_buf_put(b, x0, y1, 0x2514u, border);
    bt_buf_put(b, x1, y1, 0x2518u, border);
    for (int x = x0 + 1; x < x1; x++) {
        bt_buf_put(b, x, y0, 0x2500u, border);
        bt_buf_put(b, x, y1, 0x2500u, border);
    }
    for (int y = y0 + 1; y < y1; y++) {
        bt_buf_put(b, x0, y, 0x2502u, border);
        bt_buf_put(b, x1, y, 0x2502u, border);
        for (int x = x0 + 1; x < x1; x++)
            bt_buf_put(b, x, y, ' ', st_make(BT_DEFAULT, BT_DEFAULT, 0));
    }
    if (title != (const char *)0 && title[0] != 0 && area.w > 4) {
        bt_buf_text(b, x0 + 2, y0, area.w - 4, title, wt_title());
    }
    Rect inner;
    inner.x = x0 + 1;
    inner.y = y0 + 1;
    inner.w = area.w - 2;
    inner.h = area.h - 2;
    return inner;
}

/* Paragraph: writes text into `area`, wrapping at word boundaries. Returns
 * number of rows used. When `clip` is non-zero the paragraph is truncated to
 * area.h rows, otherwise the last visible row ends with an ellipsis. */
static int bt_paragraph(Buffer *b, Rect area, const char *text, Style st, int wrap) {
    if (area.w <= 0 || area.h <= 0 || text == (const char *)0) return 0;
    int row = 0;
    const char *p = text;
    while (*p != 0 && row < area.h) {
        /* find one source line */
        const char *eol = strchr(p, '\n');
        if (eol == (const char *)0) eol = p + strlen(p);
        if (eol == p) {
            row++;
            p = (*p == '\n') ? p + 1 : p;
            continue;
        }
        const char *lp = p;
        while (lp < eol && row < area.h) {
            int avail = (int)(eol - lp);
            int take = avail;
            if (take > area.w) {
                if (!wrap) {
                    take = area.w;
                } else {
                    take = area.w;
                    int cut = take;
                    while (cut > 0 && lp[cut] != ' ') cut--;
                    if (cut > 0) take = cut;
                }
            }
            char tmp[512];
            int n = take < 511 ? take : 511;
            memcpy(tmp, lp, (size_t)n);
            tmp[n] = 0;
            int used = bt_buf_text(b, area.x, area.y + row, area.w, tmp, st);
            if (used == 0 && take > 0) used = area.w;
            row++;
            lp += take;
            while (lp < eol && *lp == ' ') lp++;
            if (!wrap && lp < eol) break;
        }
        p = (*eol == '\n') ? eol + 1 : eol;
    }
    return row;
}

/* List: one item per row with a marker on the selected row. When the list
 * overflows, a vertical scrollbar is drawn on the right edge. `offset` is a
 * pointer to the scroll offset; it is adjusted so `selected` stays visible. */
static void bt_list(Buffer *b, Rect area, const char *const *items, int count, int selected,
                    const int *offset_ptr, Style base, Style sel, int show_index) {
    if (area.w <= 0 || area.h <= 0 || count <= 0) return;
    int offset = offset_ptr == (const int *)0 ? 0 : *offset_ptr;
    if (selected < 0) selected = 0;
    if (selected >= count) selected = count - 1;
    if (selected < offset) offset = selected;
    if (selected >= offset + area.h) offset = selected - area.h + 1;
    if (offset < 0) offset = 0;
    int has_bar = count > area.h && area.w > 6;
    int text_w = has_bar ? area.w - 2 : area.w;
    for (int row = 0; row < area.h; row++) {
        int idx = offset + row;
        if (idx >= count) break;
        Style s = (idx == selected) ? sel : base;
        if (idx == selected) {
            for (int x = 0; x < area.w; x++)
                bt_buf_put(b, area.x + x, area.y + row, ' ', s);
        }
        int col = 0;
        if (idx == selected) {
            col += bt_buf_text(b, area.x, area.y + row, text_w, "\xE2\x96\xB8 ", s);
        } else {
            col += bt_buf_text(b, area.x, area.y + row, text_w, "  ", s);
        }
        Out line = Out();
        if (show_index) line.printf("%2d ", idx + 1);
        line.append(items[idx]);
        bt_buf_text(b, area.x + col, area.y + row, text_w - col, line.cstr(), s);
    }
    if (has_bar) {
        int bx = area.x + area.w - 1;
        int thumb = (area.h * area.h) / count;
        if (thumb < 1) thumb = 1;
        if (thumb > area.h) thumb = area.h;
        int max_off = count - area.h;
        int pos = max_off > 0 ? (offset * (area.h - thumb)) / max_off : 0;
        for (int row = 0; row < area.h; row++) {
            int in_thumb = row >= pos && row < pos + thumb;
            bt_buf_put(b, bx, area.y + row, in_thumb ? 0x2588u : 0x2502u,
                       st_make(in_thumb ? BT_LCYAN : BT_DGRAY, BT_DEFAULT, 0));
        }
    }
}

/* Gauge: bracketed progress bar. With two or more rows, the label sits on
 * the first row (left) and the percentage (right) above the bar. */
static void bt_gauge(Buffer *b, Rect area, double ratio, const char *label, Style fill, Style empty) {
    if (area.w <= 0 || area.h <= 0) return;
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    int y = area.y + area.h - 1;
    if (area.h >= 2) {
        Style ls = st_make(BT_GRAY, BT_DEFAULT, 0);
        if (label != (const char *)0 && label[0] != 0)
            bt_buf_text(b, area.x, area.y, area.w, label, ls);
        Out pct = Out();
        pct.printf("%d%%", (int)(ratio * 100.0 + 0.5));
        bt_buf_text_right(b, area.x, area.y, area.w, pct.cstr(), st_make(BT_WHITE, BT_DEFAULT, ATTR_BOLD));
    }
    int bar_w = area.w - 2;
    if (bar_w <= 0) {
        if (area.h == 1 && label != (const char *)0) bt_buf_text(b, area.x, y, area.w, label, fill);
        return;
    }
    int filled = (int)(ratio * (double)bar_w + 0.5);
    if (filled > bar_w) filled = bar_w;
    bt_buf_put(b, area.x, y, '[', st_make(BT_GRAY, BT_DEFAULT, 0));
    for (int i = 0; i < bar_w; i++) {
        if (i < filled) bt_buf_put(b, area.x + 1 + i, y, 0x2588u, fill);
        else bt_buf_put(b, area.x + 1 + i, y, 0x2591u, empty);
    }
    bt_buf_put(b, area.x + area.w - 1, y, ']', st_make(BT_GRAY, BT_DEFAULT, 0));
    if (area.h == 1) {
        Out lbl = Out();
        if (label != (const char *)0 && label[0] != 0) lbl.printf("%s %3d%%", label, (int)(ratio * 100.0 + 0.5));
        else lbl.printf("%3d%%", (int)(ratio * 100.0 + 0.5));
        int lw = (int)lbl.size();
        if (lw > bar_w) {
            bt_buf_text(b, area.x + 1, y, bar_w, lbl.cstr(), st_make(BT_WHITE, BT_DEFAULT, ATTR_BOLD));
        } else {
            int lx = area.x + 1 + (bar_w - lw) / 2;
            bt_buf_text(b, lx, y, lw, lbl.cstr(), st_make(BT_WHITE, BT_DEFAULT, ATTR_BOLD));
        }
    }
}

/* Sparkline: scale values into eight block glyphs. */
static void bt_sparkline(Buffer *b, Rect area, const double *values, int n, Style st) {
    if (area.w <= 0 || area.h <= 0 || n <= 0) return;
    static const uint32_t ticks[8] = {0x2581u, 0x2582u, 0x2583u, 0x2584u,
                                      0x2585u, 0x2586u, 0x2587u, 0x2588u};
    double lo = values[0], hi = values[0];
    for (int i = 1; i < n; i++) {
        if (values[i] < lo) lo = values[i];
        if (values[i] > hi) hi = values[i];
    }
    double span = hi - lo;
    int visible = n < area.w ? n : area.w;
    int start = n - visible;
    int y = area.y + area.h - 1;
    for (int i = 0; i < visible; i++) {
        double v = values[start + i];
        int level = 7;
        if (span > 1e-12) {
            level = (int)(((v - lo) / span) * 7.0 + 0.5);
            if (level < 0) level = 0;
            if (level > 7) level = 7;
        } else {
            level = 3;
        }
        bt_buf_put(b, area.x + i, y, ticks[level], st);
    }
}

/* Table: header row, separator, then rows. Column widths are derived from the
 * widest cell per column (capped to fit `area.w`), with the selected row
 * highlighted across the full width. */
static void bt_table(Buffer *b, Rect area, const char *const *headers, int ncols,
                     const char *const *cells, int nrows, const int *widths,
                     int selected, Style head, Style base, Style sel, Style sep) {
    if (area.w <= 0 || area.h <= 0 || ncols <= 0) return;
    int *cw = (int *)malloc((size_t)ncols * sizeof(int));
    if (cw == (int *)0) return;
    int total = 0;
    for (int c = 0; c < ncols; c++) {
        int w = widths[c];
        if (w <= 0) {
            w = (int)strlen(headers[c]);
            for (int r = 0; r < nrows; r++) {
                int l = (int)strlen(cells[r * ncols + c]);
                if (l > w) w = l;
            }
            w += 2;
            if (w < 4) w = 4;
        }
        cw[c] = w;
        total += w;
    }
    if (total > area.w) {
        /* shrink the widest column first until it fits */
        while (total > area.w) {
            int widest = 0;
            for (int c = 1; c < ncols; c++)
                if (cw[c] > cw[widest]) widest = c;
            if (cw[widest] <= 3) break;
            cw[widest]--;
            total--;
        }
    }
    int row = 0;
    if (row < area.h) {
        int x = area.x;
        for (int c = 0; c < ncols && x < area.x + area.w; c++) {
            int w = cw[c];
            if (x + w > area.x + area.w) w = area.x + area.w - x;
            bt_buf_text(b, x, area.y + row, w, headers[c], head);
            x += cw[c];
        }
        row++;
    }
    if (row < area.h) {
        int x = area.x;
        for (int c = 0; c < ncols && x < area.x + area.w; c++) {
            int w = cw[c];
            if (x + w > area.x + area.w) w = area.x + area.w - x;
            for (int i = 0; i < w; i++) bt_buf_put(b, x + i, area.y + row, 0x2500u, sep);
            x += cw[c];
        }
        row++;
    }
    for (int r = 0; r < nrows && row < area.h; r++, row++) {
        Style s = (r == selected) ? sel : base;
        if (r == selected) {
            for (int x = 0; x < area.w; x++)
                bt_buf_put(b, area.x + x, area.y + row, ' ', s);
        }
        int x = area.x;
        for (int c = 0; c < ncols && x < area.x + area.w; c++) {
            int w = cw[c];
            if (x + w > area.x + area.w) w = area.x + area.w - x;
            bt_buf_text(b, x, area.y + row, w, cells[r * ncols + c], s);
            x += cw[c];
        }
    }
    free(cw);
}

/* ------------------------------------------------------------------ */
/* ANSI writer (diff + full)                                           */
/* ------------------------------------------------------------------ */

static void bt_emit_sgr(Out *o, Style s) {
    o->append("\x1b[0");
    if (s.attrs & ATTR_BOLD) o->append(";1");
    if (s.attrs & ATTR_DIM) o->append(";2");
    if (s.attrs & ATTR_UNDERLINE) o->append(";4");
    if (s.attrs & ATTR_REVERSE) o->append(";7");
    if (s.fg != BT_DEFAULT) {
        if (s.fg < 8) o->printf(";%d", 30 + s.fg);
        else o->printf(";%d", 90 + (s.fg - 8));
    }
    if (s.bg != BT_DEFAULT) {
        if (s.bg < 8) o->printf(";%d", 40 + s.bg);
        else o->printf(";%d", 100 + (s.bg - 8));
    }
    o->append("m");
}

static int bt_style_eq(Style a, Style b) {
    return a.fg == b.fg && a.bg == b.bg && a.attrs == b.attrs;
}

static int bt_cell_eq(const Cell *a, const Cell *b) {
    return a->cp == b->cp && a->fg == b->fg && a->bg == b->bg && a->attrs == b->attrs;
}

static void bt_cell_style(const Cell *c, Style *out) {
    out->fg = c->fg;
    out->bg = c->bg;
    out->attrs = c->attrs;
}

/* Emit only the cells that differ from `prev` (or all cells when prev is
 * NULL). Consecutive changed cells in a row with the same style are coalesced
 * into one cursor positioning sequence + text run. */
static void bt_diff(Buffer *prev, Buffer *cur, Out *out, int has_prev) {
    Style cur_st = st_make(BT_DEFAULT, BT_DEFAULT, 0);
    bt_emit_sgr(out, cur_st);
    for (int y = 0; y < cur->h; y++) {
        int x = 0;
        while (x < cur->w) {
            const Cell *c = &cur->cells[y * cur->w + x];
            if (has_prev && bt_cell_eq(c, &prev->cells[y * cur->w + x])) {
                x++;
                continue;
            }
            if (c->cp == 0) { /* continuation cell of a wide glyph already emitted */
                x++;
                continue;
            }
            out->printf("\x1b[%d;%dH", y + 1, x + 1);
            Style want;
            bt_cell_style(c, &want);
            if (!bt_style_eq(want, cur_st)) {
                bt_emit_sgr(out, want);
                cur_st = want;
            }
            out->append_cp(c->cp);
            x++;
            /* extend the run while the next cells change and keep the same style */
            while (x < cur->w) {
                const Cell *n = &cur->cells[y * cur->w + x];
                if (has_prev && bt_cell_eq(n, &prev->cells[y * cur->w + x])) break;
                if (n->cp == 0) break;
                Style ns;
                bt_cell_style(n, &ns);
                if (!bt_style_eq(ns, cur_st)) break;
                out->append_cp(n->cp);
                x++;
            }
        }
    }
    out->append("\x1b[0m");
}

static void bt_full(Buffer *cur, Out *out) {
    bt_diff(cur, cur, out, 0);
}

/* Plain-text dump of a frame (trailing spaces trimmed, rows separated by \n). */
static void bt_dump_plain(Buffer *b, Out *out) {
    for (int y = 0; y < b->h; y++) {
        int last = b->w - 1;
        while (last >= 0) {
            uint32_t cp = b->cells[y * b->w + last].cp;
            if (cp != ' ' && cp != 0) break;
            last--;
        }
        for (int x = 0; x <= last; x++) {
            uint32_t cp = b->cells[y * b->w + x].cp;
            if (cp != 0) out->append_cp(cp);
        }
        out->append("\n");
    }
}

/* ------------------------------------------------------------------ */
/* Terminal guard (RAII)                                               */
/* ------------------------------------------------------------------ */

static volatile sig_atomic_t g_bt_signal = 0;

static void bt_on_signal(int sig) {
    (void)sig;
    g_bt_signal = 1;
}

class TermGuard {
    struct termios saved;
    int active;
    int tty_fd;

    TermGuard() {
        this->active = 0;
        this->tty_fd = -1;
    }

    void drop(void) {
        if (this->active) {
            tcsetattr(this->tty_fd, TCSAFLUSH, &this->saved);
            const char *bye = "\x1b[0m\x1b[?25h\x1b[?1049l";
            ssize_t ignored = write(STDOUT_FILENO, bye, strlen(bye));
            (void)ignored;
            this->active = 0;
        }
    }

    /* Enter raw mode + alternate screen. Returns 0 on success. */
    int enter(void) {
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return -1;
        this->tty_fd = STDIN_FILENO;
        if (tcgetattr(this->tty_fd, &this->saved) != 0) return -1;
        struct termios raw = this->saved;
        raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        raw.c_oflag &= (tcflag_t)~(OPOST);
        raw.c_cflag |= (CS8);
        raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(this->tty_fd, TCSAFLUSH, &raw) != 0) return -1;
        const char *hi = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
        ssize_t ignored = write(STDOUT_FILENO, hi, strlen(hi));
        (void)ignored;
        this->active = 1;
        return 0;
    }
};

static void bt_term_size(int *w, int *h) {
    *w = 80;
    *h = 24;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *w = ws.ws_col;
        *h = ws.ws_row;
    }
}

/* ------------------------------------------------------------------ */
/* Demo application: live dashboard                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    int selected;
    int screen;      /* 0 = dashboard, 1 = widget gallery */
    int paused;
} DemoState;

static const char *const BT_PROC_NAMES[12] = {
    "batatui", "cpsh", "cpip", "uq", "kernel_task", "WindowServer",
    "cfprefsd", "mds_stores", "logd", "dock", "node", "python3"
};
static const char *const BT_PROC_USER[12] = {
    "haseeb", "haseeb", "haseeb", "haseeb", "root", "root",
    "haseeb", "root", "root", "haseeb", "haseeb", "haseeb"
};
static const char *const BT_EVENTS[9] = {
    "tick: frame rendered via ANSI diff",
    "wheel: batatui 0.1.0 installed",
    "net: no sockets opened (offline demo)",
    "fs: /tmp scratch 4.2 MB free",
    "cpu: load average 0.42 -> 0.51",
    "gc: cell arena reused, 0 leaks",
    "input: arrow keys move selection",
    "key: 'p' pauses, 'q' quits",
    "render: 0 full redraws, all diffs"
};

/* Deterministic pseudo-random load value for (seed, frame). */
static double bt_sim(int seed, int frame) {
    double a = (double)(((seed + 1) * 2654435761u) & 0xFFFFu) / 65535.0;
    double b = (double)(((seed + 7) * 40503u + (unsigned)frame * 7919u) & 0xFFFFu) / 65535.0;
    double v = 0.5 + 0.30 * a * __builtin_cos((double)frame * 0.21 + a * 6.28) + 0.20 * b;
    if (v < 0.02) v = 0.02;
    if (v > 0.99) v = 0.99;
    return v;
}

static void bt_build_dashboard(Buffer *b, int frame, const DemoState *state) {
    bt_buf_clear(b);
    int W = b->w, H = b->h;
    Rect full = {0, 0, W, H};
    Rect inner = bt_block(b, full, " batatui \xC2\xB7 live dashboard ", wt_title());
    if (inner.w < 24 || inner.h < 5) {
        bt_buf_text(b, inner.x, inner.y, inner.w, "batatui: terminal too small", st_make(BT_LRED, BT_DEFAULT, 0));
        return;
    }

    /* footer line at the bottom of inner */
    int footer_row = inner.y + inner.h - 1;
    int body_h = inner.h - 1;

    /* Layout: top band (gauges + sparklines), middle (table + list) */
    int top_h = body_h >= 14 ? 6 : body_h / 3;
    if (top_h < 3) top_h = 3;
    if (top_h > body_h) top_h = body_h;
    Rect rest;
    rest.x = inner.x; rest.y = inner.y; rest.w = inner.w; rest.h = body_h;
    Rect top = bt_split(&rest, BT_SPLIT_V, top_h, 0);
    /* trim the trailing blank row of top by re-splitting cleanly */
    Rect left = bt_split(&top, BT_SPLIT_H, top.w / 2, 0);

    /* --- CPU panel --- */
    {
        Rect cpu_in = bt_block(b, left, " CPU ", wt_dim());
        if (cpu_in.h >= 1) {
            double load = 0.25 + 0.65 * bt_sim(0, frame);
            char lbl[32];
            snprintf(lbl, sizeof(lbl), "cpu");
            Rect g = bt_split(&cpu_in, BT_SPLIT_V, 2, 0);
            bt_gauge(b, g, load, lbl, st_make(BT_LGREEN, BT_DEFAULT, ATTR_BOLD),
                     st_make(BT_DGRAY, BT_DEFAULT, 0));
            if (cpu_in.h >= 1) {
                double vals[48];
                int n = cpu_in.w < 48 ? cpu_in.w : 48;
                if (n < 1) n = 1;
                for (int i = 0; i < n; i++) vals[i] = bt_sim(11, frame - (n - 1 - i));
                bt_sparkline(b, cpu_in, vals, n, st_make(BT_LCYAN, BT_DEFAULT, 0));
            }
        }
    }
    /* --- Memory panel --- */
    {
        Rect mem_in = bt_block(b, top, " Memory ", wt_dim());
        if (mem_in.h >= 1) {
            double mem = 0.44 + 0.22 * bt_sim(3, frame / 3);
            char lbl[32];
            snprintf(lbl, sizeof(lbl), "ram");
            Rect g = bt_split(&mem_in, BT_SPLIT_V, 2, 0);
            bt_gauge(b, g, mem, lbl, st_make(BT_LYELLOW, BT_DEFAULT, ATTR_BOLD),
                     st_make(BT_DGRAY, BT_DEFAULT, 0));
            if (mem_in.h >= 1) {
                double vals[48];
                int n = mem_in.w < 48 ? mem_in.w : 48;
                if (n < 1) n = 1;
                for (int i = 0; i < n; i++) vals[i] = bt_sim(23, frame / 2 - (n - 1 - i));
                bt_sparkline(b, mem_in, vals, n, st_make(BT_LMAGENTA, BT_DEFAULT, 0));
            }
        }
    }

    if (rest.h <= 0) {
        /* only footer fits */
    } else {
        /* reserve footer inside inner by carving rest height = body_h - 1 */
        int table_w = (rest.w * 62) / 100;
        Rect tarea = bt_split(&rest, BT_SPLIT_H, table_w, 0);
        Rect table_in = bt_block(b, tarea, " Processes ", wt_dim());
        const char *cells[48];
        char pids[12][8], cpus[12][8];
        static const char *const hdrs[4] = {"PID", "NAME", "USER", "CPU%"};
        int nrows = 12;
        if (table_in.h - 2 < nrows) nrows = table_in.h - 2;
        if (nrows < 0) nrows = 0;
        for (int i = 0; i < nrows; i++) {
            snprintf(pids[i], sizeof(pids[i]), "%d", 1000 + i * 137 + (frame % 7));
            snprintf(cpus[i], sizeof(cpus[i]), "%4.1f", bt_sim(40 + i, frame) * 24.0);
            cells[i * 4 + 0] = pids[i];
            cells[i * 4 + 1] = BT_PROC_NAMES[i];
            cells[i * 4 + 2] = BT_PROC_USER[i];
            cells[i * 4 + 3] = cpus[i];
        }
        static const int colw[4] = {6, 14, 8, 6};
        bt_table(b, table_in, hdrs, 4, cells, nrows, colw, state->selected,
                 st_make(BT_LBLUE, BT_DEFAULT, ATTR_BOLD),
                 st_make(BT_DEFAULT, BT_DEFAULT, 0),
                 st_make(BT_WHITE, BT_BLUE, ATTR_BOLD),
                 st_make(BT_DGRAY, BT_DEFAULT, 0));

        Rect ev_in = bt_block(b, rest, " Events ", wt_dim());
        int ev_off = 0;
        bt_list(b, ev_in, BT_EVENTS, 9, (frame / 8) % 9, &ev_off,
                st_make(BT_DEFAULT, BT_DEFAULT, 0),
                st_make(BT_LCYAN, BT_DEFAULT, ATTR_BOLD), 0);
    }

    /* footer */
    {
        Style f = st_make(BT_DGRAY, BT_DEFAULT, 0);
        Out foot = Out();
        foot.printf(" frame %04d  |  %s  |  \xE2\x86\x91/\xE2\x86\x93 select  p %s  q quit",
                    frame, state->paused ? "PAUSED" : "running",
                    state->paused ? "resume" : "pause");
        /* clear the row first */
        for (int x = 0; x < inner.w; x++)
            bt_buf_put(b, inner.x + x, footer_row, ' ', st_make(BT_DEFAULT, BT_DEFAULT, 0));
        bt_buf_text(b, inner.x, footer_row, inner.w, foot.cstr(), f);
    }
}

static void bt_build_gallery(Buffer *b, int frame, const DemoState *state) {
    bt_buf_clear(b);
    Rect full = {0, 0, b->w, b->h};
    Rect inner = bt_block(b, full, " batatui \xC2\xB7 widget gallery ", wt_title());
    if (inner.w < 24 || inner.h < 8) {
        bt_buf_text(b, inner.x, inner.y, inner.w, "batatui: terminal too small", st_make(BT_LRED, BT_DEFAULT, 0));
        return;
    }
    Rect work;
    work.x = inner.x; work.y = inner.y; work.w = inner.w; work.h = inner.h;
    int left_w = inner.w >= 56 ? (inner.w * 45) / 100 : inner.w;
    Rect lcol = work;
    if (inner.w >= 56) lcol = bt_split(&work, BT_SPLIT_H, left_w, 0);
    Rect rcol = work;

    /* left column: paragraph, list */
    Rect pblk = bt_split(&lcol, BT_SPLIT_V, 5, 0);
    Rect p_in = bt_block(b, pblk, " Paragraph ", wt_dim());
    bt_paragraph(b, p_in,
                 "batatui renders into a flat cell arena, diffs it against the "
                 "previous frame and writes only changed cells. Blocks, paragraphs, "
                 "lists, gauges, sparklines and tables compose over split rects.",
                 st_make(BT_DEFAULT, BT_DEFAULT, 0), 1);

    Rect l_in = bt_block(b, lcol, " List ", wt_dim());
    int off = 0;
    int sels[6] = {0, 1, 2, 3, 4, 5};
    int sel = sels[(state->selected % 6 + 6) % 6];
    bt_list(b, l_in, BT_PROC_NAMES, 12, sel, &off,
            st_make(BT_DEFAULT, BT_DEFAULT, 0),
            st_make(BT_WHITE, BT_BLUE, ATTR_BOLD), 1);

    /* right column (or below when narrow): gauge, sparkline, table */
    Rect gblk = bt_split(&rcol, BT_SPLIT_V, 4, 0);
    Rect g_in = bt_block(b, gblk, " Gauge ", wt_dim());
    bt_gauge(b, g_in, 0.42 + 0.5 * bt_sim(5, frame), "disk", st_make(BT_LGREEN, BT_DEFAULT, ATTR_BOLD),
             st_make(BT_DGRAY, BT_DEFAULT, 0));
    Rect sblk = bt_split(&rcol, BT_SPLIT_V, 3, 0);
    Rect s_in = bt_block(b, sblk, " Sparkline ", wt_dim());
    double vals[64];
    int n = s_in.w < 64 ? s_in.w : 64;
    if (n < 1) n = 1;
    for (int i = 0; i < n; i++) vals[i] = bt_sim(9, frame - (n - 1 - i));
    bt_sparkline(b, s_in, vals, n, st_make(BT_LCYAN, BT_DEFAULT, 0));
    Rect t_in = bt_block(b, rcol, " Table ", wt_dim());
    static const char *const hdr[3] = {"FORMAT", "DIRECTION", "STATUS"};
    static const char *const gcells[12] = {"json", "-> yaml", "ok", "yaml", "-> toml", "ok",
                                            "toml", "-> xml", "ok", "xml", "-> json", "ok"};
    static const int gallery_colw[3] = {0, 0, 0};
    bt_table(b, t_in, hdr, 3, gcells, 4, gallery_colw, state->selected % 4,
             st_make(BT_LBLUE, BT_DEFAULT, ATTR_BOLD), st_make(BT_DEFAULT, BT_DEFAULT, 0),
             st_make(BT_WHITE, BT_BLUE, ATTR_BOLD), st_make(BT_DGRAY, BT_DEFAULT, 0));
}

static void bt_render(Buffer *b, int frame, const DemoState *state) {
    if (state->screen == 1) bt_build_gallery(b, frame, state);
    else bt_build_dashboard(b, frame, state);
}

/* ------------------------------------------------------------------ */
/* Interactive loop                                                    */
/* ------------------------------------------------------------------ */

static long long bt_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static int bt_interactive(int fps) {
    TermGuard guard = TermGuard();
    if (guard.enter() != 0) {
        fprintf(stderr, "batatui: interactive mode needs a terminal (stdin/stdout is not a tty)\n");
        return 2;
    }
    signal(SIGINT, bt_on_signal);
    signal(SIGTERM, bt_on_signal);
    signal(SIGHUP, bt_on_signal);

    int w = 80, h = 24;
    bt_term_size(&w, &h);
    Buffer prev;
    Buffer cur;
    if (bt_buf_init(&prev, w, h) != 0) return 1;
    if (bt_buf_init(&cur, w, h) != 0) { bt_buf_free(&prev); return 1; }
    Out out = Out();
    DemoState state;
    state.selected = 0;
    state.screen = 0;
    state.paused = 0;

    int frame = 0;
    long long interval = fps > 0 ? 1000LL / fps : 100LL;
    long long next = bt_now_ms();
    int running = 1;
    int full = 1;
    while (running && !g_bt_signal) {
        long long now = bt_now_ms();
        if (now < next) {
            long long wait = next - now;
            if (wait > 50) wait = 50;
            struct timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = (suseconds_t)(wait * 1000LL);
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(STDIN_FILENO, &rfds);
            select(STDIN_FILENO + 1, &rfds, (fd_set *)0, (fd_set *)0, &tv);
            continue;
        }
        next = now + interval;
        /* drain pending input */
        for (;;) {
            unsigned char ch = 0;
            ssize_t n = read(STDIN_FILENO, &ch, 1);
            if (n <= 0) break;
            if (ch == 'q' || ch == 3) {
                running = 0;
                break;
            } else if (ch == 'p') {
                state.paused = !state.paused;
            } else if (ch == 'g') {
                state.screen = state.screen == 0 ? 1 : 0;
                full = 1;
            } else if (ch == 27) {
                unsigned char b1 = 0, b2 = 0;
                if (read(STDIN_FILENO, &b1, 1) == 1 && read(STDIN_FILENO, &b2, 1) == 1) {
                    if (b1 == '[' && b2 == 'A') state.selected = (state.selected + 11) % 12;
                    if (b1 == '[' && b2 == 'B') state.selected = (state.selected + 1) % 12;
                }
            } else if (ch == 'k') {
                state.selected = (state.selected + 11) % 12;
            } else if (ch == 'j') {
                state.selected = (state.selected + 1) % 12;
            }
        }
        if (!running) break;
        /* resize check */
        int nw = w, nh = h;
        bt_term_size(&nw, &nh);
        if (nw != w || nh != h) {
            w = nw; h = nh;
            Buffer np; Buffer nc;
            if (bt_buf_init(&np, w, h) == 0 && bt_buf_init(&nc, w, h) == 0) {
                bt_buf_free(&prev);
                bt_buf_free(&cur);
                prev = np;
                cur = nc;
                full = 1;
            } else {
                bt_buf_free(&np);
                bt_buf_free(&nc);
            }
        }
        if (!state.paused) frame++;
        bt_render(&cur, frame, &state);
        out.reset();
        if (full) {
            out.append("\x1b[2J\x1b[H");
            bt_diff(&cur, &cur, &out, 0);
            full = 0;
        } else {
            bt_diff(&prev, &cur, &out, 1);
        }
        if (out.size() > 0) {
            ssize_t ignored = write(STDOUT_FILENO, out.cstr(), out.size());
            (void)ignored;
        }
        /* swap prev and cur contents */
        Cell *tmp = prev.cells;
        prev.cells = cur.cells;
        cur.cells = tmp;
    }
    bt_buf_free(&prev);
    bt_buf_free(&cur);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Bench mode: frames/sec simulated against a full-redraw baseline     */
/* ------------------------------------------------------------------ */

static int bt_bench(int frames, int w, int h, int fps_hint) {
    (void)fps_hint;
    Buffer prev;
    Buffer cur;
    if (bt_buf_init(&prev, w, h) != 0) return 1;
    if (bt_buf_init(&cur, w, h) != 0) { bt_buf_free(&prev); return 1; }
    DemoState state;
    state.selected = 0;
    state.screen = 0;
    state.paused = 0;
    Out diff_out = Out();
    Out full_out = Out();
    Out bench = Out();

    /* warm up once */
    bt_render(&prev, 0, &state);

    struct timespec t0, t1, t2;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    size_t diff_bytes = 0;
    for (int i = 1; i <= frames; i++) {
        bt_render(&cur, i, &state);
        diff_out.reset();
        bt_diff(&prev, &cur, &diff_out, 1);
        diff_bytes += diff_out.size();
        Cell *tmp = prev.cells;
        prev.cells = cur.cells;
        cur.cells = tmp;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    size_t full_bytes = 0;
    for (int i = 1; i <= frames; i++) {
        bt_render(&cur, i, &state);
        full_out.reset();
        bt_full(&cur, &full_out);
        full_bytes += full_out.size();
    }
    clock_gettime(CLOCK_MONOTONIC, &t2);

    double diff_sec = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    double full_sec = (double)(t2.tv_sec - t1.tv_sec) + (double)(t2.tv_nsec - t1.tv_nsec) / 1e9;
    double diff_fps = diff_sec > 0.0 ? (double)frames / diff_sec : 0.0;
    double full_fps = full_sec > 0.0 ? (double)frames / full_sec : 0.0;
    bench.printf("{\"frames\": %d, \"width\": %d, \"height\": %d, ", frames, w, h);
    bench.printf("\"diff_seconds\": %.6f, \"diff_fps\": %.2f, \"diff_bytes\": %zu, ",
                 diff_sec, diff_fps, diff_bytes);
    bench.printf("\"full_seconds\": %.6f, \"full_fps\": %.2f, \"full_bytes\": %zu, ",
                 full_sec, full_fps, full_bytes);
    bench.printf("\"byte_ratio\": %.4f, \"speedup\": %.2f}\n",
                 full_bytes > 0 ? (double)diff_bytes / (double)full_bytes : 0.0,
                 diff_sec > 0.0 ? full_sec / diff_sec : 0.0);
    fputs(bench.cstr(), stdout);
    bt_buf_free(&prev);
    bt_buf_free(&cur);
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static const char *BT_USAGE =
    "batatui - terminal UI toolkit in C+\n"
    "\n"
    "Usage:\n"
    "  batatui demo [--fps N]                 interactive live dashboard\n"
    "  batatui snapshot --frame N --width W --height H [--screen dashboard|gallery]\n"
    "                                         render one frame as plain text\n"
    "  batatui ansi --frame N --width W --height H\n"
    "                                         render one frame with ANSI escapes\n"
    "  batatui bench --frames N --width W --height H\n"
    "                                         measure diff writer vs full redraw\n"
    "  batatui --help | --version\n";

static int bt_parse_int(const char *s, int *out) {
    if (s == (const char *)0 || s[0] == 0) return -1;
    char *end = nullptr;
    long v = strtol(s, &end, 10);
    if (end == s || *end != 0) return -1;
    if (v < -1000000 || v > 1000000) return -1;
    *out = (int)v;
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs(BT_USAGE, stderr);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        fputs(BT_USAGE, stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        puts("batatui 0.1.0");
        return 0;
    }
    if (strcmp(cmd, "demo") == 0) {
        int fps = 10;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
                if (bt_parse_int(argv[++i], &fps) != 0 || fps < 1 || fps > 120) {
                    fprintf(stderr, "batatui: invalid --fps (1..120)\n");
                    return 2;
                }
            } else {
                fprintf(stderr, "batatui: unknown option '%s'\n", argv[i]);
                return 2;
            }
        }
        return bt_interactive(fps);
    }
    if (strcmp(cmd, "snapshot") == 0 || strcmp(cmd, "ansi") == 0 || strcmp(cmd, "bench") == 0) {
        int frame = 0, w = 80, h = 24, frames = 300;
        int screen = 0;
        int is_bench = strcmp(cmd, "bench") == 0;
        int is_ansi = strcmp(cmd, "ansi") == 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--frame") == 0 && i + 1 < argc) {
                if (bt_parse_int(argv[++i], &frame) != 0 || frame < 0) {
                    fprintf(stderr, "batatui: invalid --frame\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
                if (bt_parse_int(argv[++i], &frames) != 0 || frames < 1) {
                    fprintf(stderr, "batatui: invalid --frames\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
                if (bt_parse_int(argv[++i], &w) != 0) {
                    fprintf(stderr, "batatui: invalid --width\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
                if (bt_parse_int(argv[++i], &h) != 0) {
                    fprintf(stderr, "batatui: invalid --height\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--screen") == 0 && i + 1 < argc) {
                const char *sc = argv[++i];
                if (strcmp(sc, "dashboard") == 0) screen = 0;
                else if (strcmp(sc, "gallery") == 0) screen = 1;
                else {
                    fprintf(stderr, "batatui: unknown screen '%s' (expected dashboard|gallery)\n", sc);
                    return 2;
                }
            } else {
                fprintf(stderr, "batatui: unknown option '%s'\n", argv[i]);
                return 2;
            }
        }
        if (w < 16 || h < 6) {
            fprintf(stderr, "batatui: width must be >= 16 and height >= 6 (got %dx%d)\n", w, h);
            return 2;
        }
        if (w > 400 || h > 200) {
            fprintf(stderr, "batatui: width <= 400 and height <= 200\n");
            return 2;
        }
        if (is_bench) return bt_bench(frames, w, h, 0);
        Buffer b;
        if (bt_buf_init(&b, w, h) != 0) return 1;
        DemoState state;
        state.selected = 0;
        state.screen = screen;
        state.paused = 0;
        bt_render(&b, frame, &state);
        Out out = Out();
        if (is_ansi) {
            out.append("\x1b[2J\x1b[H");
            bt_full(&b, &out);
            size_t nw = fwrite(out.cstr(), 1, out.size(), stdout);
            (void)nw;
        } else {
            bt_dump_plain(&b, &out);
            size_t nw = fwrite(out.cstr(), 1, out.size(), stdout);
            (void)nw;
        }
        bt_buf_free(&b);
        return 0;
    }
    fprintf(stderr, "batatui: unknown command '%s'\n", cmd);
    fputs(BT_USAGE, stderr);
    return 2;
}
