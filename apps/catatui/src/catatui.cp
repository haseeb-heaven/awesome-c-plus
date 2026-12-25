/* catatui — a terminal UI toolkit in C+ (Ratatui/Batatui-equivalent API).
 *
 * Modern C+: the cell grid is a `vector<Cell, arena>` owned by the `Buffer`
 * class, the ANSI output buffer is a `string<arena>`, and every lifetime is an
 * RAII class with drop().
 *
 * Core pieces:
 *   - Rect geometry + Buffer (cell grid, paint/write/clear/diff)
 *   - Style/Modifier (fg/bg/bold/dim/italic/underlined/reversed)
 *   - Layout: constraint solver (Length, Percentage, Ratio, Min, Max, Fill)
 *     with direction, spacing, margins and flex modes
 *   - widgets: Block (plain/rounded/thick/double, titles, alignment),
 *     Paragraph (wrap/alignment/scroll), List + ListState, Table + TableState
 *     (constraint columns), Tabs, Gauge, BarChart, Sparkline, Scrollbar +
 *     ScrollbarState, Clear, Spacer
 *   - events: KeyEvent/KeyCode/KeyModifiers, MouseEventKind, Resize, Focus,
 *     Paste, Tick — decoded from terminal escape sequences
 *   - ANSI diff backend + TestBackend + terminal loop
 *   - interactive dashboard/gallery demo and snapshot / ansi / bench CLI modes
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <math.h>
#include <unistd.h>
#include <signal.h>
#include <termios.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <time.h>
#include "stdlib/ctl/vector.hp"
#include "stdlib/ctl/string.hp"

#define CT_DEFAULT 16

enum {
    CT_BLACK = 0, CT_RED, CT_GREEN, CT_YELLOW, CT_BLUE, CT_MAGENTA, CT_CYAN, CT_GRAY,
    CT_DGRAY, CT_LRED, CT_LGREEN, CT_LYELLOW, CT_LBLUE, CT_LMAGENTA, CT_LCYAN, CT_WHITE
};

/* Modifier bits (match Ratatui's Modifier names). */
#define ATTR_BOLD       1
#define ATTR_DIM        2
#define ATTR_ITALIC     4
#define ATTR_UNDERLINED 8
#define ATTR_REVERSED   16

typedef struct {
    uint8_t fg;
    uint8_t bg;
    uint8_t attrs;
} Style;

static Style style_make(uint8_t fg, uint8_t bg, uint8_t attrs) {
    Style s;
    s.fg = fg;
    s.bg = bg;
    s.attrs = attrs;
    return s;
}

static Style style_def(void) {
    return style_make(CT_DEFAULT, CT_DEFAULT, 0);
}

static Style style_fg(uint8_t c) {
    return style_make(c, CT_DEFAULT, 0);
}

static Style style_bg(uint8_t c) {
    return style_make(CT_DEFAULT, c, 0);
}

static Style style_mods(uint8_t attrs) {
    return style_make(CT_DEFAULT, CT_DEFAULT, attrs);
}

/* Later style fields override earlier ones where they are set. */
static Style style_patch(Style base, Style over) {
    Style out = base;
    if (over.fg != CT_DEFAULT) out.fg = over.fg;
    if (over.bg != CT_DEFAULT) out.bg = over.bg;
    out.attrs = (uint8_t)(base.attrs | over.attrs);
    return out;
}

typedef struct {
    uint32_t cp;
    uint8_t fg;
    uint8_t bg;
    uint8_t attrs;
    uint8_t _pad;
} Cell;

typedef struct {
    int x;
    int y;
    int w;
    int h;
} Rect;

/* ------------------------------------------------------------------ */
/* Rect geometry                                                       */
/* ------------------------------------------------------------------ */

static Rect rect_make(int x, int y, int w, int h) {
    Rect r;
    r.x = x;
    r.y = y;
    r.w = w < 0 ? 0 : w;
    r.h = h < 0 ? 0 : h;
    return r;
}

static int rect_right(Rect r) { return r.x + r.w; }
static int rect_bottom(Rect r) { return r.y + r.h; }
static int rect_area(Rect r) { return r.w * r.h; }
static int rect_empty(Rect r) { return r.w <= 0 || r.h <= 0; }

static int rect_contains(Rect r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static Rect rect_intersect(Rect a, Rect b) {
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = rect_right(a) < rect_right(b) ? rect_right(a) : rect_right(b);
    int y1 = rect_bottom(a) < rect_bottom(b) ? rect_bottom(a) : rect_bottom(b);
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

static Rect rect_union(Rect a, Rect b) {
    if (rect_empty(a)) return b;
    if (rect_empty(b)) return a;
    int x0 = a.x < b.x ? a.x : b.x;
    int y0 = a.y < b.y ? a.y : b.y;
    int x1 = rect_right(a) > rect_right(b) ? rect_right(a) : rect_right(b);
    int y1 = rect_bottom(a) > rect_bottom(b) ? rect_bottom(a) : rect_bottom(b);
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

static Rect rect_inner(Rect r, int dx, int dy) {
    if (dx > r.w / 2 || dy > r.h / 2) return rect_make(0, 0, 0, 0);
    return rect_make(r.x + dx, r.y + dy, r.w - 2 * dx, r.h - 2 * dy);
}

static Rect rect_centered(Rect r, int w, int h) {
    int cw = w < r.w ? w : r.w;
    int ch = h < r.h ? h : r.h;
    int x = r.x + (r.w - cw + 1) / 2;
    int y = r.y + (r.h - ch + 1) / 2;
    return rect_make(x, y, cw, ch);
}

static Rect rect_row(Rect r, int i) {
    if (i < 0 || i >= r.h) return rect_make(r.x, rect_bottom(r), r.w, 0);
    return rect_make(r.x, r.y + i, r.w, 1);
}

static Rect rect_column(Rect r, int i) {
    if (i < 0 || i >= r.w) return rect_make(rect_right(r), r.y, 0, r.h);
    return rect_make(r.x + i, r.y, 1, r.h);
}

static Rect rect_offset(Rect r, int dx, int dy) {
    int x = r.x + dx;
    int y = r.y + dy;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    return rect_make(x, y, r.w, r.h);
}

static Rect rect_clamp(Rect r, Rect bounds) {
    int w = r.w < bounds.w ? r.w : bounds.w;
    int h = r.h < bounds.h ? r.h : bounds.h;
    int x = r.x;
    if (x > bounds.x + bounds.w - w) x = bounds.x + bounds.w - w;
    if (x < bounds.x) x = bounds.x;
    int y = r.y;
    if (y > bounds.y + bounds.h - h) y = bounds.y + bounds.h - h;
    if (y < bounds.y) y = bounds.y;
    return rect_make(x, y, w, h);
}

/* ------------------------------------------------------------------ */
/* Buffer: arena-backed cell grid                                      */
/* ------------------------------------------------------------------ */

class Buffer {
    vector<Cell, arena> cells;
    int w;
    int h;

    Buffer() {
        this->w = 0;
        this->h = 0;
    }

    void drop(void) {
        this->cells.drop();
        this->w = 0;
        this->h = 0;
    }

    int init(int ww, int hh) {
        if (ww <= 0 || hh <= 0) return -1;
        this->cells.clear();
        this->w = ww;
        this->h = hh;
        Cell blank;
        blank.cp = ' ';
        blank.fg = CT_DEFAULT;
        blank.bg = CT_DEFAULT;
        blank.attrs = 0;
        blank._pad = 0;
        int n = ww * hh;
        for (int i = 0; i < n; i++) this->cells.push(blank);
        return 0;
    }

    void clear(void) {
        Cell blank;
        blank.cp = ' ';
        blank.fg = CT_DEFAULT;
        blank.bg = CT_DEFAULT;
        blank.attrs = 0;
        blank._pad = 0;
        int n = this->w * this->h;
        for (int i = 0; i < n; i++) this->cells.set((size_t)i, blank);
    }

    Cell get(int x, int y) {
        return this->cells.at((size_t)(y * this->w + x));
    }

    void set(int x, int y, Cell c) {
        this->cells.set((size_t)(y * this->w + x), c);
    }

    int width(void) {
        return this->w;
    }

    int height(void) {
        return this->h;
    }
};

static Rect buf_area(Buffer *b) {
    return rect_make(0, 0, b->width(), b->height());
}

static int ct_utf8_encode(uint32_t cp, char *out);
static int ct_utf8_decode(const char *s, uint32_t *cp_out);

static int ct_buf_init(Buffer *b, int w, int h) {
    return b->init(w, h);
}

static void ct_buf_clear(Buffer *b) {
    b->clear();
}

/* ------------------------------------------------------------------ */
/* Byte buffer with printf-style append (arena-backed string)          */
/* ------------------------------------------------------------------ */

class Out {
    string<arena> text;

    Out() {
    }

    void drop(void) {
        this->text.drop();
    }

    void reset(void) {
        this->text.clear();
    }

    void append_n(const char *p, size_t n) {
        for (size_t i = 0; i < n; i++) this->text.push(p[i]);
    }

    void append(const char *s) {
        this->text.append(s);
    }

    void append_cp(uint32_t cp) {
        char tmp[4];
        int n = ct_utf8_encode(cp, tmp);
        this->append_n(tmp, (size_t)n);
    }

    void printf(const char *fmt, ...) {
        char tmp[1024];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        if (n < 0) return;
        size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1u;
        this->append_n(tmp, len);
    }

    const char *cstr(void) {
        const char *s = this->text.c_str();
        return s == (const char *)0 ? "" : s;
    }

    size_t size(void) {
        return this->text.length();
    }
};

/* ------------------------------------------------------------------ */
/* UTF-8 helpers                                                       */
/* ------------------------------------------------------------------ */

static int ct_utf8_encode(uint32_t cp, char *out) {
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

static int ct_utf8_decode(const char *s, uint32_t *cp_out) {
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
static int ct_cp_width(uint32_t cp) {
    if (cp >= 0x1100u && cp <= 0x115Fu) return 2;
    if (cp >= 0x2E80u && cp <= 0xA4CFu) return 2;
    if (cp >= 0xAC00u && cp <= 0xD7A3u) return 2;
    if (cp >= 0xF900u && cp <= 0xFAFFu) return 2;
    if (cp >= 0x1F300u && cp <= 0x1FAFFu) return 2;
    return 1;
}

static int text_width(const char *s) {
    if (s == (const char *)0) return 0;
    int w = 0;
    const char *p = s;
    while (*p != 0) {
        uint32_t cp = 0;
        int n = ct_utf8_decode(p, &cp);
        p += n;
        if (cp == '\n' || cp == '\r') break;
        w += ct_cp_width(cp);
    }
    return w;
}

static int text_width_n(const char *s, int nbytes) {
    int w = 0;
    int i = 0;
    while (i < nbytes && s[i] != 0) {
        uint32_t cp = 0;
        int n = ct_utf8_decode(s + i, &cp);
        if (i + n > nbytes) break;
        i += n;
        if (cp == '\n' || cp == '\r') break;
        w += ct_cp_width(cp);
    }
    return w;
}

/* ------------------------------------------------------------------ */
/* Buffer drawing helpers                                              */
/* ------------------------------------------------------------------ */

static void buf_put(Buffer *b, int x, int y, uint32_t cp, Style st) {
    if (x < 0 || y < 0 || x >= b->width() || y >= b->height()) return;
    Cell c;
    c.cp = cp;
    c.fg = st.fg;
    c.bg = st.bg;
    c.attrs = st.attrs;
    c._pad = 0;
    b->set(x, y, c);
    int w = ct_cp_width(cp);
    if (w == 2 && x + 1 < b->width()) {
        Cell c2;
        c2.cp = 0; /* continuation cell */
        c2.fg = st.fg;
        c2.bg = st.bg;
        c2.attrs = st.attrs;
        c2._pad = 0;
        b->set(x + 1, y, c2);
    }
}

static void buf_fill(Buffer *b, Rect r, uint32_t cp, Style st) {
    Rect a = rect_intersect(r, buf_area(b));
    for (int y = a.y; y < rect_bottom(a); y++)
        for (int x = a.x; x < rect_right(a); x++)
            buf_put(b, x, y, cp, st);
}

/* Merge a style into the existing cells without changing glyphs. */
static void buf_paint(Buffer *b, Rect r, Style st) {
    Rect a = rect_intersect(r, buf_area(b));
    if (st.fg == CT_DEFAULT && st.bg == CT_DEFAULT && st.attrs == 0) return;
    for (int y = a.y; y < rect_bottom(a); y++) {
        for (int x = a.x; x < rect_right(a); x++) {
            Cell c = b->get(x, y);
            if (st.fg != CT_DEFAULT) c.fg = st.fg;
            if (st.bg != CT_DEFAULT) c.bg = st.bg;
            c.attrs = (uint8_t)(c.attrs | st.attrs);
            b->set(x, y, c);
        }
    }
}

/* Clear a region back to blank spaces with the default style. */
static void buf_clear_rect(Buffer *b, Rect r) {
    buf_fill(b, r, ' ', style_def());
}

/* Draw UTF-8 text clipped to [x, x+maxw). Returns cells consumed. */
static int buf_text(Buffer *b, int x, int y, int maxw, const char *s, Style st) {
    if (maxw <= 0 || s == (const char *)0) return 0;
    int col = 0;
    const char *p = s;
    while (*p != 0) {
        uint32_t cp = 0;
        int n = ct_utf8_decode(p, &cp);
        p += n;
        if (cp == '\n') break;
        if (cp == '\t') cp = ' ';
        int cw = ct_cp_width(cp);
        if (col + cw > maxw) break;
        buf_put(b, x + col, y, cp, st);
        col += cw;
    }
    return col;
}

/* Draw text inside a whole Rect with horizontal alignment. */
static int buf_text_align(Buffer *b, Rect area, const char *s, Style st, int align) {
    if (rect_empty(area) || s == (const char *)0) return 0;
    int tw = text_width(s);
    int x = area.x;
    if (tw <= area.w) {
        if (align == 1) x += (area.w - tw) / 2;
        else if (align == 2) x += area.w - tw;
    }
    return buf_text(b, x, area.y, area.x + area.w - x, s, st);
}

/* Draw right-aligned text within maxw. */
static int buf_text_right(Buffer *b, int x, int y, int maxw, const char *s, Style st) {
    int tw = text_width(s);
    if (tw > maxw) return buf_text(b, x, y, maxw, s, st);
    buf_text(b, x + maxw - tw, y, tw, s, st);
    return tw;
}

/* ------------------------------------------------------------------ */
/* Layout: constraint solver                                           */
/* ------------------------------------------------------------------ */

#define ALIGN_LEFT   0
#define ALIGN_CENTER 1
#define ALIGN_RIGHT  2

#define DIR_HORIZONTAL 0
#define DIR_VERTICAL   1

#define CONSTRAINT_LENGTH     0
#define CONSTRAINT_PERCENTAGE 1
#define CONSTRAINT_RATIO      2
#define CONSTRAINT_MIN        3
#define CONSTRAINT_MAX        4
#define CONSTRAINT_FILL       5

#define FLEX_START         0
#define FLEX_END           1
#define FLEX_CENTER        2
#define FLEX_SPACE_BETWEEN 3
#define FLEX_SPACE_AROUND  4
#define FLEX_SPACE_EVENLY  5
#define FLEX_LEGACY        6

#define CT_MAX_CONSTRAINTS 16

typedef struct {
    int kind;
    double a;
    double b;
} Constraint;

static Constraint c_length(int v) { Constraint c; c.kind = CONSTRAINT_LENGTH; c.a = (double)v; c.b = 0.0; return c; }
static Constraint c_percentage(int v) { Constraint c; c.kind = CONSTRAINT_PERCENTAGE; c.a = (double)v; c.b = 0.0; return c; }
static Constraint c_ratio(int a, int b) { Constraint c; c.kind = CONSTRAINT_RATIO; c.a = (double)a; c.b = (double)b; return c; }
static Constraint c_min(int v) { Constraint c; c.kind = CONSTRAINT_MIN; c.a = (double)v; c.b = 0.0; return c; }
static Constraint c_max(int v) { Constraint c; c.kind = CONSTRAINT_MAX; c.a = (double)v; c.b = 0.0; return c; }
static Constraint c_fill(int v) { Constraint c; c.kind = CONSTRAINT_FILL; c.a = (double)v; c.b = 0.0; return c; }

typedef struct {
    Constraint cons[CT_MAX_CONSTRAINTS];
    int count;
    int direction;
    int flex;
    int spacing;
    int horizontal_margin;
    int vertical_margin;
} Layout;

static Layout layout_new(int direction) {
    Layout l;
    l.count = 0;
    l.direction = direction;
    l.flex = FLEX_START;
    l.spacing = 0;
    l.horizontal_margin = 0;
    l.vertical_margin = 0;
    return l;
}

static void layout_add(Layout *l, Constraint c) {
    if (l->count < CT_MAX_CONSTRAINTS) l->cons[l->count++] = c;
}

static int constraint_priority(Constraint c) {
    if (c.kind == CONSTRAINT_MIN) return 5;
    if (c.kind == CONSTRAINT_MAX) return 1;
    if (c.kind == CONSTRAINT_LENGTH) return 4;
    if (c.kind == CONSTRAINT_PERCENTAGE) return 3;
    if (c.kind == CONSTRAINT_RATIO) return 2;
    return 0;
}

static double constraint_weight(Constraint c, int flex) {
    if (c.kind == CONSTRAINT_FILL) return c.a == 0.0 ? 0.000001 : c.a;
    if (c.kind == CONSTRAINT_MIN && flex != FLEX_LEGACY) return 1.0;
    return 0.0;
}

static int ct_round(double x) {
    if (x <= 0.0) return 0;
    return (int)(x + 0.5);
}

/* Allocate strongest requests first, keep fractional boundaries until the
 * final pass so adjacent items share the same rounded edge. */
static int layout_split(const Layout *l, Rect area, Rect *out, int max_out) {
    if (l->count <= 0 || max_out <= 0) return 0;
    Rect a = rect_inner(area, l->horizontal_margin, l->vertical_margin);
    int n = l->count;
    if (n > max_out) n = max_out;
    if (n > CT_MAX_CONSTRAINTS) n = CT_MAX_CONSTRAINTS;
    int horizontal = l->direction == DIR_HORIZONTAL;
    double size = (double)(horizontal ? a.w : a.h);
    if (size < 0.0) size = 0.0;
    double gap = (double)l->spacing;
    double gaps = (double)(n - 1);
    if (gaps > 0.0 && gap * gaps > size) gap = size / gaps;
    if (gap < -size) gap = -size;
    double edge = 0.0;
    if (l->flex == FLEX_SPACE_AROUND || l->flex == FLEX_SPACE_EVENLY) {
        double factor = l->flex == FLEX_SPACE_AROUND ? 2.0 : 1.0;
        double m = size / (2.0 + factor * gaps);
        edge = gap < 0.0 ? 0.0 : (gap > m ? m : gap);
        gap = edge * factor;
    }
    double left = size - gap * gaps - edge * 2.0;
    if (left < 0.0) left = 0.0;
    double lengths[CT_MAX_CONSTRAINTS];
    for (int i = 0; i < n; i++) lengths[i] = 0.0;

    for (int p = 0; p < 5; p++) {
        int want = 5 - p;
        double total = 0.0;
        int count = 0;
        for (int i = 0; i < n; i++) {
            Constraint c = l->cons[i];
            if (constraint_priority(c) != want) continue;
            double v = 0.0;
            if (c.kind == CONSTRAINT_PERCENTAGE) v = size * c.a / 100.0;
            else if (c.kind == CONSTRAINT_RATIO) v = size * c.a / (c.b < 1.0 ? 1.0 : c.b);
            else if (c.kind == CONSTRAINT_LENGTH || c.kind == CONSTRAINT_MIN || c.kind == CONSTRAINT_MAX) v = c.a;
            lengths[i] = v;
            total += v;
            count++;
        }
        if (total > left && count > 0) {
            if (l->flex == FLEX_LEGACY) {
                for (int i = 0; i < n; i++) {
                    if (constraint_priority(l->cons[i]) != want) continue;
                    if (lengths[i] > left) lengths[i] = left;
                    left -= lengths[i];
                    if (left < 0.0) left = 0.0;
                }
                continue;
            }
            if (n == 3 && count == 3 && lengths[0] > lengths[1] && lengths[2] > lengths[1]) {
                double d0 = lengths[0] - lengths[1];
                double d1 = total - left;
                double reduction = d0 < d1 ? d0 : d1;
                lengths[0] -= reduction;
                total -= reduction;
                if (total <= left + 0.000001) { left = 0.0; continue; }
            }
            double original[CT_MAX_CONSTRAINTS];
            for (int i = 0; i < n; i++) original[i] = lengths[i];
            double room = left;
            int remaining = count;
            while (remaining > 0) {
                double cap = room / (double)remaining;
                int next = 0;
                room = left;
                for (int i = 0; i < n; i++) {
                    if (constraint_priority(l->cons[i]) != want) continue;
                    if (original[i] >= cap) { lengths[i] = cap; next++; }
                    else { lengths[i] = original[i]; room -= lengths[i]; }
                }
                if (next == remaining) break;
                remaining = next;
            }
            left = 0.0;
        } else {
            left -= total;
        }
    }

    double pool = left;
    double units = 0.0;
    double weights[CT_MAX_CONSTRAINTS];
    for (int i = 0; i < n; i++) {
        double w = constraint_weight(l->cons[i], l->flex);
        weights[i] = w;
        if (w > 0.0) { units += w; pool += lengths[i]; }
    }
    while (units > 0.0) {
        double scale = pool / units;
        int frozen = 0;
        for (int i = 0; i < n; i++) {
            if (weights[i] > 0.0 && lengths[i] > scale * weights[i]) {
                pool -= lengths[i];
                units -= weights[i];
                weights[i] = 0.0;
                frozen = 1;
            }
        }
        if (!frozen) {
            for (int i = 0; i < n; i++) {
                if (weights[i] > 0.0) lengths[i] = scale * weights[i];
            }
            left = 0.0;
            break;
        }
    }

    double pos = edge;
    int flex = l->flex;
    if (flex == FLEX_END) pos = left;
    else if (flex == FLEX_CENTER) pos = left / 2.0;
    else if (flex == FLEX_SPACE_BETWEEN) {
        if (n > 1) gap += left / gaps;
        else lengths[0] += left;
    } else if (flex == FLEX_SPACE_EVENLY) {
        pos += left / (double)(n + 1);
        gap = pos;
    } else if (flex == FLEX_SPACE_AROUND) {
        pos += left / (double)(2 * n);
        gap = 2.0 * pos;
    } else if (flex == FLEX_LEGACY) {
        int idx = 0;
        int weakest = 7;
        for (int i = 0; i < n; i++) {
            int rank;
            if (l->cons[i].kind == CONSTRAINT_MAX) rank = 6;
            else if (l->cons[i].kind == CONSTRAINT_MIN) rank = 1;
            else rank = constraint_priority(l->cons[i]);
            if (rank <= weakest) { idx = i; weakest = rank; }
        }
        lengths[idx] += left;
    }

    int produced = 0;
    for (int i = 0; i < n; i++) {
        int start = ct_round(pos);
        pos += lengths[i];
        int end = ct_round(pos);
        int len = end - start;
        if (len < 0) len = 0;
        Rect r;
        if (horizontal) r = rect_make(a.x + start, a.y, len, a.h);
        else r = rect_make(a.x, a.y + start, a.w, len);
        out[produced++] = rect_intersect(r, a);
        pos += gap;
    }
    return produced;
}

/* ------------------------------------------------------------------ */
/* Shared widget helpers                                               */
/* ------------------------------------------------------------------ */

static Style wt_plain(void) { return style_def(); }
static Style wt_dim(void) { return style_fg(CT_DGRAY); }
static Style wt_title(void) { return style_make(CT_LBLUE, CT_DEFAULT, ATTR_BOLD); }

/* ------------------------------------------------------------------ */
/* Block                                                               */
/* ------------------------------------------------------------------ */

#define BORDER_TOP    1
#define BORDER_RIGHT  2
#define BORDER_BOTTOM 4
#define BORDER_LEFT   8
#define BORDER_ALL    15

#define BORDER_PLAIN  0
#define BORDER_ROUNDED 1
#define BORDER_THICK  2
#define BORDER_DOUBLE 3

typedef struct {
    const char *title;
    Style style;
    Style border_style;
    Style title_style;
    int borders;
    int border_type;
    int title_alignment;
    int pad_left;
    int pad_right;
    int pad_top;
    int pad_bottom;
} Block;

typedef struct {
    uint32_t tl, tr, bl, br, h, v;
} BorderGlyphs;

static void border_glyphs(int type, BorderGlyphs *g) {
    if (type == BORDER_ROUNDED) {
        g->tl = 0x256Du; g->tr = 0x256Eu; g->bl = 0x2570u; g->br = 0x256Fu;
        g->h = 0x2500u; g->v = 0x2502u;
    } else if (type == BORDER_THICK) {
        g->tl = 0x250Fu; g->tr = 0x2513u; g->bl = 0x2517u; g->br = 0x251Bu;
        g->h = 0x2501u; g->v = 0x2503u;
    } else if (type == BORDER_DOUBLE) {
        g->tl = 0x2554u; g->tr = 0x2557u; g->bl = 0x255Au; g->br = 0x255Du;
        g->h = 0x2550u; g->v = 0x2551u;
    } else {
        g->tl = 0x250Cu; g->tr = 0x2510u; g->bl = 0x2514u; g->br = 0x2518u;
        g->h = 0x2500u; g->v = 0x2502u;
    }
}

static Block block_make(const char *title, Style border_style) {
    Block blk;
    blk.title = title;
    blk.style = style_def();
    blk.border_style = border_style;
    blk.title_style = wt_title();
    blk.borders = BORDER_ALL;
    blk.border_type = BORDER_PLAIN;
    blk.title_alignment = ALIGN_LEFT;
    blk.pad_left = 0;
    blk.pad_right = 0;
    blk.pad_top = 0;
    blk.pad_bottom = 0;
    return blk;
}

static int bit_on(int bits, int mask) {
    return (bits & mask) != 0 ? 1 : 0;
}

static Rect block_inner(Rect area, const Block *blk) {
    int l = blk->pad_left + bit_on(blk->borders, BORDER_LEFT);
    int r = blk->pad_right + bit_on(blk->borders, BORDER_RIGHT);
    int top_reserved = bit_on(blk->borders, BORDER_TOP);
    if (blk->title != (const char *)0 && blk->title[0] != 0) top_reserved = 1;
    int t = blk->pad_top + top_reserved;
    int b = blk->pad_bottom + bit_on(blk->borders, BORDER_BOTTOM);
    if (l > area.w) l = area.w;
    if (r > area.w) r = area.w;
    if (t > area.h) t = area.h;
    if (b > area.h) b = area.h;
    int nw = area.w - l - r;
    int nh = area.h - t - b;
    if (nw < 0) nw = 0;
    if (nh < 0) nh = 0;
    return rect_make(area.x + l, area.y + t, nw, nh);
}

static Rect block_render(Buffer *b, Rect area, const Block *blk) {
    Rect r = rect_intersect(area, buf_area(b));
    if (rect_empty(r)) return rect_make(area.x, area.y, 0, 0);
    buf_fill(b, r, ' ', blk->style);
    BorderGlyphs g;
    border_glyphs(blk->border_type, &g);
    int sides = blk->borders;
    if (sides != 0) {
        for (int y = r.y; y < rect_bottom(r); y++) {
            for (int x = r.x; x < rect_right(r); x++) {
                int on_t = (y == r.y) && bit_on(sides, BORDER_TOP);
                int on_b = (y == rect_bottom(r) - 1) && bit_on(sides, BORDER_BOTTOM);
                int on_l = (x == r.x) && bit_on(sides, BORDER_LEFT);
                int on_r = (x == rect_right(r) - 1) && bit_on(sides, BORDER_RIGHT);
                if (!(on_t || on_b || on_l || on_r)) continue;
                uint32_t cp;
                if (r.h == 1 && r.w == 1) cp = on_t ? g.tl : (on_l ? g.v : g.h);
                else if (on_t && on_l) cp = g.tl;
                else if (on_t && on_r) cp = g.tr;
                else if (on_b && on_l) cp = g.bl;
                else if (on_b && on_r) cp = g.br;
                else if (on_t || on_b) cp = g.h;
                else cp = g.v;
                buf_put(b, x, y, cp, blk->border_style);
            }
        }
    }
    if (blk->title != (const char *)0 && blk->title[0] != 0 && r.h >= 1) {
        int lx = r.x + bit_on(sides, BORDER_LEFT);
        int rx = r.x + r.w - bit_on(sides, BORDER_RIGHT);
        if (rx > lx) {
            Rect ta = rect_make(lx, r.y, rx - lx, 1);
            buf_text_align(b, ta, blk->title, blk->title_style, blk->title_alignment);
        }
    }
    return block_inner(r, blk);
}

/* ------------------------------------------------------------------ */
/* Paragraph                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *text;
    Style style;
    int alignment;
    int wrap;
    int scroll;
} Paragraph;

static Paragraph paragraph_make(const char *text, Style st, int wrap, int align) {
    Paragraph p;
    p.text = text;
    p.style = st;
    p.alignment = align;
    p.wrap = wrap;
    p.scroll = 0;
    return p;
}

/* Fit as many bytes of s[0..len) as fit in maxw columns. Returns bytes used
 * and writes the column width to *used_w. When wrap is set, prefer the last
 * space boundary. */
static int paragraph_fit(const char *s, int len, int maxw, int wrap, int *used_w) {
    int i = 0;
    int w = 0;
    int last_space = -1;
    int last_space_w = 0;
    if (maxw <= 0) { *used_w = 0; return 0; }
    while (i < len && s[i] != 0) {
        uint32_t cp = 0;
        int n = ct_utf8_decode(s + i, &cp);
        if (cp == '\n' || cp == '\r') break;
        if (cp == '\t') cp = ' ';
        int cw = ct_cp_width(cp);
        if (w + cw > maxw) break;
        if (cp == ' ') { last_space = i; last_space_w = w; }
        w += cw;
        i += n;
    }
    if (i < len && s[i] != 0 && s[i] != '\n' && s[i] != '\r' && wrap && last_space > 0) {
        i = last_space;
        w = last_space_w;
    }
    *used_w = w;
    return i;
}

static void paragraph_render(Buffer *b, Rect area, const Paragraph *p) {
    if (p == (const Paragraph *)0 || p->text == (const char *)0) return;
    if (rect_empty(area)) return;
    buf_fill(b, area, ' ', p->style);
    int row = 0;
    const char *s = p->text;
    while (*s != 0) {
        const char *eol = strchr(s, '\n');
        int line_len = eol != (const char *)0 ? (int)(eol - s) : (int)strlen(s);
        int pos = 0;
        if (line_len == 0) {
            row++;
        } else {
            while (pos < line_len) {
                int seg_w = 0;
                int fit = paragraph_fit(s + pos, line_len - pos, area.w, p->wrap, &seg_w);
                if (fit <= 0) {
                    /* single glyph wider than the area: consume it clipped */
                    uint32_t cp = 0;
                    fit = ct_utf8_decode(s + pos, &cp);
                    if (fit <= 0) fit = 1;
                    seg_w = 1;
                }
                if (row >= p->scroll) {
                    int yy = area.y + (row - p->scroll);
                    if (yy >= rect_bottom(area)) break;
                    int tx = area.x;
                    if (p->alignment == ALIGN_CENTER) tx += (area.w - seg_w) / 2;
                    else if (p->alignment == ALIGN_RIGHT) tx += area.w - seg_w;
                    if (tx < area.x) tx = area.x;
                    char tmp[1024];
                    int n = fit < 1023 ? fit : 1023;
                    memcpy(tmp, s + pos, (size_t)n);
                    tmp[n] = 0;
                    buf_text(b, tx, yy, rect_right(area) - tx, tmp, p->style);
                }
                row++;
                pos += fit;
                if (p->wrap) {
                    while (pos < line_len && s[pos] == ' ') pos++;
                } else {
                    break;
                }
            }
        }
        if (row >= p->scroll + area.h) break;
        if (eol == (const char *)0) break;
        s = eol + 1;
    }
}

/* ------------------------------------------------------------------ */
/* List + ListState                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    int selected; /* -1 when nothing is selected */
    int offset;
    int column;
} ListState;

static void list_state_init(ListState *s) {
    s->selected = -1;
    s->offset = 0;
    s->column = -1;
}

static void list_state_select(ListState *s, int idx) {
    s->selected = idx;
    if (idx < 0) s->offset = 0;
}

static void list_state_next(ListState *s) {
    if (s->selected < 0) s->selected = 0;
    else if (s->selected < 1000000) s->selected++;
}

static void list_state_previous(ListState *s) {
    if (s->selected > 0) s->selected--;
}

static void list_state_first(ListState *s) { s->selected = 0; }

static void list_state_last(ListState *s) { s->selected = 1000000; }

static void list_state_scroll(ListState *s, int delta) {
    int v = s->selected < 0 ? 0 : s->selected;
    v += delta;
    if (v < 0) v = 0;
    s->selected = v;
}

typedef struct {
    const char *const *items;
    int count;
    Style style;
    Style highlight_style;
    const char *highlight_symbol;
    int highlight_spacing; /* 0 always, 1 when selected, 2 never */
    int show_index;
} ListWidget;

static void list_widget_init(ListWidget *w) {
    w->items = (const char *const *)0;
    w->count = 0;
    w->style = style_def();
    w->highlight_style = style_mods(ATTR_REVERSED);
    w->highlight_symbol = "▸ ";
    w->highlight_spacing = 1;
    w->show_index = 0;
}

static void list_render(Buffer *b, Rect area, const ListWidget *w, ListState *st) {
    if (rect_empty(area) || w->count <= 0) return;
    buf_fill(b, area, ' ', w->style);
    if (st->selected >= w->count) st->selected = w->count - 1;
    if (st->selected < -1) st->selected = -1;
    if (st->selected >= 0) {
        if (st->selected < st->offset) st->offset = st->selected;
        if (st->selected >= st->offset + area.h) st->offset = st->selected - area.h + 1;
    }
    int max_off = w->count > area.h ? w->count - area.h : 0;
    if (st->offset > max_off) st->offset = max_off;
    if (st->offset < 0) st->offset = 0;

    const char *sym = w->highlight_symbol != (const char *)0 ? w->highlight_symbol : "";
    int prefix = text_width(sym);
    if (w->highlight_spacing == 2 || (w->highlight_spacing == 1 && st->selected < 0)) prefix = 0;
    if (prefix > area.w) prefix = area.w;

    for (int row = 0; row < area.h; row++) {
        int idx = st->offset + row;
        if (idx >= w->count) break;
        int selected = idx == st->selected;
        Rect rr = rect_row(area, row);
        if (selected) buf_fill(b, rr, ' ', w->highlight_style);
        Style s = selected ? style_patch(w->style, w->highlight_style) : w->style;
        if (prefix > 0 && selected) buf_text(b, rr.x, rr.y, prefix, sym, s);
        char line[512];
        if (w->show_index) snprintf(line, sizeof(line), "%2d %s", idx + 1, w->items[idx]);
        else snprintf(line, sizeof(line), "%s", w->items[idx]);
        buf_text(b, rr.x + prefix, rr.y, rr.w - prefix, line, s);
    }
}

/* ------------------------------------------------------------------ */
/* Table + TableState                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
    int selected; /* row, -1 when nothing is selected */
    int offset;
    int column;   /* -1 when no column is selected */
} TableState;

static void table_state_init(TableState *s) {
    s->selected = -1;
    s->offset = 0;
    s->column = -1;
}

static void table_state_select(TableState *s, int row, int col) {
    s->selected = row;
    s->column = col;
    if (row < 0) s->offset = 0;
}

static void table_state_next(TableState *s) {
    if (s->selected < 0) s->selected = 0;
    else if (s->selected < 1000000) s->selected++;
}

static void table_state_previous(TableState *s) {
    if (s->selected > 0) s->selected--;
}

static void table_state_scroll(TableState *s, int rows) {
    int v = s->selected < 0 ? 0 : s->selected;
    v += rows;
    if (v < 0) v = 0;
    s->selected = v;
}

typedef struct {
    const char *const *headers;
    int ncols;
    const char *const *cells;
    int nrows;
    Constraint widths[8];
    int nwidths;
    Style style;
    Style header_style;
    Style row_highlight_style;
    Style column_highlight_style;
    Style cell_highlight_style;
    const char *highlight_symbol;
    int highlight_spacing;
    int column_spacing;
} TableWidget;

static void table_widget_init(TableWidget *w) {
    w->headers = (const char *const *)0;
    w->ncols = 0;
    w->cells = (const char *const *)0;
    w->nrows = 0;
    w->nwidths = 0;
    w->style = style_def();
    w->header_style = style_mods(ATTR_BOLD);
    w->row_highlight_style = style_mods(ATTR_REVERSED);
    w->column_highlight_style = style_def();
    w->cell_highlight_style = style_def();
    w->highlight_symbol = "▸ ";
    w->highlight_spacing = 1;
    w->column_spacing = 1;
}

static void table_render(Buffer *b, Rect area, const TableWidget *t, TableState *st) {
    if (rect_empty(area) || t->ncols <= 0) return;
    buf_fill(b, area, ' ', t->style);
    if (t->nrows <= 0) {
        st->selected = -1;
        st->offset = 0;
        st->column = -1;
        return;
    }
    if (st->selected >= t->nrows) st->selected = t->nrows - 1;
    if (st->selected < -1) st->selected = -1;
    if (st->column >= t->ncols) st->column = t->ncols - 1;
    if (st->column < -1) st->column = -1;

    const char *sym = t->highlight_symbol != (const char *)0 ? t->highlight_symbol : "";
    int prefix = text_width(sym);
    if (t->highlight_spacing == 2 || (t->highlight_spacing == 1 && st->selected < 0)) prefix = 0;
    if (prefix > area.w) prefix = area.w;

    Layout l = layout_new(DIR_HORIZONTAL);
    l.spacing = t->column_spacing;
    if (t->nwidths > 0) {
        for (int i = 0; i < t->nwidths && i < t->ncols; i++) layout_add(&l, t->widths[i]);
        for (int i = t->nwidths; i < t->ncols; i++) layout_add(&l, c_fill(1));
    } else {
        int w = area.w / t->ncols;
        for (int i = 0; i < t->ncols; i++) layout_add(&l, c_length(w));
    }
    Rect cols[8];
    int nc = layout_split(&l, rect_make(area.x + prefix, area.y, area.w - prefix, 1), cols, 8);
    if (nc > t->ncols) nc = t->ncols;

    int top = area.y;
    if (t->headers != (const char *const *)0) {
        for (int c = 0; c < nc; c++) {
            const char *h = t->headers[c];
            if (h == (const char *)0) h = "";
            buf_text(b, cols[c].x, top, cols[c].w, h, t->header_style);
        }
        top++;
    }
    int avail = rect_bottom(area) - top;
    if (avail <= 0) return;

    if (st->selected >= 0) {
        if (st->selected < st->offset) st->offset = st->selected;
        if (st->selected >= st->offset + avail) st->offset = st->selected - avail + 1;
    }
    int max_off = t->nrows > avail ? t->nrows - avail : 0;
    if (st->offset > max_off) st->offset = max_off;
    if (st->offset < 0) st->offset = 0;

    for (int row = 0; row < avail; row++) {
        int idx = st->offset + row;
        if (idx >= t->nrows) break;
        int y = top + row;
        int selected = idx == st->selected;
        Style s = selected ? style_patch(t->style, t->row_highlight_style) : t->style;
        if (selected) {
            buf_fill(b, rect_make(area.x, y, area.w, 1), ' ', t->row_highlight_style);
            if (prefix > 0) buf_text(b, area.x, y, prefix, sym, s);
        }
        for (int c = 0; c < nc; c++) {
            const char *cell = t->cells[idx * t->ncols + c];
            if (cell == (const char *)0) cell = "";
            buf_text(b, cols[c].x, y, cols[c].w, cell, s);
        }
    }

    if (st->column >= 0 && st->column < nc) {
        Rect band = rect_make(cols[st->column].x, top, cols[st->column].w, avail);
        buf_paint(b, band, t->column_highlight_style);
        if (st->selected >= st->offset && st->selected < st->offset + avail) {
            int y = top + (st->selected - st->offset);
            buf_paint(b, rect_make(band.x, y, band.w, 1), t->cell_highlight_style);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Tabs                                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *const *titles;
    int count;
    int selected; /* -1 when nothing is selected */
    const char *divider;
    const char *left;
    const char *right;
    Style style;
    Style highlight_style;
} Tabs;

static void tabs_init(Tabs *t) {
    t->titles = (const char *const *)0;
    t->count = 0;
    t->selected = 0;
    t->divider = "│";
    t->left = " ";
    t->right = " ";
    t->style = style_def();
    t->highlight_style = style_mods(ATTR_REVERSED);
}

static void tabs_render(Buffer *b, Rect area, const Tabs *t) {
    if (rect_empty(area) || t->count <= 0) return;
    buf_fill(b, area, ' ', t->style);
    int x = area.x;
    int right = rect_right(area);
    for (int i = 0; i < t->count; i++) {
        if (i > 0) x += buf_text(b, x, area.y, right - x, t->divider ? t->divider : "│", t->style);
        x += buf_text(b, x, area.y, right - x, t->left ? t->left : " ", t->style);
        if (x >= right) break;
        const char *title = t->titles[i] ? t->titles[i] : "";
        int tw = text_width(title);
        int w = tw < right - x ? tw : right - x;
        if (w < 0) w = 0;
        buf_text(b, x, area.y, w, title, t->style);
        if (t->selected == i) buf_paint(b, rect_make(x, area.y, w, 1), t->highlight_style);
        x += w;
        if (x >= right) break;
        x += buf_text(b, x, area.y, right - x, t->right ? t->right : " ", t->style);
        if (x >= right) break;
    }
}

/* ------------------------------------------------------------------ */
/* Gauge                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    double ratio;
    Style style;
    Style gauge_style;
    const char *label;
    Style label_style;
    int unicode;
} Gauge;

static uint32_t block_symbol(int level) {
    if (level <= 0) return ' ';
    if (level >= 8) return 0x2588u;
    return (uint32_t)(0x2590 - level);
}

static Gauge gauge_make(double ratio, const char *label) {
    Gauge g;
    g.ratio = ratio;
    g.style = style_def();
    g.gauge_style = style_def();
    g.label = label;
    g.label_style = style_make(CT_DEFAULT, CT_DEFAULT, 0);
    g.unicode = 0;
    return g;
}

static void gauge_render(Buffer *b, Rect area, const Gauge *g) {
    Rect a = rect_intersect(area, buf_area(b));
    if (rect_empty(a)) return;
    double ratio = g->ratio;
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    char lbuf[64];
    const char *label = g->label;
    if (label == (const char *)0) {
        snprintf(lbuf, sizeof(lbuf), "%d%%", (int)(ratio * 100.0 + 0.5));
        label = lbuf;
    }
    Style base = style_patch(g->style, g->gauge_style);
    buf_fill(b, a, ' ', base);
    uint8_t fgc = base.fg;
    uint8_t bgc = base.bg;
    double fill = (double)a.w * ratio;
    int n = g->unicode ? (int)fill : (int)(fill + 0.5);
    if (n < 0) n = 0;
    if (n > a.w) n = a.w;
    for (int y = a.y; y < rect_bottom(a); y++) {
        for (int x = 0; x < n; x++) buf_put(b, a.x + x, y, 0x2588u, style_make(fgc, bgc, 0));
        if (g->unicode && n < a.w) {
            int frac = (int)((fill - (double)n) * 8.0 + 0.5);
            if (frac > 0) buf_put(b, a.x + n, y, block_symbol(frac), style_make(fgc, bgc, 0));
        }
    }
    int lw = text_width(label);
    if (lw > a.w) lw = a.w;
    int lx = a.x + (a.w - lw) / 2;
    int ly = a.y + a.h / 2;
    for (int i = 0; i < lw; i++) {
        if (lx + i >= a.x && lx + i < rect_right(a))
            buf_put(b, lx + i, ly, ' ', style_make(bgc, fgc, 0));
    }
    buf_text(b, lx, ly, lw, label, g->label_style);
}

/* ------------------------------------------------------------------ */
/* BarChart                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    long value;
    const char *label;
    const char *display;
    Style style;
    Style value_style;
} Bar;

typedef struct {
    const Bar *bars;
    int count;
    const char *label;
    int alignment;
} BarGroup;

typedef struct {
    BarGroup groups[4];
    int ngroups;
    Style style;
    Style bar_style;
    Style value_style;
    Style label_style;
    int direction;
    int bar_width;
    int bar_gap;
    int group_gap;
    long maximum;
} BarChart;

static void bar_set(Bar *bar, const char *label, long value, Style style) {
    bar->value = value;
    bar->label = label;
    bar->display = (const char *)0;
    bar->style = style;
    bar->value_style = style_def();
}

static void barchart_init(BarChart *c) {
    c->ngroups = 0;
    c->style = style_def();
    c->bar_style = style_def();
    c->value_style = style_def();
    c->label_style = style_fg(CT_DGRAY);
    c->direction = DIR_VERTICAL;
    c->bar_width = 1;
    c->bar_gap = 1;
    c->group_gap = 0;
    c->maximum = 0;
}

static int scale_ticks(long v, long peak, int size) {
    if (peak <= 0 || size <= 0) return 0;
    if (v < 0) v = 0;
    if (v > peak) v = peak;
    int t = (int)((double)v * 8.0 * (double)size / (double)peak + 0.5);
    if (t < 0) t = 0;
    if (t > size * 8) t = size * 8;
    return t;
}

static uint32_t bar_symbol(int level) {
    static const uint32_t ticks[9] = {' ', 0x2581u, 0x2582u, 0x2583u, 0x2584u,
                                      0x2585u, 0x2586u, 0x2587u, 0x2588u};
    if (level < 0) level = 0;
    if (level > 8) level = 8;
    return ticks[level];
}

static void barchart_render(Buffer *b, Rect area, const BarChart *c) {
    Rect a = rect_intersect(area, buf_area(b));
    if (rect_empty(a) || c->bar_width <= 0) return;
    buf_fill(b, a, ' ', c->style);
    long peak = 1;
    int label_size = 0;
    int has_group_label = 0;
    for (int gi = 0; gi < c->ngroups; gi++) {
        const BarGroup *g = &c->groups[gi];
        if (g->label != (const char *)0 && g->label[0] != 0) has_group_label = 1;
        for (int bi = 0; bi < g->count; bi++) {
            int lw = text_width(g->bars[bi].label);
            if (lw > label_size) label_size = lw;
            if (g->bars[bi].value > peak) peak = g->bars[bi].value;
        }
    }
    if (c->maximum > 0) peak = c->maximum;
    if (peak < 1) peak = 1;
    int step = c->bar_width + c->bar_gap;
    if (step <= 0) step = 1;

    if (c->direction == DIR_HORIZONTAL) {
        int margin = label_size == 0 ? 0 : label_size + 1;
        int pos = 0;
        for (int gi = 0; gi < c->ngroups; gi++) {
            const BarGroup *g = &c->groups[gi];
            if (g->count <= 0) continue;
            int avail = a.h - pos;
            if (avail <= 0) break;
            int maxb = (avail + c->bar_gap) / step;
            int cnt = g->count < maxb ? g->count : maxb;
            if (cnt <= 0) break;
            for (int bi = 0; bi < cnt; bi++) {
                const Bar *bar = &g->bars[bi];
                Rect r = rect_make(a.x, a.y + pos, a.w, c->bar_width);
                Style st = style_patch(c->bar_style, bar->style);
                int size = r.w - margin;
                int len = 0;
                if (size > 0) {
                    len = scale_ticks(bar->value, peak, size) / 8;
                    for (int y = r.y; y < rect_bottom(r); y++) {
                        for (int i = 0; i < len; i++) buf_put(b, r.x + margin + i, y, 0x2588u, st);
                    }
                }
                int ymid = r.y + r.h / 2;
                if (bar->label != (const char *)0 && margin > 0) {
                    buf_text(b, r.x, ymid, margin - 1 < 0 ? 0 : margin - 1, bar->label, c->label_style);
                }
                if (size > 0) {
                    char vbuf[32];
                    const char *val = bar->display;
                    if (val == (const char *)0) {
                        snprintf(vbuf, sizeof(vbuf), "%ld", bar->value);
                        val = vbuf;
                    }
                    buf_text(b, r.x + margin, ymid, size, val, st);
                    int vw = text_width(val);
                    if (vw > len) vw = len;
                    if (vw > 0) buf_paint(b, rect_make(r.x + margin, ymid, vw, 1), style_patch(c->value_style, bar->value_style));
                }
                pos += step;
            }
            if (has_group_label && g->label != (const char *)0 && g->label[0] != 0 && c->group_gap > 0) {
                int y = a.y + pos - c->bar_gap;
                if (y >= a.y && y < rect_bottom(a)) {
                    Rect lr = rect_make(a.x + margin, y, a.w - margin, 1);
                    buf_text_align(b, lr, g->label, c->label_style, g->alignment);
                }
            }
            pos += c->group_gap;
        }
        return;
    }

    int labels = (label_size > 0 && a.h > 1) ? 1 : 0;
    int group_labels = (has_group_label && a.h > labels + 1) ? 1 : 0;
    int height = a.h - labels - group_labels;
    if (height < 1) height = 1;
    int pos = 0;
    for (int gi = 0; gi < c->ngroups; gi++) {
        const BarGroup *g = &c->groups[gi];
        if (g->count <= 0) continue;
        int avail = a.w - pos;
        if (avail <= 0) break;
        int maxb = (avail + c->bar_gap) / step;
        int cnt = g->count < maxb ? g->count : maxb;
        if (cnt <= 0) break;
        int start = pos;
        for (int bi = 0; bi < cnt; bi++) {
            const Bar *bar = &g->bars[bi];
            Rect r = rect_make(a.x + pos, a.y, c->bar_width, height);
            int ticks = scale_ticks(bar->value, peak, r.h);
            Style st = style_patch(c->bar_style, bar->style);
            for (int row = 0; row < r.h; row++) {
                int lvl = ticks - row * 8;
                if (lvl < 0) lvl = 0;
                if (lvl > 8) lvl = 8;
                uint32_t cp = bar_symbol(lvl);
                for (int x = r.x; x < rect_right(r); x++)
                    buf_put(b, x, r.y + r.h - 1 - row, cp, st);
            }
            if (bar->value > 0) {
                char vbuf[32];
                const char *val = bar->display;
                if (val == (const char *)0) {
                    snprintf(vbuf, sizeof(vbuf), "%ld", bar->value);
                    val = vbuf;
                }
                int vw = text_width(val);
                if (vw < r.w || (vw == r.w && ticks >= 8)) {
                    Rect vr = rect_make(r.x, r.y + r.h - 1, r.w, 1);
                    buf_text_align(b, vr, val, style_patch(c->value_style, bar->value_style), ALIGN_CENTER);
                }
            }
            if (labels && bar->label != (const char *)0) {
                Rect lr = rect_make(r.x, r.y + r.h, r.w, 1);
                buf_text_align(b, lr, bar->label, c->label_style, ALIGN_CENTER);
            }
            pos += step;
        }
        if (group_labels && g->label != (const char *)0 && g->label[0] != 0) {
            Rect lr = rect_make(a.x + start, rect_bottom(a) - 1, cnt * step - c->bar_gap, 1);
            if (lr.w > 0) buf_text_align(b, lr, g->label, c->label_style, g->alignment);
        }
        pos += c->group_gap;
    }
}

/* ------------------------------------------------------------------ */
/* Sparkline                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    const double *values;
    int count;
    double maximum;
    Style style;
    int rtl;
} Sparkline;

static Sparkline sparkline_make(const double *values, int count, Style st) {
    Sparkline s;
    s.values = values;
    s.count = count;
    s.maximum = 0.0;
    s.style = st;
    s.rtl = 0;
    return s;
}

static void sparkline_render(Buffer *b, Rect area, const Sparkline *s) {
    Rect a = rect_intersect(area, buf_area(b));
    if (rect_empty(a) || s->count <= 0) return;
    buf_fill(b, a, ' ', s->style);
    double peak = s->maximum;
    if (peak <= 0.0) {
        for (int i = 0; i < s->count; i++) {
            if (s->values[i] > peak) peak = s->values[i];
        }
    }
    if (peak <= 0.0) peak = 1.0;
    static const uint32_t ticks[9] = {' ', 0x2581u, 0x2582u, 0x2583u, 0x2584u,
                                      0x2585u, 0x2586u, 0x2587u, 0x2588u};
    int cols = s->count < a.w ? s->count : a.w;
    for (int i = 0; i < cols; i++) {
        int x = s->rtl ? rect_right(a) - 1 - i : a.x + i;
        double v = s->values[i];
        if (v < 0.0) v = 0.0;
        int t = (int)(v / peak * (double)(a.h * 8) + 0.5);
        if (t > a.h * 8) t = a.h * 8;
        for (int dy = 0; dy < a.h; dy++) {
            int lvl = t - dy * 8;
            if (lvl < 1) break;
            if (lvl > 8) lvl = 8;
            buf_put(b, x, rect_bottom(a) - 1 - dy, ticks[lvl], s->style);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Scrollbar                                                           */
/* ------------------------------------------------------------------ */

#define SCROLLBAR_VERTICAL_RIGHT   0
#define SCROLLBAR_VERTICAL_LEFT    1
#define SCROLLBAR_HORIZONTAL_TOP   2
#define SCROLLBAR_HORIZONTAL_BOTTOM 3

typedef struct {
    const char *symbol;
    Style style;
} Span;

typedef struct {
    int length;
    int position;
    int viewport;
} ScrollbarState;

typedef struct {
    int orientation;
    Span begin;
    Span end;
    Span thumb;
    Span track;
} Scrollbar;

static Span span_make(const char *symbol, Style st) {
    Span s;
    s.symbol = symbol;
    s.style = st;
    return s;
}

static void scrollbar_init(Scrollbar *s) {
    s->orientation = SCROLLBAR_VERTICAL_RIGHT;
    s->begin = span_make("▲", style_def());
    s->end = span_make("▼", style_def());
    s->thumb = span_make("█", style_def());
    s->track = span_make("║", style_def());
}

static void scrollbar_state_next(ScrollbarState *s) {
    if (s->position < s->length - 1) s->position++;
}

static void scrollbar_state_previous(ScrollbarState *s) {
    if (s->position > 0) s->position--;
}

static void scrollbar_render(Buffer *b, Rect area, const Scrollbar *s, const ScrollbarState *st) {
    Rect a = rect_intersect(area, buf_area(b));
    if (rect_empty(a) || st->length <= 0) return;
    int vertical = s->orientation == SCROLLBAR_VERTICAL_LEFT || s->orientation == SCROLLBAR_VERTICAL_RIGHT;
    int size = vertical ? a.h : a.w;
    int first = text_width(s->begin.symbol);
    int track_cells = size - first - text_width(s->end.symbol);
    if (track_cells <= 0) return;
    int viewport = st->viewport == 0 ? size : st->viewport;
    int range = st->length - 1 + viewport;
    if (range < 1) range = 1;
    int len = (viewport * track_cells + range / 2) / range;
    if (len < 1) len = 1;
    if (len > track_cells) len = track_cells;
    int pos = st->position < 0 ? 0 : (st->position > st->length - 1 ? st->length - 1 : st->position);
    int start = first + (pos * track_cells + range / 2) / range;
    int max_start = first + track_cells - len;
    if (start > max_start) start = max_start;
    for (int i = 0; i < size; i++) {
        int x, y;
        if (vertical) {
            x = s->orientation == SCROLLBAR_VERTICAL_LEFT ? a.x : rect_right(a) - 1;
            y = a.y + i;
        } else {
            y = s->orientation == SCROLLBAR_HORIZONTAL_TOP ? a.y : rect_bottom(a) - 1;
            x = a.x + i;
        }
        const Span *part;
        if (i < first) part = &s->begin;
        else if (i >= first + track_cells) part = &s->end;
        else if (i >= start && i < start + len) part = &s->thumb;
        else part = &s->track;
        if (part->symbol != (const char *)0 && part->symbol[0] != 0)
            buf_text(b, x, y, 1, part->symbol, part->style);
    }
}

/* ------------------------------------------------------------------ */
/* Clear / Spacer                                                      */
/* ------------------------------------------------------------------ */

static void clear_render(Buffer *b, Rect area) {
    Rect a = rect_intersect(area, buf_area(b));
    if (rect_empty(a)) return;
    buf_clear_rect(b, a);
}

static void spacer_render(Buffer *b, Rect area, Style st) {
    Rect a = rect_intersect(area, buf_area(b));
    if (rect_empty(a)) return;
    buf_fill(b, a, ' ', st);
}

/* ------------------------------------------------------------------ */
/* ANSI writer (diff + full)                                           */
/* ------------------------------------------------------------------ */

static void ct_emit_sgr(Out *o, Style s) {
    o->append("\x1b[0");
    if (s.attrs & ATTR_BOLD) o->append(";1");
    if (s.attrs & ATTR_DIM) o->append(";2");
    if (s.attrs & ATTR_ITALIC) o->append(";3");
    if (s.attrs & ATTR_UNDERLINED) o->append(";4");
    if (s.attrs & ATTR_REVERSED) o->append(";7");
    if (s.fg != CT_DEFAULT) {
        if (s.fg < 8) o->printf(";%d", 30 + s.fg);
        else o->printf(";%d", 90 + (s.fg - 8));
    }
    if (s.bg != CT_DEFAULT) {
        if (s.bg < 8) o->printf(";%d", 40 + s.bg);
        else o->printf(";%d", 100 + (s.bg - 8));
    }
    o->append("m");
}

static int ct_style_eq(Style a, Style b) {
    return a.fg == b.fg && a.bg == b.bg && a.attrs == b.attrs;
}

static int ct_cell_eq(Cell a, Cell b) {
    return a.cp == b.cp && a.fg == b.fg && a.bg == b.bg && a.attrs == b.attrs;
}

static void ct_cell_style(Cell c, Style *out) {
    out->fg = c.fg;
    out->bg = c.bg;
    out->attrs = c.attrs;
}

/* Emit only cells that differ from `prev` (or all cells when has_prev is 0).
 * Consecutive changed cells in a row with the same style are coalesced. */
static void ct_diff(Buffer *prev, Buffer *cur, Out *out, int has_prev) {
    Style cur_st = style_def();
    ct_emit_sgr(out, cur_st);
    for (int y = 0; y < cur->height(); y++) {
        int x = 0;
        while (x < cur->width()) {
            Cell c = cur->get(x, y);
            if (has_prev && ct_cell_eq(c, prev->get(x, y))) {
                x++;
                continue;
            }
            if (c.cp == 0) { /* continuation cell of a wide glyph already emitted */
                x++;
                continue;
            }
            out->printf("\x1b[%d;%dH", y + 1, x + 1);
            Style want;
            ct_cell_style(c, &want);
            if (!ct_style_eq(want, cur_st)) {
                ct_emit_sgr(out, want);
                cur_st = want;
            }
            out->append_cp(c.cp);
            x++;
            while (x < cur->width()) {
                Cell n = cur->get(x, y);
                if (has_prev && ct_cell_eq(n, prev->get(x, y))) break;
                if (n.cp == 0) break;
                Style ns;
                ct_cell_style(n, &ns);
                if (!ct_style_eq(ns, cur_st)) break;
                out->append_cp(n.cp);
                x++;
            }
        }
    }
    out->append("\x1b[0m");
}

static void ct_full(Buffer *cur, Out *out) {
    ct_diff(cur, cur, out, 0);
}

/* Plain-text dump of a frame (trailing spaces trimmed, rows separated by \n). */
static void ct_dump_plain(Buffer *b, Out *out) {
    for (int y = 0; y < b->height(); y++) {
        int last = b->width() - 1;
        while (last >= 0) {
            uint32_t cp = b->get(last, y).cp;
            if (cp != ' ' && cp != 0) break;
            last--;
        }
        for (int x = 0; x <= last; x++) {
            uint32_t cp = b->get(x, y).cp;
            if (cp != 0) out->append_cp(cp);
        }
        out->append("\n");
    }
}

/* ------------------------------------------------------------------ */
/* Backends + Terminal                                                 */
/* ------------------------------------------------------------------ */

#define BACKEND_ANSI 0
#define BACKEND_TEST 1

/* ANSI backend: present a frame as a diff against the previous frame. */
static void ansi_backend_present(Buffer *prev, Buffer *cur, Out *out, int full) {
    if (full) {
        out->append("\x1b[2J\x1b[H");
        ct_diff(cur, cur, out, 0);
    } else {
        ct_diff(prev, cur, out, 1);
    }
}

/* Test backend: copy the frame into a screen buffer. */
static void test_backend_present(Buffer *screen, Buffer *frame) {
    int w = screen->width() < frame->width() ? screen->width() : frame->width();
    int h = screen->height() < frame->height() ? screen->height() : frame->height();
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            screen->set(x, y, frame->get(x, y));
}

class Terminal {
    Buffer *buf_a;
    Buffer *buf_b;
    Buffer *screen;
    Buffer *prev;
    Buffer *cur;
    int w;
    int h;
    int backend;
    int full;
    int frames;

    Terminal() {
        this->buf_a = (Buffer *)0;
        this->buf_b = (Buffer *)0;
        this->screen = (Buffer *)0;
        this->prev = (Buffer *)0;
        this->cur = (Buffer *)0;
        this->w = 0;
        this->h = 0;
        this->backend = BACKEND_ANSI;
        this->full = 1;
        this->frames = 0;
    }

    int init(Buffer *a, Buffer *b, Buffer *scr, int ww, int hh, int bk) {
        if (a == (Buffer *)0 || b == (Buffer *)0) return -1;
        if (Buffer_init(a, ww, hh) != 0) return -1;
        if (Buffer_init(b, ww, hh) != 0) return -1;
        if (bk == BACKEND_TEST && scr != (Buffer *)0) {
            if (Buffer_init(scr, ww, hh) != 0) return -1;
        }
        this->buf_a = a;
        this->buf_b = b;
        this->screen = scr;
        this->prev = a;
        this->cur = b;
        this->w = ww;
        this->h = hh;
        this->backend = bk;
        this->full = 1;
        this->frames = 0;
        return 0;
    }

    int resize(int ww, int hh) {
        if (ww == this->w && hh == this->h) return 0;
        if (this->buf_a == (Buffer *)0 || this->buf_b == (Buffer *)0) return -1;
        if (Buffer_init(this->buf_a, ww, hh) != 0) return -1;
        if (Buffer_init(this->buf_b, ww, hh) != 0) return -1;
        if (this->backend == BACKEND_TEST && this->screen != (Buffer *)0) Buffer_init(this->screen, ww, hh);
        this->prev = this->buf_a;
        this->cur = this->buf_b;
        this->w = ww;
        this->h = hh;
        this->full = 1;
        return 0;
    }

    Buffer *frame(void) {
        this->cur->clear();
        return this->cur;
    }

    void present(Out *out) {
        if (this->backend == BACKEND_TEST && this->screen != (Buffer *)0) {
            test_backend_present(this->screen, this->cur);
        } else {
            ansi_backend_present(this->prev, this->cur, out, this->full);
        }
        Buffer *tmp = this->prev;
        this->prev = this->cur;
        this->cur = tmp;
        this->full = 0;
        this->frames++;
    }

    void invalidate(void) {
        this->full = 1;
    }

    Buffer *output(void) {
        return this->screen;
    }

    int frame_count(void) {
        return this->frames;
    }
};

/* ------------------------------------------------------------------ */
/* Events                                                              */
/* ------------------------------------------------------------------ */

#define KEY_MOD_SHIFT   1
#define KEY_MOD_ALT     2
#define KEY_MOD_CONTROL 4
#define KEY_MOD_SUPER   8

enum {
    KEY_CHAR = 0, KEY_ENTER, KEY_TAB, KEY_BACKTAB, KEY_BACKSPACE, KEY_ESC,
    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END,
    KEY_PAGEUP, KEY_PAGEDOWN, KEY_DELETE, KEY_INSERT,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8,
    KEY_F9, KEY_F10, KEY_F11, KEY_F12, KEY_UNKNOWN
};

typedef struct {
    int code;
    uint32_t ch;
    int mods;
} KeyEvent;

enum {
    MOUSE_DOWN = 0, MOUSE_UP, MOUSE_DRAG, MOUSE_MOVED,
    MOUSE_SCROLL_UP, MOUSE_SCROLL_DOWN, MOUSE_SCROLL_LEFT, MOUSE_SCROLL_RIGHT
};

typedef struct {
    int kind;
    int button;
    int x;
    int y;
    int mods;
} MouseEvent;

enum { EVENT_KEY = 0, EVENT_MOUSE, EVENT_RESIZE, EVENT_TICK, EVENT_FOCUS, EVENT_PASTE };

typedef struct {
    int kind;
    KeyEvent key;
    MouseEvent mouse;
    Rect resize;
    int focus;
    char paste[256];
} Event;

static KeyEvent key_event_make(int code, uint32_t ch, int mods) {
    KeyEvent k;
    k.code = code;
    k.ch = ch;
    k.mods = mods;
    return k;
}

static int csi_mods(int param) {
    int m = param - 1;
    int out = 0;
    if (m & 1) out |= KEY_MOD_SHIFT;
    if (m & 2) out |= KEY_MOD_ALT;
    if (m & 4) out |= KEY_MOD_CONTROL;
    if (m & 8) out |= KEY_MOD_SUPER;
    return out;
}

static int decode_utf8_avail(const unsigned char *s, size_t avail, uint32_t *cp_out, int *used) {
    unsigned char c = s[0];
    int need;
    if (c < 0x80u) { *cp_out = c; *used = 1; return 1; }
    else if ((c & 0xE0u) == 0xC0u) need = 2;
    else if ((c & 0xF0u) == 0xE0u) need = 3;
    else if ((c & 0xF8u) == 0xF0u) need = 4;
    else { *cp_out = '?'; *used = 1; return 1; }
    if (avail < (size_t)need) return 0;
    uint32_t cp = 0;
    int n = ct_utf8_decode((const char *)s, &cp);
    *cp_out = cp;
    *used = n;
    return 1;
}

static int event_key_special(Event *ev, int code, int mods) {
    ev->kind = EVENT_KEY;
    ev->key = key_event_make(code, 0, mods);
    return 1;
}

/* Decode complete terminal events from `input`. Returns the number of events
 * written and stores the number of bytes consumed in *consumed; any trailing
 * incomplete escape sequence is left unconsumed for the next call. */
static int event_decode(const char *input, size_t len, Event *out, int max_out, size_t *consumed) {
    size_t i = 0;
    int count = 0;
    while (i < len && count < max_out) {
        unsigned char c = (unsigned char)input[i];
        Event ev;
        memset(&ev, 0, sizeof(ev));
        if (c == 0x1b) {
            if (i + 1 >= len) {
                ev.kind = EVENT_KEY;
                ev.key = key_event_make(KEY_ESC, 0, 0);
                out[count++] = ev;
                i++;
                continue;
            }
            unsigned char n1 = (unsigned char)input[i + 1];
            if (n1 == '[') {
                size_t j = i + 2;
                size_t pstart = j;
                while (j < len && (unsigned char)input[j] >= 0x30 && (unsigned char)input[j] <= 0x3F) j++;
                size_t pend = j;
                while (j < len && (unsigned char)input[j] >= 0x20 && (unsigned char)input[j] <= 0x2F) j++;
                if (j >= len) break; /* incomplete CSI */
                unsigned char fin = (unsigned char)input[j];
                char params[128];
                size_t plen = pend - pstart;
                if (plen > 127) plen = 127;
                memcpy(params, input + pstart, plen);
                params[plen] = 0;

                if (fin == '~' && strcmp(params, "200") == 0) {
                    size_t body = j + 1;
                    size_t k = body;
                    int found = 0;
                    while (k + 6 <= len) {
                        if (input[k] == 0x1b && input[k + 1] == '[' && input[k + 2] == '2' &&
                            input[k + 3] == '0' && input[k + 4] == '1' && input[k + 5] == '~') {
                            found = 1;
                            break;
                        }
                        k++;
                    }
                    if (!found) break; /* incomplete paste */
                    ev.kind = EVENT_PASTE;
                    size_t pay = k - body;
                    if (pay > sizeof(ev.paste) - 1) pay = sizeof(ev.paste) - 1;
                    memcpy(ev.paste, input + body, pay);
                    ev.paste[pay] = 0;
                    out[count++] = ev;
                    i = k + 6;
                    continue;
                }

                if (fin == 'M' || fin == 'm') {
                    if (plen > 0 && params[0] == '<') {
                        int b = 0, x = 0, y = 0;
                        char *p = params + 1;
                        b = (int)strtol(p, &p, 10);
                        if (*p == ';') p++;
                        x = (int)strtol(p, &p, 10);
                        if (*p == ';') p++;
                        y = (int)strtol(p, &p, 10);
                        int button = b & 3;
                        int mods = 0;
                        if (b & 4) mods |= KEY_MOD_SHIFT;
                        if (b & 8) mods |= KEY_MOD_ALT;
                        if (b & 16) mods |= KEY_MOD_CONTROL;
                        int kind;
                        if (b & 64) {
                            kind = button == 0 ? MOUSE_SCROLL_UP : button == 1 ? MOUSE_SCROLL_DOWN :
                                   button == 2 ? MOUSE_SCROLL_LEFT : MOUSE_SCROLL_RIGHT;
                            button = -1;
                        } else if (fin == 'm') {
                            kind = MOUSE_UP;
                        } else if (b & 32) {
                            kind = button == 3 ? MOUSE_MOVED : MOUSE_DRAG;
                        } else if (button == 3) {
                            kind = MOUSE_UP;
                        } else {
                            kind = MOUSE_DOWN;
                        }
                        ev.kind = EVENT_MOUSE;
                        ev.mouse.kind = kind;
                        ev.mouse.button = button;
                        ev.mouse.x = x - 1;
                        ev.mouse.y = y - 1;
                        ev.mouse.mods = mods;
                        out[count++] = ev;
                    }
                    i = j + 1;
                    continue;
                }

                int mods = 0;
                char *semi = strchr(params, ';');
                if (semi != (char *)0) mods = csi_mods((int)strtol(semi + 1, (char **)0, 10));

                int handled = 0;
                if (fin == 'A' || fin == 'B' || fin == 'C' || fin == 'D') {
                    int code = fin == 'A' ? KEY_UP : fin == 'B' ? KEY_DOWN : fin == 'C' ? KEY_RIGHT : KEY_LEFT;
                    event_key_special(&ev, code, mods);
                    handled = 1;
                } else if (fin == 'H' || fin == 'F') {
                    event_key_special(&ev, fin == 'H' ? KEY_HOME : KEY_END, mods);
                    handled = 1;
                } else if (fin == 'Z') {
                    event_key_special(&ev, KEY_BACKTAB, mods | KEY_MOD_SHIFT);
                    handled = 1;
                } else if (fin == 'I') {
                    ev.kind = EVENT_FOCUS;
                    ev.focus = 1;
                    handled = 1;
                } else if (fin == 'O') {
                    ev.kind = EVENT_FOCUS;
                    ev.focus = 0;
                    handled = 1;
                } else if (fin == 'P' || fin == 'Q' || fin == 'R' || fin == 'S') {
                    event_key_special(&ev, KEY_F1 + (fin - 'P'), mods);
                    handled = 1;
                } else if (fin == '~') {
                    int num = (int)strtol(params, (char **)0, 10);
                    int code = KEY_UNKNOWN;
                    if (num == 1 || num == 7) code = KEY_HOME;
                    else if (num == 4 || num == 8) code = KEY_END;
                    else if (num == 2) code = KEY_INSERT;
                    else if (num == 3) code = KEY_DELETE;
                    else if (num == 5) code = KEY_PAGEUP;
                    else if (num == 6) code = KEY_PAGEDOWN;
                    else if (num == 11) code = KEY_F1;
                    else if (num == 12) code = KEY_F2;
                    else if (num == 13) code = KEY_F3;
                    else if (num == 14) code = KEY_F4;
                    else if (num == 15) code = KEY_F5;
                    else if (num == 17) code = KEY_F6;
                    else if (num == 18) code = KEY_F7;
                    else if (num == 19) code = KEY_F8;
                    else if (num == 20) code = KEY_F9;
                    else if (num == 21) code = KEY_F10;
                    else if (num == 23) code = KEY_F11;
                    else if (num == 24) code = KEY_F12;
                    if (code != KEY_UNKNOWN) {
                        event_key_special(&ev, code, mods);
                        handled = 1;
                    }
                } else if (fin == 'u') {
                    int cpnum = (int)strtol(params, (char **)0, 10);
                    if (cpnum > 0) {
                        ev.kind = EVENT_KEY;
                        ev.key = key_event_make(KEY_CHAR, (uint32_t)cpnum, mods);
                        handled = 1;
                    }
                }
                if (handled) out[count++] = ev;
                i = j + 1;
                continue;
            } else if (n1 == 'O') {
                if (i + 2 >= len) break; /* incomplete SS3 */
                unsigned char ch = (unsigned char)input[i + 2];
                int code = KEY_UNKNOWN;
                if (ch == 'A') code = KEY_UP;
                else if (ch == 'B') code = KEY_DOWN;
                else if (ch == 'C') code = KEY_RIGHT;
                else if (ch == 'D') code = KEY_LEFT;
                else if (ch == 'H') code = KEY_HOME;
                else if (ch == 'F') code = KEY_END;
                else if (ch >= 'P' && ch <= 'S') code = KEY_F1 + (ch - 'P');
                if (code != KEY_UNKNOWN) {
                    ev.kind = EVENT_KEY;
                    ev.key = key_event_make(code, 0, 0);
                    out[count++] = ev;
                }
                i += 3;
                continue;
            } else if (n1 == 0x1b) {
                ev.kind = EVENT_KEY;
                ev.key = key_event_make(KEY_ESC, 0, 0);
                out[count++] = ev;
                i++;
                continue;
            } else {
                uint32_t cp = 0;
                int used = 1;
                if (!decode_utf8_avail((const unsigned char *)(input + i + 1), len - i - 1, &cp, &used))
                    break;
                ev.kind = EVENT_KEY;
                ev.key = key_event_make(KEY_CHAR, cp, KEY_MOD_ALT);
                out[count++] = ev;
                i += 1 + (size_t)used;
                continue;
            }
        }

        if (c == 9) {
            ev.kind = EVENT_KEY;
            ev.key = key_event_make(KEY_TAB, 0, 0);
            out[count++] = ev;
            i++;
            continue;
        }
        if (c == 10 || c == 13) {
            ev.kind = EVENT_KEY;
            ev.key = key_event_make(KEY_ENTER, 0, 0);
            out[count++] = ev;
            i++;
            continue;
        }
        if (c == 127 || c == 8) {
            ev.kind = EVENT_KEY;
            ev.key = key_event_make(KEY_BACKSPACE, 0, 0);
            out[count++] = ev;
            i++;
            continue;
        }
        if (c >= 1 && c <= 26) {
            uint32_t letter = (uint32_t)('a' + (c - 1));
            ev.kind = EVENT_KEY;
            ev.key = key_event_make(KEY_CHAR, letter, KEY_MOD_CONTROL);
            out[count++] = ev;
            i++;
            continue;
        }
        if (c < 0x20) {
            i++;
            continue;
        }
        uint32_t cp = 0;
        int used = 1;
        if (!decode_utf8_avail((const unsigned char *)(input + i), len - i, &cp, &used)) break;
        ev.kind = EVENT_KEY;
        ev.key = key_event_make(KEY_CHAR, cp, 0);
        out[count++] = ev;
        i += (size_t)used;
    }
    if (consumed != (size_t *)0) *consumed = i;
    return count;
}

static const char *key_code_name(int code) {
    if (code == KEY_CHAR) return "Char";
    if (code == KEY_ENTER) return "Enter";
    if (code == KEY_TAB) return "Tab";
    if (code == KEY_BACKTAB) return "BackTab";
    if (code == KEY_BACKSPACE) return "Backspace";
    if (code == KEY_ESC) return "Esc";
    if (code == KEY_UP) return "Up";
    if (code == KEY_DOWN) return "Down";
    if (code == KEY_LEFT) return "Left";
    if (code == KEY_RIGHT) return "Right";
    if (code == KEY_HOME) return "Home";
    if (code == KEY_END) return "End";
    if (code == KEY_PAGEUP) return "PageUp";
    if (code == KEY_PAGEDOWN) return "PageDown";
    if (code == KEY_DELETE) return "Delete";
    if (code == KEY_INSERT) return "Insert";
    if (code >= KEY_F1 && code <= KEY_F12) {
        static const char *const fnames[12] = {"F1", "F2", "F3", "F4", "F5", "F6",
                                               "F7", "F8", "F9", "F10", "F11", "F12"};
        return fnames[code - KEY_F1];
    }
    return "Unknown";
}

static const char *mouse_kind_name(int kind) {
    if (kind == MOUSE_DOWN) return "Down";
    if (kind == MOUSE_UP) return "Up";
    if (kind == MOUSE_DRAG) return "Drag";
    if (kind == MOUSE_MOVED) return "Moved";
    if (kind == MOUSE_SCROLL_UP) return "ScrollUp";
    if (kind == MOUSE_SCROLL_DOWN) return "ScrollDown";
    if (kind == MOUSE_SCROLL_LEFT) return "ScrollLeft";
    if (kind == MOUSE_SCROLL_RIGHT) return "ScrollRight";
    return "Unknown";
}

static void mods_write(int mods, Out *o) {
    if (mods == 0) { o->append("none"); return; }
    int first = 1;
    if (mods & KEY_MOD_SHIFT) { o->append("shift"); first = 0; }
    if (mods & KEY_MOD_ALT) { if (!first) o->append("+"); o->append("alt"); first = 0; }
    if (mods & KEY_MOD_CONTROL) { if (!first) o->append("+"); o->append("ctrl"); first = 0; }
    if (mods & KEY_MOD_SUPER) { if (!first) o->append("+"); o->append("super"); first = 0; }
}

static void event_format(const Event *ev, Out *o) {
    if (ev->kind == EVENT_KEY) {
        if (ev->key.code == KEY_CHAR) {
            char tmp[8];
            int n = ct_utf8_encode(ev->key.ch, tmp);
            tmp[n] = 0;
            o->printf("Key:Char(%s) mods=", tmp);
        } else {
            o->printf("Key:%s mods=", key_code_name(ev->key.code));
        }
        mods_write(ev->key.mods, o);
    } else if (ev->kind == EVENT_MOUSE) {
        o->printf("Mouse:%s button=%d x=%d y=%d mods=", mouse_kind_name(ev->mouse.kind),
                  ev->mouse.button, ev->mouse.x, ev->mouse.y);
        mods_write(ev->mouse.mods, o);
    } else if (ev->kind == EVENT_RESIZE) {
        o->printf("Resize:%dx%d", ev->resize.w, ev->resize.h);
    } else if (ev->kind == EVENT_TICK) {
        o->append("Tick");
    } else if (ev->kind == EVENT_FOCUS) {
        o->printf("Focus:%s", ev->focus ? "on" : "off");
    } else if (ev->kind == EVENT_PASTE) {
        o->printf("Paste:%s", ev->paste);
    }
}

/* ------------------------------------------------------------------ */
/* Terminal guard (RAII)                                               */
/* ------------------------------------------------------------------ */

static volatile sig_atomic_t g_ct_signal = 0;

static void ct_on_signal(int sig) {
    (void)sig;
    g_ct_signal = 1;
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

static void ct_term_size(int *w, int *h) {
    *w = 80;
    *h = 24;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *w = ws.ws_col;
        *h = ws.ws_row;
    }
}

/* ------------------------------------------------------------------ */
/* Demo state and sample data                                          */
/* ------------------------------------------------------------------ */

typedef struct {
    int selected;
    int screen;      /* 0 = dashboard, 1 = widget gallery */
    int paused;
    int tab;         /* gallery tab */
} DemoState;

static void demo_state_init(DemoState *st) {
    memset(st, 0, sizeof(*st));
    st->selected = 0;
    st->screen = 0;
    st->paused = 0;
    st->tab = 0;
}

static const char *const CT_PROC_NAMES[12] = {
    "catatui", "cpsh", "cpip", "uq", "kernel_task", "WindowServer",
    "cfprefsd", "mds_stores", "logd", "dock", "node", "python3"
};
static const char *const CT_PROC_USER[12] = {
    "haseeb", "haseeb", "haseeb", "haseeb", "root", "root",
    "haseeb", "root", "root", "haseeb", "haseeb", "haseeb"
};
static const char *const CT_EVENTS[9] = {
    "tick: frame rendered via ANSI diff",
    "wheel: catatui 0.1.0 installed",
    "net: no sockets opened (offline demo)",
    "fs: /tmp scratch 4.2 MB free",
    "cpu: load average 0.42 -> 0.51",
    "gc: cell arena reused, 0 leaks",
    "input: arrow keys move selection",
    "key: 'p' pauses, 'q' quits",
    "render: 0 full redraws, all diffs"
};

/* Deterministic pseudo-random load value for (seed, frame). */
static double ct_sim(int seed, int frame) {
    double a = (double)(((seed + 1) * 2654435761u) & 0xFFFFu) / 65535.0;
    double b = (double)(((seed + 7) * 40503u + (unsigned)frame * 7919u) & 0xFFFFu) / 65535.0;
    double v = 0.5 + 0.30 * a * __builtin_cos((double)frame * 0.21 + a * 6.28) + 0.20 * b;
    if (v < 0.02) v = 0.02;
    if (v > 0.99) v = 0.99;
    return v;
}

/* ------------------------------------------------------------------ */
/* Dashboard                                                           */
/* ------------------------------------------------------------------ */

static void ct_build_dashboard(Buffer *b, int frame, const DemoState *state) {
    ct_buf_clear(b);
    Rect full = rect_make(0, 0, b->width(), b->height());
    Block root = block_make(" catatui \xC2\xB7 live dashboard ", wt_title());
    Rect inner = block_render(b, full, &root);
    if (inner.w < 24 || inner.h < 5) {
        buf_text(b, inner.x, inner.y, inner.w, "catatui: terminal too small", style_fg(CT_LRED));
        return;
    }

    Layout vl = layout_new(DIR_VERTICAL);
    layout_add(&vl, c_fill(1));
    layout_add(&vl, c_length(1));
    Rect vparts[2];
    layout_split(&vl, inner, vparts, 2);
    Rect body = vparts[0];
    Rect footer = vparts[1];

    Layout bl = layout_new(DIR_VERTICAL);
    if (body.h >= 12) layout_add(&bl, c_length(6));
    else layout_add(&bl, c_percentage(35));
    layout_add(&bl, c_fill(1));
    Rect bparts[2];
    layout_split(&bl, body, bparts, 2);
    Rect top = bparts[0];
    Rect rest = bparts[1];

    Layout th = layout_new(DIR_HORIZONTAL);
    layout_add(&th, c_percentage(50));
    layout_add(&th, c_fill(1));
    Rect tparts[2];
    layout_split(&th, top, tparts, 2);

    /* --- CPU panel --- */
    {
        Block cpu_blk = block_make(" CPU ", wt_dim());
        Rect cpu_in = block_render(b, tparts[0], &cpu_blk);
        if (cpu_in.w >= 4 && cpu_in.h >= 1) {
            Layout cv = layout_new(DIR_VERTICAL);
            layout_add(&cv, c_length(1));
            layout_add(&cv, c_fill(1));
            Rect cp[2];
            layout_split(&cv, cpu_in, cp, 2);
            Gauge g = gauge_make(0.25 + 0.65 * ct_sim(0, frame), "cpu");
            g.gauge_style = style_fg(CT_LGREEN);
            g.label_style = style_make(CT_WHITE, CT_DEFAULT, ATTR_BOLD);
            gauge_render(b, cp[0], &g);
            double vals[64];
            int n = cp[1].w < 64 ? cp[1].w : 64;
            if (n < 1) n = 1;
            for (int i = 0; i < n; i++) vals[i] = ct_sim(11, frame - (n - 1 - i));
            Sparkline sp = sparkline_make(vals, n, style_fg(CT_LCYAN));
            sp.maximum = 1.0;
            sparkline_render(b, cp[1], &sp);
        }
    }
    /* --- Memory panel --- */
    {
        Block mem_blk = block_make(" Memory ", wt_dim());
        Rect mem_in = block_render(b, tparts[1], &mem_blk);
        if (mem_in.w >= 4 && mem_in.h >= 1) {
            Layout mv = layout_new(DIR_VERTICAL);
            layout_add(&mv, c_length(1));
            layout_add(&mv, c_fill(1));
            Rect mp[2];
            layout_split(&mv, mem_in, mp, 2);
            double mem = 0.44 + 0.22 * ct_sim(3, frame / 3);
            Gauge g = gauge_make(mem, "ram");
            g.gauge_style = style_fg(CT_LYELLOW);
            g.label_style = style_make(CT_WHITE, CT_DEFAULT, ATTR_BOLD);
            gauge_render(b, mp[0], &g);
            double vals[64];
            int n = mp[1].w < 64 ? mp[1].w : 64;
            if (n < 1) n = 1;
            for (int i = 0; i < n; i++) vals[i] = ct_sim(23, frame / 2 - (n - 1 - i));
            Sparkline sp = sparkline_make(vals, n, style_fg(CT_LMAGENTA));
            sp.maximum = 1.0;
            sparkline_render(b, mp[1], &sp);
        }
    }

    if (rest.h > 0) {
        Layout rh = layout_new(DIR_HORIZONTAL);
        layout_add(&rh, c_percentage(62));
        layout_add(&rh, c_fill(1));
        Rect rparts[2];
        layout_split(&rh, rest, rparts, 2);

        /* --- Processes table --- */
        {
            Block tb = block_make(" Processes ", wt_dim());
            Rect table_in = block_render(b, rparts[0], &tb);
            static const char *const hdrs[4] = {"PID", "NAME", "USER", "CPU%"};
            const char *cells[48];
            char pids[12][8];
            char cpus[12][8];
            int nrows = 12;
            int avail = table_in.h - 1;
            if (avail < nrows) nrows = avail;
            if (nrows < 0) nrows = 0;
            for (int i = 0; i < nrows; i++) {
                snprintf(pids[i], sizeof(pids[i]), "%d", 1000 + i * 137 + (frame % 7));
                snprintf(cpus[i], sizeof(cpus[i]), "%4.1f", ct_sim(40 + i, frame) * 24.0);
                cells[i * 4 + 0] = pids[i];
                cells[i * 4 + 1] = CT_PROC_NAMES[i];
                cells[i * 4 + 2] = CT_PROC_USER[i];
                cells[i * 4 + 3] = cpus[i];
            }
            TableWidget tw;
            table_widget_init(&tw);
            tw.headers = hdrs;
            tw.ncols = 4;
            tw.cells = cells;
            tw.nrows = nrows;
            tw.widths[0] = c_length(6);
            tw.widths[1] = c_fill(1);
            tw.widths[2] = c_length(8);
            tw.widths[3] = c_length(6);
            tw.nwidths = 4;
            tw.style = wt_plain();
            tw.header_style = style_make(CT_LBLUE, CT_DEFAULT, ATTR_BOLD);
            tw.row_highlight_style = style_make(CT_WHITE, CT_BLUE, ATTR_BOLD);
            tw.highlight_spacing = 2;
            tw.column_spacing = 1;
            TableState ts;
            table_state_init(&ts);
            ts.selected = state->selected % 12;
            if (ts.selected >= nrows) ts.selected = nrows > 0 ? nrows - 1 : -1;
            table_render(b, table_in, &tw, &ts);
        }

        /* --- Events list --- */
        {
            Block eb = block_make(" Events ", wt_dim());
            Rect ev_in = block_render(b, rparts[1], &eb);
            ListWidget lw;
            list_widget_init(&lw);
            lw.items = CT_EVENTS;
            lw.count = 9;
            lw.style = wt_plain();
            lw.highlight_style = style_make(CT_LCYAN, CT_DEFAULT, ATTR_BOLD);
            lw.highlight_symbol = "▸ ";
            lw.highlight_spacing = 1;
            lw.show_index = 0;
            ListState ls;
            list_state_init(&ls);
            ls.selected = state->selected % 9;
            list_render(b, ev_in, &lw, &ls);
        }
    }

    /* footer */
    buf_fill(b, footer, ' ', style_def());
    char fn[200];
    snprintf(fn, sizeof(fn), " frame %04d  |  %s  |  ↑/↓ select  Tab screen  p %s  q quit",
             frame, state->paused ? "PAUSED" : "running", state->paused ? "resume" : "pause");
    buf_text(b, footer.x, footer.y, footer.w, fn, style_fg(CT_DGRAY));
}

/* ------------------------------------------------------------------ */
/* Widget gallery                                                      */
/* ------------------------------------------------------------------ */

static const char *const CT_GALLERY_HEADERS[3] = {"FORMAT", "DIRECTION", "STATUS"};
static const char *const CT_GALLERY_CELLS[12] = {
    "json", "-> yaml", "ok", "yaml", "-> toml", "ok",
    "toml", "-> xml", "ok", "xml", "-> json", "ok"
};

static void ct_build_gallery(Buffer *b, int frame, const DemoState *state) {
    ct_buf_clear(b);
    Rect full = rect_make(0, 0, b->width(), b->height());
    Block root = block_make(" catatui \xC2\xB7 widget gallery ", wt_title());
    Rect inner = block_render(b, full, &root);
    if (inner.w < 24 || inner.h < 8) {
        buf_text(b, inner.x, inner.y, inner.w, "catatui: terminal too small", style_fg(CT_LRED));
        return;
    }

    Layout vl = layout_new(DIR_VERTICAL);
    layout_add(&vl, c_length(3));
    layout_add(&vl, c_fill(1));
    layout_add(&vl, c_length(1));
    Rect vparts[3];
    layout_split(&vl, inner, vparts, 3);
    Rect tabs_area = vparts[0];
    Rect body = vparts[1];
    Rect footer = vparts[2];

    Block tabs_block = block_make(" Tabs ", wt_dim());
    Rect tabs_in = block_render(b, tabs_area, &tabs_block);
    static const char *const tab_titles[3] = {" Overview ", " Widgets ", " Layout "};
    Tabs tabs;
    tabs_init(&tabs);
    tabs.titles = tab_titles;
    tabs.count = 3;
    tabs.selected = ((state->tab % 3) + 3) % 3;
    tabs.style = style_def();
    tabs.highlight_style = style_make(CT_WHITE, CT_BLUE, ATTR_BOLD);
    tabs.divider = "│";
    tabs.left = " ";
    tabs.right = " ";
    tabs_render(b, tabs_in, &tabs);

    Rect lcol, rcol;
    int wide = body.w >= 60;
    if (wide) {
        Layout bh = layout_new(DIR_HORIZONTAL);
        layout_add(&bh, c_percentage(45));
        layout_add(&bh, c_fill(1));
        Rect cols[2];
        layout_split(&bh, body, cols, 2);
        lcol = cols[0];
        rcol = cols[1];
    } else {
        Layout bv = layout_new(DIR_VERTICAL);
        layout_add(&bv, c_fill(1));
        layout_add(&bv, c_fill(1));
        Rect rows[2];
        layout_split(&bv, body, rows, 2);
        lcol = rows[0];
        rcol = rows[1];
    }

    /* --- Left column: paragraph, list, gauge, sparkline --- */
    Layout lv = layout_new(DIR_VERTICAL);
    layout_add(&lv, c_length(5));
    layout_add(&lv, c_fill(1));
    layout_add(&lv, c_length(3));
    layout_add(&lv, c_length(3));
    Rect lp[4];
    layout_split(&lv, lcol, lp, 4);

    {
        Block pb = block_make(" Paragraph (wrap, center) ", wt_dim());
        Rect pin = block_render(b, lp[0], &pb);
        Paragraph p = paragraph_make(
            "catatui renders styled lines into a flat cell arena, diffs frames and writes "
            "changed cells. Paragraphs wrap words and align left, center or right inside any Rect.",
            style_def(), 1, ALIGN_CENTER);
        paragraph_render(b, pin, &p);
    }
    {
        Block lb = block_make(" List (stateful) ", wt_dim());
        Rect lin = block_render(b, lp[1], &lb);
        ListWidget lw;
        list_widget_init(&lw);
        lw.items = CT_PROC_NAMES;
        lw.count = 12;
        lw.style = style_def();
        lw.highlight_style = style_make(CT_WHITE, CT_BLUE, ATTR_BOLD);
        lw.highlight_symbol = "▸ ";
        lw.highlight_spacing = 1;
        lw.show_index = 1;
        ListState ls;
        list_state_init(&ls);
        ls.selected = ((state->selected % 12) + 12) % 12;
        list_render(b, lin, &lw, &ls);
    }
    {
        Block gb = block_make(" Gauge ", wt_dim());
        Rect gin = block_render(b, lp[2], &gb);
        Gauge g = gauge_make(0.42 + 0.5 * ct_sim(5, frame), "disk");
        g.gauge_style = style_fg(CT_LGREEN);
        g.label_style = style_make(CT_WHITE, CT_DEFAULT, ATTR_BOLD);
        gauge_render(b, gin, &g);
    }
    {
        Block sb = block_make(" Sparkline ", wt_dim());
        Rect sin = block_render(b, lp[3], &sb);
        double vals[64];
        int n = sin.w < 64 ? sin.w : 64;
        if (n < 1) n = 1;
        for (int i = 0; i < n; i++) vals[i] = ct_sim(9, frame - (n - 1 - i));
        Sparkline sp = sparkline_make(vals, n, style_fg(CT_LCYAN));
        sp.maximum = 1.0;
        sparkline_render(b, sin, &sp);
    }

    /* --- Right column: block styles, table, barchart, scrollbar --- */
    Layout rv = layout_new(DIR_VERTICAL);
    layout_add(&rv, c_length(5));
    layout_add(&rv, c_fill(1));
    layout_add(&rv, c_length(7));
    layout_add(&rv, c_length(3));
    Rect rp[4];
    layout_split(&rv, rcol, rp, 4);

    {
        Block panel = block_make(" Block styles ", wt_dim());
        Rect bin = block_render(b, rp[0], &panel);
        Layout bh = layout_new(DIR_HORIZONTAL);
        bh.spacing = 1;
        for (int i = 0; i < 4; i++) layout_add(&bh, c_fill(1));
        Rect bc[4];
        layout_split(&bh, bin, bc, 4);
        static const char *const btitles[4] = {"Plain", "Rounded", "Thick", "Double"};
        int balign[4] = {ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT, ALIGN_LEFT};
        for (int i = 0; i < 4; i++) {
            Block mini = block_make(btitles[i], style_fg(CT_DGRAY));
            mini.border_type = i;
            mini.title_alignment = balign[i];
            mini.title_style = style_make(CT_WHITE, CT_DEFAULT, 0);
            block_render(b, bc[i], &mini);
        }
    }
    {
        Block tb = block_make(" Table ", wt_dim());
        Rect tin = block_render(b, rp[1], &tb);
        TableWidget tw;
        table_widget_init(&tw);
        tw.headers = CT_GALLERY_HEADERS;
        tw.ncols = 3;
        tw.cells = CT_GALLERY_CELLS;
        tw.nrows = 4;
        tw.widths[0] = c_length(10);
        tw.widths[1] = c_fill(1);
        tw.widths[2] = c_length(8);
        tw.nwidths = 3;
        tw.style = style_def();
        tw.header_style = style_make(CT_LBLUE, CT_DEFAULT, ATTR_BOLD);
        tw.row_highlight_style = style_make(CT_WHITE, CT_BLUE, ATTR_BOLD);
        tw.highlight_symbol = "▸ ";
        tw.highlight_spacing = 1;
        tw.column_spacing = 1;
        TableState ts;
        table_state_init(&ts);
        ts.selected = ((state->selected % 4) + 4) % 4;
        table_render(b, tin, &tw, &ts);
    }
    {
        Block bb = block_make(" BarChart ", wt_dim());
        Rect bin = block_render(b, rp[2], &bb);
        Bar bars[4];
        bar_set(&bars[0], "Red", 30, style_fg(CT_RED));
        bar_set(&bars[1], "Blue", 20, style_fg(CT_BLUE));
        bar_set(&bars[2], "Green", 15, style_fg(CT_GREEN));
        bar_set(&bars[3], "Yellow", 10, style_fg(CT_YELLOW));
        BarGroup grp;
        grp.bars = bars;
        grp.count = 4;
        grp.label = "";
        grp.alignment = ALIGN_CENTER;
        BarChart bc;
        barchart_init(&bc);
        bc.groups[0] = grp;
        bc.ngroups = 1;
        bc.bar_width = 6;
        bc.bar_gap = 1;
        bc.label_style = style_fg(CT_DGRAY);
        barchart_render(b, bin, &bc);
    }
    {
        Block sbb = block_make(" Scrollbar ", wt_dim());
        Rect sbin = block_render(b, rp[3], &sbb);
        Scrollbar hs;
        scrollbar_init(&hs);
        hs.orientation = SCROLLBAR_HORIZONTAL_BOTTOM;
        ScrollbarState hst;
        hst.length = 40;
        hst.position = 12;
        hst.viewport = 12;
        scrollbar_render(b, sbin, &hs, &hst);
    }

    /* footer */
    buf_fill(b, footer, ' ', style_def());
    char fn[200];
    snprintf(fn, sizeof(fn), " frame %04d  |  ↑/↓ select   Tab screen   p %s   q quit",
             frame, state->paused ? "resume" : "pause");
    buf_text(b, footer.x, footer.y, footer.w, fn, style_fg(CT_DGRAY));
}

/* ------------------------------------------------------------------ */
/* Per-widget demo screens (used by `catatui widget <name>`)           */
/* ------------------------------------------------------------------ */

static void ct_build_widget(Buffer *b, const char *name, int frame) {
    ct_buf_clear(b);
    Rect full = rect_make(0, 0, b->width(), b->height());

    if (strcmp(name, "block") == 0) {
        static const char *const block_titles[4] = {"Plain", "Rounded", "Thick", "Double"};
        int aligns[4] = {ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT, ALIGN_LEFT};
        Layout l = layout_new(DIR_HORIZONTAL);
        l.spacing = 1;
        for (int i = 0; i < 4; i++) layout_add(&l, c_fill(1));
        Rect rs[4];
        layout_split(&l, full, rs, 4);
        for (int i = 0; i < 4; i++) {
            Block blk = block_make(block_titles[i], style_fg(CT_DGRAY));
            blk.border_type = i;
            blk.title_alignment = aligns[i];
            block_render(b, rs[i], &blk);
        }
    } else if (strcmp(name, "paragraph") == 0) {
        static const char *const txt =
            "The quick brown fox jumps over the lazy dog while catatui wraps words "
            "inside a rectangle and aligns each line.";
        Layout l = layout_new(DIR_VERTICAL);
        layout_add(&l, c_fill(1));
        layout_add(&l, c_fill(1));
        layout_add(&l, c_fill(1));
        Rect rs[3];
        layout_split(&l, full, rs, 3);
        for (int i = 0; i < 3; i++) {
            Paragraph p = paragraph_make(txt, style_def(), 1, i);
            paragraph_render(b, rs[i], &p);
        }
    } else if (strcmp(name, "list") == 0) {
        ListWidget lw;
        list_widget_init(&lw);
        lw.items = CT_PROC_NAMES;
        lw.count = 12;
        lw.style = style_def();
        lw.highlight_style = style_make(CT_WHITE, CT_BLUE, ATTR_BOLD);
        lw.highlight_symbol = "▸ ";
        lw.highlight_spacing = 1;
        lw.show_index = 1;
        ListState ls;
        list_state_init(&ls);
        ls.selected = ((frame % 12) + 12) % 12;
        list_render(b, full, &lw, &ls);
    } else if (strcmp(name, "table") == 0) {
        static const char *const hdr[3] = {"PID", "NAME", "USER"};
        static const char *const data[15] = {
            "1000", "catatui", "haseeb",
            "1001", "cpsh", "haseeb",
            "1002", "cpip", "haseeb",
            "1003", "uq", "haseeb",
            "1004", "kernel_task", "root"
        };
        TableWidget tw;
        table_widget_init(&tw);
        tw.headers = hdr;
        tw.ncols = 3;
        tw.cells = data;
        tw.nrows = 5;
        tw.widths[0] = c_length(6);
        tw.widths[1] = c_fill(1);
        tw.widths[2] = c_length(8);
        tw.nwidths = 3;
        tw.style = style_def();
        tw.header_style = style_make(CT_LBLUE, CT_DEFAULT, ATTR_BOLD);
        tw.row_highlight_style = style_make(CT_WHITE, CT_BLUE, ATTR_BOLD);
        tw.highlight_symbol = "▸ ";
        tw.highlight_spacing = 1;
        tw.column_spacing = 1;
        TableState ts;
        table_state_init(&ts);
        ts.selected = ((frame % 5) + 5) % 5;
        table_render(b, full, &tw, &ts);
    } else if (strcmp(name, "tabs") == 0) {
        static const char *const demo_titles[3] = {"One", "Two", "Three"};
        Tabs t;
        tabs_init(&t);
        t.titles = demo_titles;
        t.count = 3;
        t.selected = ((frame % 3) + 3) % 3;
        t.style = style_def();
        t.highlight_style = style_make(CT_WHITE, CT_BLUE, ATTR_BOLD);
        tabs_render(b, full, &t);
    } else if (strcmp(name, "gauge") == 0) {
        double ratios[5] = {0.0, 0.25, 0.5, 0.75, 1.0};
        Gauge g = gauge_make(ratios[((frame % 5) + 5) % 5], "gauge");
        g.gauge_style = style_fg(CT_LGREEN);
        g.label_style = style_make(CT_WHITE, CT_DEFAULT, ATTR_BOLD);
        g.unicode = 0;
        gauge_render(b, full, &g);
    } else if (strcmp(name, "barchart") == 0) {
        Bar bars[4];
        bar_set(&bars[0], "Red", 30, style_fg(CT_RED));
        bar_set(&bars[1], "Blue", 20, style_fg(CT_BLUE));
        bar_set(&bars[2], "Green", 15, style_fg(CT_GREEN));
        bar_set(&bars[3], "Yellow", 10, style_fg(CT_YELLOW));
        BarGroup grp;
        grp.bars = bars;
        grp.count = 4;
        grp.label = "";
        grp.alignment = ALIGN_CENTER;
        BarChart bc;
        barchart_init(&bc);
        bc.groups[0] = grp;
        bc.ngroups = 1;
        bc.bar_width = 6;
        bc.bar_gap = 1;
        bc.label_style = style_fg(CT_DGRAY);
        barchart_render(b, full, &bc);
    } else if (strcmp(name, "sparkline") == 0) {
        double vals[16];
        for (int i = 0; i < 16; i++) vals[i] = (double)((i * 7 + frame * 3) % 11);
        Sparkline sp = sparkline_make(vals, 16, style_fg(CT_LCYAN));
        sp.maximum = 10.0;
        sparkline_render(b, full, &sp);
    } else if (strcmp(name, "scrollbar") == 0) {
        Scrollbar vs;
        scrollbar_init(&vs);
        ScrollbarState st;
        st.length = 20;
        st.position = ((frame % 20) + 20) % 20;
        st.viewport = 5;
        scrollbar_render(b, full, &vs, &st);
        if (full.h > 2) {
            Scrollbar hs;
            scrollbar_init(&hs);
            hs.orientation = SCROLLBAR_HORIZONTAL_BOTTOM;
            ScrollbarState st2;
            st2.length = 40;
            st2.position = 12;
            st2.viewport = 10;
            scrollbar_render(b, rect_make(full.x, full.y + full.h - 1, full.w, 1), &hs, &st2);
        }
    } else if (strcmp(name, "clear") == 0) {
        buf_fill(b, full, '#', style_def());
        clear_render(b, rect_inner(full, 2, 1));
    } else if (strcmp(name, "spacer") == 0) {
        buf_fill(b, full, '#', style_def());
        spacer_render(b, rect_inner(full, 2, 1), style_def());
    }
}

static void ct_render(Buffer *b, int frame, const DemoState *state) {
    if (state->screen == 1) ct_build_gallery(b, frame, state);
    else ct_build_dashboard(b, frame, state);
}

/* ------------------------------------------------------------------ */
/* Interactive loop + event dispatch                                   */
/* ------------------------------------------------------------------ */

#define DEMO_CONTINUE 0
#define DEMO_REDRAW   1
#define DEMO_QUIT     2

static int demo_handle_event(DemoState *st, const Event *ev) {
    if (ev->kind == EVENT_KEY) {
        int code = ev->key.code;
        if (code == KEY_CHAR) {
            uint32_t ch = ev->key.ch;
            if (ev->key.mods & KEY_MOD_CONTROL) {
                if (ch == 'c' || ch == 'd') return DEMO_QUIT;
                return DEMO_CONTINUE;
            }
            if (ch == 'q') return DEMO_QUIT;
            if (ch == 'p') { st->paused = !st->paused; return DEMO_REDRAW; }
            if (ch == 'g') { st->screen = st->screen == 0 ? 1 : 0; return DEMO_REDRAW; }
            if (ch == '1') { st->screen = 0; return DEMO_REDRAW; }
            if (ch == '2') { st->screen = 1; return DEMO_REDRAW; }
            if (ch == 'j') { st->selected = (st->selected + 1) % 12; return DEMO_REDRAW; }
            if (ch == 'k') { st->selected = (st->selected + 11) % 12; return DEMO_REDRAW; }
            if (ch == 'l') { st->tab = (st->tab + 1) % 3; return DEMO_REDRAW; }
            if (ch == 'h') { st->tab = (st->tab + 2) % 3; return DEMO_REDRAW; }
        } else if (code == KEY_TAB || code == KEY_BACKTAB) {
            st->screen = st->screen == 0 ? 1 : 0;
            return DEMO_REDRAW;
        } else if (code == KEY_UP) {
            st->selected = (st->selected + 11) % 12;
            return DEMO_REDRAW;
        } else if (code == KEY_DOWN) {
            st->selected = (st->selected + 1) % 12;
            return DEMO_REDRAW;
        } else if (code == KEY_LEFT) {
            st->tab = (st->tab + 2) % 3;
            return DEMO_REDRAW;
        } else if (code == KEY_RIGHT) {
            st->tab = (st->tab + 1) % 3;
            return DEMO_REDRAW;
        } else if (code == KEY_ESC) {
            return DEMO_QUIT;
        }
    } else if (ev->kind == EVENT_MOUSE) {
        if (ev->mouse.kind == MOUSE_SCROLL_UP) {
            st->selected = (st->selected + 11) % 12;
            return DEMO_REDRAW;
        }
        if (ev->mouse.kind == MOUSE_SCROLL_DOWN) {
            st->selected = (st->selected + 1) % 12;
            return DEMO_REDRAW;
        }
    }
    return DEMO_CONTINUE;
}

static long long ct_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static int ct_interactive(int fps) {
    TermGuard guard = TermGuard();
    if (guard.enter() != 0) {
        fprintf(stderr, "catatui: interactive mode needs a terminal (stdin/stdout is not a tty)\n");
        return 2;
    }
    signal(SIGINT, ct_on_signal);
    signal(SIGTERM, ct_on_signal);
    signal(SIGHUP, ct_on_signal);

    int w = 80, h = 24;
    ct_term_size(&w, &h);
    Buffer buf_a = Buffer();
    Buffer buf_b = Buffer();
    Buffer screen = Buffer();
    Terminal term = Terminal();
    if (term.init(&buf_a, &buf_b, &screen, w, h, BACKEND_ANSI) != 0) return 1;
    Out out = Out();
    DemoState state;
    demo_state_init(&state);
    int frame = 0;
    long long interval = fps > 0 ? 1000LL / fps : 100LL;
    long long next = ct_now_ms();
    int running = 1;
    int dirty = 1;
    int last_screen = state.screen;
    unsigned char inbuf[512];
    size_t inlen = 0;

    while (running && !g_ct_signal) {
        long long now = ct_now_ms();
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
        }

        /* Drain pending input and decode complete events. */
        {
            for (;;) {
                if (inlen >= sizeof(inbuf) - 1) break;
                fd_set rfds;
                FD_ZERO(&rfds);
                FD_SET(STDIN_FILENO, &rfds);
                struct timeval tv0;
                tv0.tv_sec = 0;
                tv0.tv_usec = 0;
                if (select(STDIN_FILENO + 1, &rfds, (fd_set *)0, (fd_set *)0, &tv0) <= 0) break;
                ssize_t n = read(STDIN_FILENO, inbuf + inlen, sizeof(inbuf) - 1 - inlen);
                if (n <= 0) break;
                inlen += (size_t)n;
            }
            if (inlen > 0) {
                Event evs[32];
                size_t consumed = 0;
                int ne = event_decode((const char *)inbuf, inlen, evs, 32, &consumed);
                for (int e = 0; e < ne; e++) {
                    int r = demo_handle_event(&state, &evs[e]);
                    if (r == DEMO_QUIT) { running = 0; break; }
                    if (r == DEMO_REDRAW) dirty = 1;
                }
                if (consumed > 0 && consumed <= inlen) {
                    memmove(inbuf, inbuf + consumed, inlen - consumed);
                    inlen -= consumed;
                }
                if (state.screen != last_screen) {
                    last_screen = state.screen;
                    term.invalidate();
                    dirty = 1;
                }
            }
        }
        if (!running) break;

        now = ct_now_ms();
        if (now >= next) {
            next = now + interval;
            if (!state.paused) {
                frame++;
                dirty = 1;
            }
            int nw = w, nh = h;
            ct_term_size(&nw, &nh);
            if (nw != w || nh != h) {
                w = nw;
                h = nh;
                if (term.resize(w, h) == 0) dirty = 1;
            }
            if (dirty) {
                Buffer *cur = term.frame();
                ct_render(cur, frame, &state);
                out.reset();
                term.present(&out);
                if (out.size() > 0) {
                    ssize_t ignored = write(STDOUT_FILENO, out.cstr(), out.size());
                    (void)ignored;
                }
                dirty = 0;
            }
        }
    }
    buf_a.drop();
    buf_b.drop();
    screen.drop();
    out.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* Bench mode: frames/sec simulated against a full-redraw baseline     */
/* ------------------------------------------------------------------ */

static int ct_bench(int frames, int w, int h, int fps_hint) {
    (void)fps_hint;
    Buffer buf_a = Buffer();
    Buffer buf_b = Buffer();
    if (ct_buf_init(&buf_a, w, h) != 0) return 1;
    if (ct_buf_init(&buf_b, w, h) != 0) return 1;
    Buffer *prev = &buf_a;
    Buffer *cur = &buf_b;
    DemoState state;
    demo_state_init(&state);
    Out diff_out = Out();
    Out full_out = Out();
    Out bench = Out();

    ct_render(prev, 0, &state);

    struct timespec t0, t1, t2;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    size_t diff_bytes = 0;
    for (int i = 1; i <= frames; i++) {
        ct_render(cur, i, &state);
        diff_out.reset();
        ct_diff(prev, cur, &diff_out, 1);
        diff_bytes += diff_out.size();
        Buffer *tmp = prev;
        prev = cur;
        cur = tmp;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    size_t full_bytes = 0;
    for (int i = 1; i <= frames; i++) {
        ct_render(cur, i, &state);
        full_out.reset();
        ct_full(cur, &full_out);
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
    buf_a.drop();
    buf_b.drop();
    diff_out.drop();
    full_out.drop();
    bench.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI helpers                                                         */
/* ------------------------------------------------------------------ */

static const char *CT_USAGE =
    "catatui - terminal UI toolkit in C+\n"
    "\n"
    "Usage:\n"
    "  catatui demo [--fps N]                 interactive live dashboard\n"
    "  catatui snapshot --frame N --width W --height H [--screen dashboard|gallery]\n"
    "                                         render one frame as plain text\n"
    "  catatui ansi --frame N --width W --height H\n"
    "                                         render one frame with ANSI escapes\n"
    "  catatui bench --frames N --width W --height H\n"
    "                                         measure diff writer vs full redraw\n"
    "  catatui layout --width W --height H --constraints \"Length(4),Fill(1)\"\n"
    "                 [--direction h|v] [--spacing N] [--flex NAME] [--margin H,V]\n"
    "                                         run the constraint solver and print rects\n"
    "  catatui events --input STRING          decode key/mouse/resize/paste events\n"
    "  catatui widget NAME --width W --height H [--frame N] [--ansi]\n"
    "                                         render a single widget screen\n"
    "  catatui --help | --version\n";

static int ct_parse_int(const char *s, int *out) {
    if (s == (const char *)0 || s[0] == 0) return -1;
    char *end = nullptr;
    long v = strtol(s, &end, 10);
    if (end == s || *end != 0) return -1;
    if (v < -1000000 || v > 1000000) return -1;
    *out = (int)v;
    return 0;
}

static int parse_flex_name(const char *s) {
    if (strcmp(s, "start") == 0) return FLEX_START;
    if (strcmp(s, "end") == 0) return FLEX_END;
    if (strcmp(s, "center") == 0) return FLEX_CENTER;
    if (strcmp(s, "space-between") == 0) return FLEX_SPACE_BETWEEN;
    if (strcmp(s, "space-around") == 0) return FLEX_SPACE_AROUND;
    if (strcmp(s, "space-evenly") == 0) return FLEX_SPACE_EVENLY;
    if (strcmp(s, "legacy") == 0) return FLEX_LEGACY;
    return -1;
}

static int parse_constraint_token(const char *tok, Constraint *out) {
    while (*tok == ' ') tok++;
    if (strncmp(tok, "Length(", 7) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 7, &end, 10);
        if (end == tok + 7 || *end != ')') return -1;
        *out = c_length((int)v);
        return 0;
    }
    if (strncmp(tok, "Percentage(", 11) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 11, &end, 10);
        if (end == tok + 11 || *end != ')') return -1;
        *out = c_percentage((int)v);
        return 0;
    }
    if (strncmp(tok, "Ratio(", 6) == 0) {
        char *end = nullptr;
        long a = strtol(tok + 6, &end, 10);
        if (end == tok + 6 || *end != ',') return -1;
        const char *p = end + 1;
        long b = strtol(p, &end, 10);
        if (end == p || *end != ')') return -1;
        *out = c_ratio((int)a, (int)b);
        return 0;
    }
    if (strncmp(tok, "Min(", 4) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 4, &end, 10);
        if (end == tok + 4 || *end != ')') return -1;
        *out = c_min((int)v);
        return 0;
    }
    if (strncmp(tok, "Max(", 4) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 4, &end, 10);
        if (end == tok + 4 || *end != ')') return -1;
        *out = c_max((int)v);
        return 0;
    }
    if (strncmp(tok, "Fill(", 5) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 5, &end, 10);
        if (end == tok + 5 || *end != ')') return -1;
        *out = c_fill((int)v);
        return 0;
    }
    return -1;
}

static int parse_constraints_list(const char *s, Layout *l) {
    int depth = 0;
    const char *start = s;
    for (const char *p = s;; p++) {
        if (*p == '(') depth++;
        else if (*p == ')') depth--;
        if ((*p == ',' && depth == 0) || *p == 0) {
            char tok[128];
            size_t n = (size_t)(p - start);
            if (n == 0 || n > 127) return -1;
            memcpy(tok, start, n);
            tok[n] = 0;
            Constraint c;
            if (parse_constraint_token(tok, &c) != 0) return -1;
            layout_add(l, c);
            if (*p == 0) break;
            start = p + 1;
        }
    }
    return 0;
}

static int ct_command_events(int argc, char **argv) {
    const char *input = "";
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
            input = argv[++i];
        } else {
            fprintf(stderr, "catatui: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }
    Event evs[64];
    size_t consumed = 0;
    size_t len = strlen(input);
    int n = event_decode(input, len, evs, 64, &consumed);
    Out o = Out();
    for (int i = 0; i < n; i++) {
        event_format(&evs[i], &o);
        o.append("\n");
    }
    if (consumed < len) {
        o.printf("Incomplete:%zu\n", len - consumed);
    }
    size_t nw = fwrite(o.cstr(), 1, o.size(), stdout);
    (void)nw;
    o.drop();
    return 0;
}

static int ct_command_layout(int argc, char **argv) {
    int w = 80, h = 24;
    int spacing = 0;
    int hmargin = 0, vmargin = 0;
    int dir = DIR_VERTICAL;
    int flex = FLEX_START;
    const char *cons_str = "";
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            if (ct_parse_int(argv[++i], &w) != 0) { fprintf(stderr, "catatui: invalid --width\n"); return 2; }
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            if (ct_parse_int(argv[++i], &h) != 0) { fprintf(stderr, "catatui: invalid --height\n"); return 2; }
        } else if (strcmp(argv[i], "--spacing") == 0 && i + 1 < argc) {
            if (ct_parse_int(argv[++i], &spacing) != 0) { fprintf(stderr, "catatui: invalid --spacing\n"); return 2; }
        } else if (strcmp(argv[i], "--direction") == 0 && i + 1 < argc) {
            const char *d = argv[++i];
            if (d[0] == 'h' || strcmp(d, "horizontal") == 0) dir = DIR_HORIZONTAL;
            else if (d[0] == 'v' || strcmp(d, "vertical") == 0) dir = DIR_VERTICAL;
            else { fprintf(stderr, "catatui: invalid --direction\n"); return 2; }
        } else if (strcmp(argv[i], "--flex") == 0 && i + 1 < argc) {
            flex = parse_flex_name(argv[++i]);
            if (flex < 0) { fprintf(stderr, "catatui: invalid --flex\n"); return 2; }
        } else if (strcmp(argv[i], "--margin") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            const char *comma = strchr(m, ',');
            if (comma == (const char *)0) { fprintf(stderr, "catatui: --margin expects H,V\n"); return 2; }
            char left[32];
            size_t ln = (size_t)(comma - m);
            if (ln >= sizeof(left)) ln = sizeof(left) - 1;
            memcpy(left, m, ln);
            left[ln] = 0;
            if (ct_parse_int(left, &hmargin) != 0 || ct_parse_int(comma + 1, &vmargin) != 0) {
                fprintf(stderr, "catatui: --margin expects H,V\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--constraints") == 0 && i + 1 < argc) {
            cons_str = argv[++i];
        } else {
            fprintf(stderr, "catatui: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }
    if (cons_str[0] == 0) {
        fprintf(stderr, "catatui: layout requires --constraints\n");
        return 2;
    }
    if (w < 1 || h < 1 || w > 400 || h > 200) {
        fprintf(stderr, "catatui: width must be 1..400 and height 1..200\n");
        return 2;
    }
    Layout l = layout_new(dir);
    l.flex = flex;
    l.spacing = spacing;
    l.horizontal_margin = hmargin;
    l.vertical_margin = vmargin;
    if (parse_constraints_list(cons_str, &l) != 0) {
        fprintf(stderr, "catatui: invalid --constraints\n");
        return 2;
    }
    Rect out[CT_MAX_CONSTRAINTS];
    int n = layout_split(&l, rect_make(0, 0, w, h), out, CT_MAX_CONSTRAINTS);
    for (int i = 0; i < n; i++) {
        printf("%d: x=%d y=%d w=%d h=%d\n", i, out[i].x, out[i].y, out[i].w, out[i].h);
    }
    return 0;
}

static int ct_command_widget(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "catatui: widget needs a name\n");
        return 2;
    }
    const char *wname = argv[2];
    int w = 80, h = 24, frame = 0, want_ansi = 0;
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            if (ct_parse_int(argv[++i], &w) != 0) { fprintf(stderr, "catatui: invalid --width\n"); return 2; }
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            if (ct_parse_int(argv[++i], &h) != 0) { fprintf(stderr, "catatui: invalid --height\n"); return 2; }
        } else if (strcmp(argv[i], "--frame") == 0 && i + 1 < argc) {
            if (ct_parse_int(argv[++i], &frame) != 0 || frame < 0) { fprintf(stderr, "catatui: invalid --frame\n"); return 2; }
        } else if (strcmp(argv[i], "--ansi") == 0) {
            want_ansi = 1;
        } else {
            fprintf(stderr, "catatui: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }
    static const char *const names[11] = {
        "block", "paragraph", "list", "table", "tabs", "gauge",
        "barchart", "sparkline", "scrollbar", "clear", "spacer"
    };
    int known = 0;
    for (int i = 0; i < 11; i++) if (strcmp(wname, names[i]) == 0) known = 1;
    if (!known) {
        fprintf(stderr, "catatui: unknown widget '%s'\n", wname);
        return 2;
    }
    if (w < 1 || h < 1 || w > 400 || h > 200) {
        fprintf(stderr, "catatui: width must be 1..400 and height must be 1..200\n");
        return 2;
    }
    Buffer b = Buffer();
    if (ct_buf_init(&b, w, h) != 0) return 1;
    ct_build_widget(&b, wname, frame);
    Out out = Out();
    if (want_ansi) {
        out.append("\x1b[2J\x1b[H");
        ct_full(&b, &out);
    } else {
        ct_dump_plain(&b, &out);
    }
    size_t nw = fwrite(out.cstr(), 1, out.size(), stdout);
    (void)nw;
    out.drop();
    b.drop();
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs(CT_USAGE, stderr);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        fputs(CT_USAGE, stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        puts("catatui 0.1.0");
        return 0;
    }
    if (strcmp(cmd, "demo") == 0) {
        int fps = 10;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
                if (ct_parse_int(argv[++i], &fps) != 0 || fps < 1 || fps > 120) {
                    fprintf(stderr, "catatui: invalid --fps (1..120)\n");
                    return 2;
                }
            } else {
                fprintf(stderr, "catatui: unknown option '%s'\n", argv[i]);
                return 2;
            }
        }
        return ct_interactive(fps);
    }
    if (strcmp(cmd, "layout") == 0) return ct_command_layout(argc, argv);
    if (strcmp(cmd, "events") == 0) return ct_command_events(argc, argv);
    if (strcmp(cmd, "widget") == 0) return ct_command_widget(argc, argv);
    if (strcmp(cmd, "snapshot") == 0 || strcmp(cmd, "ansi") == 0 || strcmp(cmd, "bench") == 0) {
        int frame = 0, w = 80, h = 24, frames = 300;
        int screen = 0;
        int is_bench = strcmp(cmd, "bench") == 0;
        int is_ansi = strcmp(cmd, "ansi") == 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--frame") == 0 && i + 1 < argc) {
                if (ct_parse_int(argv[++i], &frame) != 0 || frame < 0) {
                    fprintf(stderr, "catatui: invalid --frame\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
                if (ct_parse_int(argv[++i], &frames) != 0 || frames < 1) {
                    fprintf(stderr, "catatui: invalid --frames\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
                if (ct_parse_int(argv[++i], &w) != 0) {
                    fprintf(stderr, "catatui: invalid --width\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
                if (ct_parse_int(argv[++i], &h) != 0) {
                    fprintf(stderr, "catatui: invalid --height\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--screen") == 0 && i + 1 < argc) {
                const char *sc = argv[++i];
                if (strcmp(sc, "dashboard") == 0) screen = 0;
                else if (strcmp(sc, "gallery") == 0 || strcmp(sc, "widgets") == 0) screen = 1;
                else {
                    fprintf(stderr, "catatui: unknown screen '%s' (expected dashboard|gallery)\n", sc);
                    return 2;
                }
            } else {
                fprintf(stderr, "catatui: unknown option '%s'\n", argv[i]);
                return 2;
            }
        }
        if (w < 16 || h < 6) {
            fprintf(stderr, "catatui: width must be >= 16 and height >= 6 (got %dx%d)\n", w, h);
            return 2;
        }
        if (w > 400 || h > 200) {
            fprintf(stderr, "catatui: width <= 400 and height <= 200\n");
            return 2;
        }
        if (is_bench) return ct_bench(frames, w, h, 0);
        Buffer b = Buffer();
        if (ct_buf_init(&b, w, h) != 0) return 1;
        DemoState state;
        demo_state_init(&state);
        state.screen = screen;
        ct_render(&b, frame, &state);
        Out out = Out();
        if (is_ansi) {
            out.append("\x1b[2J\x1b[H");
            ct_full(&b, &out);
            size_t nw = fwrite(out.cstr(), 1, out.size(), stdout);
            (void)nw;
        } else {
            ct_dump_plain(&b, &out);
            size_t nw = fwrite(out.cstr(), 1, out.size(), stdout);
            (void)nw;
        }
        out.drop();
        b.drop();
        return 0;
    }
    fprintf(stderr, "catatui: unknown command '%s'\n", cmd);
    fputs(CT_USAGE, stderr);
    return 2;
}
