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
#define ATTR_BOLD        1
#define ATTR_DIM         2
#define ATTR_ITALIC      4
#define ATTR_UNDERLINED  8
#define ATTR_REVERSED    16
#define ATTR_CROSSED_OUT 32
#define ATTR_HIDDEN      64
#define ATTR_SLOW_BLINK  128
#define ATTR_RAPID_BLINK 256

/* Colour: default (terminal), 16-colour ANSI index, 256-colour index or
 * 24-bit RGB — the same surface as Ratatui's Color enum. */
#define COLOR_KIND_DEFAULT 0
#define COLOR_KIND_INDEXED 1
#define COLOR_KIND_RGB     2

class Color {
    uint8_t kind;
    uint8_t index;
    uint8_t r;
    uint8_t g;
    uint8_t b;

    Color() {
        this->kind = COLOR_KIND_DEFAULT;
        this->index = 0;
        this->r = 0;
        this->g = 0;
        this->b = 0;
    }

    Color(int idx) {
        if (idx == CT_DEFAULT) {
            this->kind = COLOR_KIND_DEFAULT;
            this->index = 0;
        } else {
            this->kind = COLOR_KIND_INDEXED;
            this->index = (uint8_t)idx;
        }
        this->r = 0;
        this->g = 0;
        this->b = 0;
    }

    Color(int idx, int forced_indexed) {
        (void)forced_indexed;
        this->kind = COLOR_KIND_INDEXED;
        this->index = (uint8_t)idx;
        this->r = 0;
        this->g = 0;
        this->b = 0;
    }

    Color(int rr, int gg, int bb) {
        this->kind = COLOR_KIND_RGB;
        this->index = 0;
        this->r = (uint8_t)rr;
        this->g = (uint8_t)gg;
        this->b = (uint8_t)bb;
    }

    int is_default(void) {
        return this->kind == COLOR_KIND_DEFAULT;
    }

    int eq(Color o) {
        if (this->kind != o.kind) return 0;
        if (this->kind == COLOR_KIND_DEFAULT) return 1;
        if (this->kind == COLOR_KIND_INDEXED) return this->index == o.index;
        return this->r == o.r && this->g == o.g && this->b == o.b;
    }
};

static int ct_color_is_default(Color c);

class Style {
    Color fg;
    Color bg;
    uint32_t attrs;

    Style() {
        this->fg = Color();
        this->bg = Color();
        this->attrs = 0;
    }

    Style(Color f, Color b, uint32_t a) {
        this->fg = f;
        this->bg = b;
        this->attrs = a;
    }

    Style set_fg(Color c) {
        return Style(c, this->bg, this->attrs);
    }

    Style set_bg(Color c) {
        return Style(this->fg, c, this->attrs);
    }

    Style add_mod(uint32_t mods) {
        return Style(this->fg, this->bg, this->attrs | mods);
    }

    Style remove_mod(uint32_t mods) {
        return Style(this->fg, this->bg, this->attrs & ~mods);
    }

    Style patch(Style over) {
        Color nf = this->fg;
        Color nb = this->bg;
        if (!ct_color_is_default(over.fg)) nf = over.fg;
        if (!ct_color_is_default(over.bg)) nb = over.bg;
        return Style(nf, nb, this->attrs | over.attrs);
    }

    int eq(Style o) {
        return this->fg.eq(o.fg) && this->bg.eq(o.bg) && this->attrs == o.attrs;
    }
};

class Cell {
    uint32_t cp;
    Style style;

    Cell() {
        this->cp = 0;
        this->style = Style();
    }

    Cell(uint32_t c, Style s) {
        this->cp = c;
        this->style = s;
    }

    int eq(Cell o) {
        return this->cp == o.cp && this->style.eq(o.style);
    }
};

class Rect {
    int x;
    int y;
    int w;
    int h;

    Rect() {
        this->x = 0;
        this->y = 0;
        this->w = 0;
        this->h = 0;
    }

    Rect(int xx, int yy, int ww, int hh) {
        this->x = xx;
        this->y = yy;
        this->w = ww < 0 ? 0 : ww;
        this->h = hh < 0 ? 0 : hh;
    }

    int right(void) { return this->x + this->w; }
    int bottom(void) { return this->y + this->h; }
    int area(void) { return this->w * this->h; }
    int empty(void) { return this->w <= 0 || this->h <= 0; }

    int contains(int px, int py) {
        return px >= this->x && py >= this->y && px < this->x + this->w && py < this->y + this->h;
    }

    Rect intersect(Rect o) {
        int x0 = this->x > o.x ? this->x : o.x;
        int y0 = this->y > o.y ? this->y : o.y;
        int tr = this->x + this->w;
        int orr = o.x + o.w;
        int x1 = tr < orr ? tr : orr;
        int tb = this->y + this->h;
        int ob = o.y + o.h;
        int y1 = tb < ob ? tb : ob;
        if (x1 < x0) x1 = x0;
        if (y1 < y0) y1 = y0;
        return Rect(x0, y0, x1 - x0, y1 - y0);
    }

    Rect merge(Rect o) {
        if (this->w <= 0 || this->h <= 0) return o;
        if (o.w <= 0 || o.h <= 0) return Rect(this->x, this->y, this->w, this->h);
        int x0 = this->x < o.x ? this->x : o.x;
        int y0 = this->y < o.y ? this->y : o.y;
        int tr = this->x + this->w;
        int orr = o.x + o.w;
        int x1 = tr > orr ? tr : orr;
        int tb = this->y + this->h;
        int ob = o.y + o.h;
        int y1 = tb > ob ? tb : ob;
        return Rect(x0, y0, x1 - x0, y1 - y0);
    }

    Rect inner(int dx, int dy) {
        if (dx > this->w / 2 || dy > this->h / 2) return Rect(0, 0, 0, 0);
        return Rect(this->x + dx, this->y + dy, this->w - 2 * dx, this->h - 2 * dy);
    }

    Rect centered(int ww, int hh) {
        int cw = ww < this->w ? ww : this->w;
        int ch = hh < this->h ? hh : this->h;
        int cx = this->x + (this->w - cw + 1) / 2;
        int cy = this->y + (this->h - ch + 1) / 2;
        return Rect(cx, cy, cw, ch);
    }

    Rect row(int i) {
        if (i < 0 || i >= this->h) return Rect(this->x, this->bottom(), this->w, 0);
        return Rect(this->x, this->y + i, this->w, 1);
    }

    Rect column(int i) {
        if (i < 0 || i >= this->w) return Rect(this->right(), this->y, 0, this->h);
        return Rect(this->x + i, this->y, 1, this->h);
    }

    Rect offset(int dx, int dy) {
        int nx = this->x + dx;
        int ny = this->y + dy;
        if (nx < 0) nx = 0;
        if (ny < 0) ny = 0;
        return Rect(nx, ny, this->w, this->h);
    }

    Rect clamp(Rect bounds) {
        int ww = this->w < bounds.w ? this->w : bounds.w;
        int hh = this->h < bounds.h ? this->h : bounds.h;
        int nx = this->x;
        if (nx > bounds.x + bounds.w - ww) nx = bounds.x + bounds.w - ww;
        if (nx < bounds.x) nx = bounds.x;
        int ny = this->y;
        if (ny > bounds.y + bounds.h - hh) ny = bounds.y + bounds.h - hh;
        if (ny < bounds.y) ny = bounds.y;
        return Rect(nx, ny, ww, hh);
    }
};

static int ct_rect_empty(Rect r) {
    return r.w <= 0 || r.h <= 0;
}

static int ct_rect_right(Rect r) { return r.x + r.w; }
static int ct_rect_bottom(Rect r) { return r.y + r.h; }
static int ct_rect_area(Rect r) { return r.w * r.h; }

static int ct_rect_contains(Rect r, int px, int py) {
    return px >= r.x && py >= r.y && px < r.x + r.w && py < r.y + r.h;
}

static Rect ct_rect_intersect(Rect a, Rect b) {
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int ar = a.x + a.w;
    int br = b.x + b.w;
    int x1 = ar < br ? ar : br;
    int ab = a.y + a.h;
    int bb = b.y + b.h;
    int y1 = ab < bb ? ab : bb;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    return Rect(x0, y0, x1 - x0, y1 - y0);
}

static Rect ct_rect_merge(Rect a, Rect b) {
    if (a.w <= 0 || a.h <= 0) return Rect(b.x, b.y, b.w, b.h);
    if (b.w <= 0 || b.h <= 0) return Rect(a.x, a.y, a.w, a.h);
    int x0 = a.x < b.x ? a.x : b.x;
    int y0 = a.y < b.y ? a.y : b.y;
    int ar = a.x + a.w;
    int br = b.x + b.w;
    int x1 = ar > br ? ar : br;
    int ab = a.y + a.h;
    int bb = b.y + b.h;
    int y1 = ab > bb ? ab : bb;
    return Rect(x0, y0, x1 - x0, y1 - y0);
}

static Rect ct_rect_inner(Rect r, int dx, int dy) {
    if (dx > r.w / 2 || dy > r.h / 2) return Rect(0, 0, 0, 0);
    return Rect(r.x + dx, r.y + dy, r.w - 2 * dx, r.h - 2 * dy);
}

static Rect ct_rect_centered(Rect r, int ww, int hh) {
    int cw = ww < r.w ? ww : r.w;
    int ch = hh < r.h ? hh : r.h;
    int cx = r.x + (r.w - cw + 1) / 2;
    int cy = r.y + (r.h - ch + 1) / 2;
    return Rect(cx, cy, cw, ch);
}

static Rect ct_rect_row(Rect r, int i) {
    if (i < 0 || i >= r.h) return Rect(r.x, r.y + r.h, r.w, 0);
    return Rect(r.x, r.y + i, r.w, 1);
}

static Rect ct_rect_column(Rect r, int i) {
    if (i < 0 || i >= r.w) return Rect(r.x + r.w, r.y, 0, r.h);
    return Rect(r.x + i, r.y, 1, r.h);
}

static Rect ct_rect_offset(Rect r, int dx, int dy) {
    int nx = r.x + dx;
    int ny = r.y + dy;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    return Rect(nx, ny, r.w, r.h);
}

static Rect ct_rect_clamp(Rect r, Rect bounds) {
    int ww = r.w < bounds.w ? r.w : bounds.w;
    int hh = r.h < bounds.h ? r.h : bounds.h;
    int nx = r.x;
    if (nx > bounds.x + bounds.w - ww) nx = bounds.x + bounds.w - ww;
    if (nx < bounds.x) nx = bounds.x;
    int ny = r.y;
    if (ny > bounds.y + bounds.h - hh) ny = bounds.y + bounds.h - hh;
    if (ny < bounds.y) ny = bounds.y;
    return Rect(nx, ny, ww, hh);
}

static Style ct_style_patch(Style base, Style over) {
    Color nf = base.fg;
    Color nb = base.bg;
    if (over.fg.kind != COLOR_KIND_DEFAULT) nf = over.fg;
    if (over.bg.kind != COLOR_KIND_DEFAULT) nb = over.bg;
    return Style(nf, nb, base.attrs | over.attrs);
}

static int ct_color_is_default(Color c) {
    return c.kind == COLOR_KIND_DEFAULT;
}

static int ct_color_eq(Color a, Color b) {
    if (a.kind != b.kind) return 0;
    if (a.kind == COLOR_KIND_DEFAULT) return 1;
    if (a.kind == COLOR_KIND_INDEXED) return a.index == b.index;
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

static int ct_style_eq_fn(Style a, Style b) {
    return ct_color_eq(a.fg, b.fg) && ct_color_eq(a.bg, b.bg) && a.attrs == b.attrs;
}

static int ct_cell_eq_fn(Cell a, Cell b) {
    return a.cp == b.cp && ct_style_eq_fn(a.style, b.style);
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
        blank.style = Style();
        int n = ww * hh;
        for (int i = 0; i < n; i++) this->cells.push(blank);
        return 0;
    }

    void clear(void) {
        Cell blank;
        blank.cp = ' ';
        blank.style = Style();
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

    Rect area(void) {
        return Rect(0, 0, this->w, this->h);
    }
};

static int ct_utf8_encode(uint32_t cp, char *out);
static int ct_utf8_decode(const char *s, uint32_t *cp_out);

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
        out[0] = (char)(unsigned char)cp;
        return 1;
    } else if (cp < 0x800u) {
        out[0] = (char)(unsigned char)(0xC0u | (cp >> 6));
        out[1] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
        return 2;
    } else if (cp < 0x10000u) {
        out[0] = (char)(unsigned char)(0xE0u | (cp >> 12));
        out[1] = (char)(unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(unsigned char)(0xF0u | (cp >> 18));
    out[1] = (char)(unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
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

#define ALIGN_LEFT   0
#define ALIGN_CENTER 1
#define ALIGN_RIGHT  2

static void buf_put(Buffer *b, int x, int y, uint32_t cp, Style st);

/* ------------------------------------------------------------------ */
/* Text model: Span / Line / Text (Ratatui-style rich text)            */
/* ------------------------------------------------------------------ */

#define TEXT_MAX_SPANS 8
#define TEXT_MAX_LINES 64
#define TEXT_MAX_GLYPHS 2048

class StrList {
    const char *items[512];
    int count;

    StrList() { this->count = 0; }
    void clear(void) { this->count = 0; }
    int length(void) { return this->count; }
    void push(const char *v) {
        if (this->count < 512) { this->items[this->count] = v; this->count++; }
    }
    const char *at(size_t i) { return this->items[i]; }
    void set(size_t i, const char *v) { this->items[i] = v; }
    void drop(void) { this->count = 0; }
};

class IntList {
    int items[512];
    int count;

    IntList() { this->count = 0; }
    void clear(void) { this->count = 0; }
    int length(void) { return this->count; }
    void push(int v) {
        if (this->count < 512) { this->items[this->count] = v; this->count++; }
    }
    int at(size_t i) { return this->items[i]; }
    void set(size_t i, int v) { this->items[i] = v; }
    void drop(void) { this->count = 0; }
};

class U32List {
    uint32_t items[2048];
    int count;

    U32List() { this->count = 0; }
    void clear(void) { this->count = 0; }
    int length(void) { return this->count; }
    void push(uint32_t v) {
        if (this->count < 2048) { this->items[this->count] = v; this->count++; }
    }
    uint32_t at(size_t i) { return this->items[i]; }
    void set(size_t i, uint32_t v) { this->items[i] = v; }
    void drop(void) { this->count = 0; }
};

class CharList {
    char items[512];
    int count;

    CharList() { this->count = 0; this->items[0] = 0; }
    void clear(void) { this->count = 0; this->items[0] = 0; }
    int length(void) { return this->count; }
    void push(char v) {
        if (this->count < 511) { this->items[this->count] = v; this->count++; this->items[this->count] = 0; }
    }
    char at(size_t i) { return this->items[i]; }
    void set(size_t i, char v) { this->items[i] = v; }
    const char *c_str(void) { this->items[this->count] = 0; return this->items; }
    void drop(void) { this->count = 0; this->items[0] = 0; }
};

class DblList {
    double items[512];
    int count;

    DblList() { this->count = 0; }
    void clear(void) { this->count = 0; }
    int length(void) { return this->count; }
    void push(double v) {
        if (this->count < 512) { this->items[this->count] = v; this->count++; }
    }
    double at(size_t i) { return this->items[i]; }
    void set(size_t i, double v) { this->items[i] = v; }
    void drop(void) { this->count = 0; }
};

class LongList {
    long items[512];
    int count;

    LongList() { this->count = 0; }
    void clear(void) { this->count = 0; }
    int length(void) { return this->count; }
    void push(long v) {
        if (this->count < 512) { this->items[this->count] = v; this->count++; }
    }
    long at(size_t i) { return this->items[i]; }
    void set(size_t i, long v) { this->items[i] = v; }
    void drop(void) { this->count = 0; }
};

class StyleList {
    Style items[2048];
    int count;

    StyleList() { this->count = 0; }
    void clear(void) { this->count = 0; }
    int length(void) { return this->count; }
    void push(Style v) {
        if (this->count < 2048) { this->items[this->count] = v; this->count++; }
    }
    Style at(size_t i) { return this->items[i]; }
    void set(size_t i, Style v) { this->items[i] = v; }
    void drop(void) { this->count = 0; }
};

class DblPtrList {
    const double *items[16];
    int count;

    DblPtrList() { this->count = 0; }
    void clear(void) { this->count = 0; }
    int length(void) { return this->count; }
    void push(const double *v) {
        if (this->count < 16) { this->items[this->count] = v; this->count++; }
    }
    const double *at(size_t i) { return this->items[i]; }
    void drop(void) { this->count = 0; }
};

class RectList {
    Rect items[32];
    int count;

    RectList() { this->count = 0; }
    void clear(void) { this->count = 0; }
    int length(void) { return this->count; }
    void push(Rect v) {
        if (this->count < 32) { this->items[this->count] = v; this->count++; }
    }
    Rect at(size_t i) { return this->items[i]; }
    void set(size_t i, Rect v) { this->items[i] = v; }
    void drop(void) { this->count = 0; }
};

class TextSpan {
    const char *text;
    Style style;

    TextSpan() {
        this->text = (const char *)0;
        this->style = Style();
    }

    TextSpan(const char *t, Style st) {
        this->text = t;
        this->style = st;
    }
};

class TextGlyph {
    uint32_t cp;
    Style style;

    TextGlyph() {
        this->cp = 0;
        this->style = Style();
    }

    TextGlyph(uint32_t c, Style s) {
        this->cp = c;
        this->style = s;
    }
};

class Text {
    StrList span_text;
    StyleList span_style;
    IntList line_start;
    IntList line_count;
    IntList line_align;
    StyleList line_style;
    U32List gl_cp;
    StyleList gl_style;

    Text() {
    }

    void init(void) {
        this->span_text.clear();
        this->span_style.clear();
        this->line_start.clear();
        this->line_count.clear();
        this->line_align.clear();
        this->line_style.clear();
    }

    int num_lines(void) {
        return this->line_count.length();
    }

    int add_line(int alignment, const char *text, Style st) {
        if (this->line_count.length() >= TEXT_MAX_LINES) return -1;
        int idx = this->line_count.length();
        this->line_start.push(this->span_text.length());
        this->line_count.push(1);
        this->line_align.push(alignment);
        this->line_style.push(Style());
        this->span_text.push(text);
        this->span_style.push(st);
        return idx;
    }

    int push_line(int alignment, const char *text, Style st) {
        return this->add_line(alignment, text, st);
    }

    int line_push(int li, const char *text, Style st) {
        if (li < 0 || li >= this->line_count.length()) return -1;
        if (this->line_count.at((size_t)li) >= TEXT_MAX_SPANS) return -1;
        this->span_text.push(text);
        this->span_style.push(st);
        this->line_count.set((size_t)li, this->line_count.at((size_t)li) + 1);
        return 0;
    }

    int line_width(int li) {
        int w = 0;
        int st0 = this->line_start.at((size_t)li);
        int cnt = this->line_count.at((size_t)li);
        for (int i = 0; i < cnt; i++) {
            const char *spt = this->span_text.at((size_t)(st0 + i));
            if (spt == (const char *)0) continue;
            w += text_width(spt);
        }
        return w;
    }

    int width_max(void) {
        int w = 0;
        for (int i = 0; i < this->line_count.length(); i++) {
            int lw = this->line_width(i);
            if (lw > w) w = lw;
        }
        return w;
    }

    int line_glyphs(int li) {
        this->gl_cp.clear();
        this->gl_style.clear();
        if (li < 0 || li >= this->line_count.length()) return 0;
        int st0 = this->line_start.at((size_t)li);
        int cnt = this->line_count.at((size_t)li);
        Style lst = this->line_style.at((size_t)li);
        int n = 0;
        for (int si = 0; si < cnt && n < TEXT_MAX_GLYPHS; si++) {
            Style spst = this->span_style.at((size_t)(st0 + si));
            Style st = ct_style_patch(lst, spst);
            const char *p = this->span_text.at((size_t)(st0 + si));
            if (p == (const char *)0) continue;
            while (*p != 0 && n < TEXT_MAX_GLYPHS) {
                uint32_t cp = 0;
                int used = ct_utf8_decode(p, &cp);
                p += used;
                if (cp == '\n' || cp == '\r') continue;
                if (cp == '\t') cp = ' ';
                this->gl_cp.push(cp);
                this->gl_style.push(st);
                n++;
            }
        }
        return n;
    }

    void emit_slice(Buffer *b, Rect area, int y, int start, int end,
                    int align, Style base) {
        int w = 0;
        for (int i = start; i < end; i++) w += ct_cp_width(this->gl_cp.at((size_t)i));
        int x = area.x;
        if (align == ALIGN_CENTER) x += (area.w - w) / 2;
        else if (align == ALIGN_RIGHT) x += area.w - w;
        if (x < area.x) x = area.x;
        int col = 0;
        for (int i = start; i < end; i++) {
            uint32_t gcp = this->gl_cp.at((size_t)i);
            Style gst = this->gl_style.at((size_t)i);
            int cw = ct_cp_width(gcp);
            if (x + col + cw > area.x + area.w) break;
            Style __h0 = ct_style_patch(base, gst);
            buf_put(b, x + col, y, gcp, __h0);
            col += cw;
        }
    }

    int render(Buffer *b, Rect area, int wrap, int scroll) {
        if (ct_rect_empty(area)) return 0;
        int row = 0;
        for (int li = 0; li < this->line_count.length(); li++) {
            int n = this->line_glyphs(li);
            int align = this->line_align.at((size_t)li);
            Style lst = this->line_style.at((size_t)li);
            if (n == 0) {
                if (row >= scroll && row - scroll < area.h) row++;
                else row++;
                continue;
            }
            if (!wrap) {
                if (row >= scroll && row - scroll < area.h) {
                    int end = 0;
                    while (end < n) end++;
                    int zero_start = 0;
                    this->emit_slice(b, area, area.y + (row - scroll), zero_start, end, align, lst);
                }
                row++;
                continue;
            }
            int pos = 0;
            while (pos < n) {
                int w = 0;
                int j = pos;
                int last_space = -1;
                while (j < n) {
                    int cw = ct_cp_width(this->gl_cp.at((size_t)j));
                    if (w + cw > area.w && j > pos) break;
                    if (this->gl_cp.at((size_t)j) == ' ') last_space = j;
                    w += cw;
                    j++;
                }
                int end = j;
                int next = j;
                if (j < n && last_space >= pos) {
                    end = last_space;
                    next = last_space + 1;
                    while (next < n && this->gl_cp.at((size_t)next) == ' ') next++;
                    if (end == pos) { end = j; next = j; }
                }
                if (end == pos) { end = pos + 1; next = pos + 1; }
                if (row >= scroll && row - scroll < area.h) {
                    this->emit_slice(b, area, area.y + (row - scroll), pos, end, align, lst);
                }
                row++;
                pos = next;
            }
        }
        return row;
    }

    void drop(void) {
        this->span_text.drop();
        this->span_style.drop();
        this->line_start.drop();
        this->line_count.drop();
        this->line_align.drop();
        this->line_style.drop();
        this->gl_cp.drop();
        this->gl_style.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Buffer drawing helpers                                              */
/* ------------------------------------------------------------------ */

static void buf_put(Buffer *b, int x, int y, uint32_t cp, Style st) {
    if (x < 0 || y < 0 || x >= b->width() || y >= b->height()) return;
    Cell c;
    c.cp = cp;
    c.style.fg = st.fg;
    c.style.bg = st.bg;
    c.style.attrs = st.attrs;
    b->set(x, y, c);
    int w = ct_cp_width(cp);
    if (w == 2 && x + 1 < b->width()) {
        Cell c2;
        c2.cp = 0; /* continuation cell */
        c2.style.fg = st.fg;
        c2.style.bg = st.bg;
        c2.style.attrs = st.attrs;
        b->set(x + 1, y, c2);
    }
}

static void buf_fill(Buffer *b, Rect r, uint32_t cp, Style st) {
    Rect __ar0 = b->area();
    Rect a = ct_rect_intersect(r, __ar0);
    for (int y = a.y; y < ct_rect_bottom(a); y++)
        for (int x = a.x; x < ct_rect_right(a); x++)
            buf_put(b, x, y, cp, st);
}

/* Merge a style into the existing cells without changing glyphs. */
static void buf_paint(Buffer *b, Rect r, Style st) {
    Rect __ar1 = b->area();
    Rect a = ct_rect_intersect(r, __ar1);
    if (ct_color_is_default(st.fg) && ct_color_is_default(st.bg) && st.attrs == 0) return;
    for (int y = a.y; y < ct_rect_bottom(a); y++) {
        for (int x = a.x; x < ct_rect_right(a); x++) {
            Cell c = b->get(x, y);
            Style ns = c.style;
            if (!ct_color_is_default(st.fg)) ns.fg = st.fg;
            if (!ct_color_is_default(st.bg)) ns.bg = st.bg;
            ns.attrs = ns.attrs | st.attrs;
            c.style = ns;
            b->set(x, y, c);
        }
    }
}

/* Clear a region back to blank spaces with the default style. */
static void buf_clear_rect(Buffer *b, Rect r) {
    Style __h8 = Style();
    buf_fill(b, r, ' ', __h8);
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

/* Draw UTF-8 text clipped to [x, x+maxw) with a horizontal scroll offset in
 * cells (used by the input field and single-line scrollers). */
static int buf_text_n(Buffer *b, int x, int y, int maxw, const char *s, int nbytes, int scroll, Style st) {
    if (maxw <= 0 || s == (const char *)0) return 0;
    if (scroll < 0) scroll = 0;
    int col = 0;
    int drawn = 0;
    int i = 0;
    while (i < nbytes && s[i] != 0) {
        uint32_t cp = 0;
        int n = ct_utf8_decode(s + i, &cp);
        i += n;
        if (cp == '\n') break;
        if (cp == '\t') cp = ' ';
        int cw = ct_cp_width(cp);
        if (col + cw <= scroll) { col += cw; continue; }
        if (col - scroll + cw > maxw) break;
        buf_put(b, x + (col - scroll), y, cp, st);
        col += cw;
        drawn++;
    }
    return drawn;
}

/* Draw text inside a whole Rect with horizontal alignment. */
static int buf_text_align(Buffer *b, Rect area, const char *s, Style st, int align) {
    if (ct_rect_empty(area) || s == (const char *)0) return 0;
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

class Constraint {
    int kind;
    double a;
    double b;

    Constraint() {
        this->kind = CONSTRAINT_LENGTH;
        this->a = 0.0;
        this->b = 0.0;
    }

    Constraint(int k, double aa, double bb) {
        this->kind = k;
        this->a = aa;
        this->b = bb;
    }

    int priority(void) {
        if (this->kind == CONSTRAINT_MIN) return 5;
        if (this->kind == CONSTRAINT_MAX) return 1;
        if (this->kind == CONSTRAINT_LENGTH) return 4;
        if (this->kind == CONSTRAINT_PERCENTAGE) return 3;
        if (this->kind == CONSTRAINT_RATIO) return 2;
        return 0;
    }

    double weight(int flex) {
        if (this->kind == CONSTRAINT_FILL) return this->a == 0.0 ? 0.000001 : this->a;
        if (this->kind == CONSTRAINT_MIN && flex != FLEX_LEGACY) return 1.0;
        return 0.0;
    }
};

static int ct_round(double x) {
    if (x <= 0.0) return 0;
    return (int)(x + 0.5);
}

class Layout {
    IntList cons_kind;
    DblList cons_a;
    DblList cons_b;
    RectList out;
    int direction;
    int flex;
    int spacing;
    int horizontal_margin;
    int vertical_margin;

    Layout() {
        this->direction = DIR_HORIZONTAL;
        this->flex = FLEX_START;
        this->spacing = 0;
        this->horizontal_margin = 0;
        this->vertical_margin = 0;
    }

    Layout(int dir) {
        this->direction = dir;
        this->flex = FLEX_START;
        this->spacing = 0;
        this->horizontal_margin = 0;
        this->vertical_margin = 0;
    }

    int prio_at(int i) {
        int k = this->cons_kind.at((size_t)i);
        if (k == CONSTRAINT_MIN) return 5;
        if (k == CONSTRAINT_MAX) return 1;
        if (k == CONSTRAINT_LENGTH) return 4;
        if (k == CONSTRAINT_PERCENTAGE) return 3;
        if (k == CONSTRAINT_RATIO) return 2;
        return 0;
    }

    double weight_at(int i, int flex) {
        int k = this->cons_kind.at((size_t)i);
        double a = this->cons_a.at((size_t)i);
        if (k == CONSTRAINT_FILL) return a == 0.0 ? 0.000001 : a;
        if (k == CONSTRAINT_MIN && flex != FLEX_LEGACY) return 1.0;
        return 0.0;
    }

    int kind_at(int i) {
        return this->cons_kind.at((size_t)i);
    }

    void add_constraint(Constraint c) {
        if (this->cons_kind.length() < CT_MAX_CONSTRAINTS) {
            this->cons_kind.push(c.kind);
            this->cons_a.push(c.a);
            this->cons_b.push(c.b);
        }
    }

    int split(Rect area, int max_out) {
        this->out.clear();
        if (this->cons_kind.length() <= 0 || max_out <= 0) return 0;
        Rect a = ct_rect_inner(area, this->horizontal_margin, this->vertical_margin);
        int n = this->cons_kind.length();
        if (n > max_out) n = max_out;
        if (n > CT_MAX_CONSTRAINTS) n = CT_MAX_CONSTRAINTS;
        int horizontal = this->direction == DIR_HORIZONTAL;
        double size = (double)(horizontal ? a.w : a.h);
        if (size < 0.0) size = 0.0;
        double gap = (double)this->spacing;
        double gaps = (double)(n - 1);
        if (gaps > 0.0 && gap * gaps > size) gap = size / gaps;
        if (gap < -size) gap = -size;
        double edge = 0.0;
        if (this->flex == FLEX_SPACE_AROUND || this->flex == FLEX_SPACE_EVENLY) {
            double factor = this->flex == FLEX_SPACE_AROUND ? 2.0 : 1.0;
            double m = size / (2.0 + factor * gaps);
            edge = gap < 0.0 ? 0.0 : (gap > m ? m : gap);
            gap = edge * factor;
        }
        double left = size - gap * gaps - edge * 2.0;
        if (left < 0.0) left = 0.0;
        double lengths[CT_MAX_CONSTRAINTS];
        double weights[CT_MAX_CONSTRAINTS];
        double original[CT_MAX_CONSTRAINTS];
        for (int i = 0; i < n; i++) {
            lengths[i] = 0.0; weights[i] = 0.0; original[i] = 0.0;
        }

        for (int p = 0; p < 5; p++) {
            int want = 5 - p;
            double total = 0.0;
            int count = 0;
            for (int i = 0; i < n; i++) {
                Constraint c = Constraint(this->cons_kind.at((size_t)i), this->cons_a.at((size_t)i), this->cons_b.at((size_t)i));
                if (c.priority() != want) continue;
                double v = 0.0;
                if (c.kind == CONSTRAINT_PERCENTAGE) v = size * c.a / 100.0;
                else if (c.kind == CONSTRAINT_RATIO) v = size * c.a / (c.b < 1.0 ? 1.0 : c.b);
                else if (c.kind == CONSTRAINT_LENGTH || c.kind == CONSTRAINT_MIN || c.kind == CONSTRAINT_MAX) v = c.a;
                lengths[i] = v;
                total += v;
                count++;
            }
            if (total > left && count > 0) {
                if (this->flex == FLEX_LEGACY) {
                    for (int i = 0; i < n; i++) {
                        if (this->prio_at(i) != want) continue;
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
                    lengths[0] = lengths[0] - reduction;
                    total -= reduction;
                    if (total <= left + 0.000001) { left = 0.0; continue; }
                }
                for (int i = 0; i < n; i++) original[i] = lengths[i];
                double room = left;
                int remaining = count;
                while (remaining > 0) {
                    double cap = room / (double)remaining;
                    int next = 0;
                    room = left;
                    for (int i = 0; i < n; i++) {
                        if (this->prio_at(i) != want) continue;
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
        for (int i = 0; i < n; i++) {
            double w = this->weight_at(i, this->flex);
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
        int flex = this->flex;
        if (flex == FLEX_END) pos = left;
        else if (flex == FLEX_CENTER) pos = left / 2.0;
        else if (flex == FLEX_SPACE_BETWEEN) {
            if (n > 1) gap += left / gaps;
            else lengths[0] = lengths[0] + left;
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
                if (this->kind_at(i) == CONSTRAINT_MAX) rank = 6;
                else if (this->kind_at(i) == CONSTRAINT_MIN) rank = 1;
                else rank = this->prio_at(i);
                if (rank <= weakest) { idx = i; weakest = rank; }
            }
            lengths[idx] = lengths[idx] + left;
        }

        int produced = 0;
        for (int i = 0; i < n; i++) {
            int start = ct_round(pos);
            pos += lengths[i];
            int end = ct_round(pos);
            int len = end - start;
            if (len < 0) len = 0;
            Rect r;
            if (horizontal) r = Rect(a.x + start, a.y, len, a.h);
            else r = Rect(a.x, a.y + start, a.w, len);
            Rect rr = ct_rect_intersect(r, a);
            this->out.push(rr);
            produced++;
            pos += gap;
        }
        return produced;
    }

    Rect rect_at(int i) {
        return this->out.at((size_t)i);
    }

    int out_length(void) {
        return this->out.length();
    }

    void drop(void) {
        this->cons_kind.drop();
        this->cons_a.drop();
        this->cons_b.drop();
        this->out.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Shared widget helpers                                               */
/* ------------------------------------------------------------------ */

static Style wt_plain(void) { return Style(); }
static Style wt_dim(void) { return Style(Color(CT_DGRAY), Color(), 0); }
static Style wt_title(void) { return Style(Color(CT_LBLUE), Color(CT_DEFAULT), ATTR_BOLD); }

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

static int bit_on(int bits, int mask) {
    return (bits & mask) != 0 ? 1 : 0;
}

class BorderGlyphs {
    uint32_t tl, tr, bl, br, h, v;

    BorderGlyphs() {
        this->tl = 0; this->tr = 0; this->bl = 0; this->br = 0; this->h = 0; this->v = 0;
    }

    void init(int type) {
        if (type == BORDER_ROUNDED) {
            this->tl = 0x256Du; this->tr = 0x256Eu; this->bl = 0x2570u; this->br = 0x256Fu;
            this->h = 0x2500u; this->v = 0x2502u;
        } else if (type == BORDER_THICK) {
            this->tl = 0x250Fu; this->tr = 0x2513u; this->bl = 0x2517u; this->br = 0x251Bu;
            this->h = 0x2501u; this->v = 0x2503u;
        } else if (type == BORDER_DOUBLE) {
            this->tl = 0x2554u; this->tr = 0x2557u; this->bl = 0x255Au; this->br = 0x255Du;
            this->h = 0x2550u; this->v = 0x2551u;
        } else {
            this->tl = 0x250Cu; this->tr = 0x2510u; this->bl = 0x2514u; this->br = 0x2518u;
            this->h = 0x2500u; this->v = 0x2502u;
        }
    }
};

class Block {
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

    Block() {
        this->title = (const char *)0;
        this->style = Style();
        this->border_style = Style();
        this->title_style = wt_title();
        this->borders = BORDER_ALL;
        this->border_type = BORDER_PLAIN;
        this->title_alignment = ALIGN_LEFT;
        this->pad_left = 0;
        this->pad_right = 0;
        this->pad_top = 0;
        this->pad_bottom = 0;
    }

    Block(const char *title0, Style border_style0) {
        this->title = title0;
        this->style = Style();
        this->border_style = border_style0;
        this->title_style = wt_title();
        this->borders = BORDER_ALL;
        this->border_type = BORDER_PLAIN;
        this->title_alignment = ALIGN_LEFT;
        this->pad_left = 0;
        this->pad_right = 0;
        this->pad_top = 0;
        this->pad_bottom = 0;
    }

    Rect inner(Rect area) {
        int l = this->pad_left + bit_on(this->borders, BORDER_LEFT);
        int r = this->pad_right + bit_on(this->borders, BORDER_RIGHT);
        int top_reserved = bit_on(this->borders, BORDER_TOP);
        if (this->title != (const char *)0 && this->title[0] != 0) top_reserved = 1;
        int t = this->pad_top + top_reserved;
        int b = this->pad_bottom + bit_on(this->borders, BORDER_BOTTOM);
        if (l > area.w) l = area.w;
        if (r > area.w) r = area.w;
        if (t > area.h) t = area.h;
        if (b > area.h) b = area.h;
        int nw = area.w - l - r;
        int nh = area.h - t - b;
        if (nw < 0) nw = 0;
        if (nh < 0) nh = 0;
        return Rect(area.x + l, area.y + t, nw, nh);
    }

    Rect render(Buffer *b, Rect area) {
        Rect __ar2 = b->area();
        Rect r = ct_rect_intersect(area, __ar2);
        if (ct_rect_empty(r)) return Rect(area.x, area.y, 0, 0);
        buf_fill(b, r, ' ', this->style);
        BorderGlyphs g;
        g.init(this->border_type);
        int sides = this->borders;
        if (sides != 0) {
            for (int y = r.y; y < ct_rect_bottom(r); y++) {
                for (int x = r.x; x < ct_rect_right(r); x++) {
                    int on_t = (y == r.y) && bit_on(sides, BORDER_TOP);
                    int on_b = (y == ct_rect_bottom(r) - 1) && bit_on(sides, BORDER_BOTTOM);
                    int on_l = (x == r.x) && bit_on(sides, BORDER_LEFT);
                    int on_r = (x == ct_rect_right(r) - 1) && bit_on(sides, BORDER_RIGHT);
                    if (!(on_t || on_b || on_l || on_r)) continue;
                    uint32_t cp;
                    if (r.h == 1 && r.w == 1) cp = on_t ? g.tl : (on_l ? g.v : g.h);
                    else if (on_t && on_l) cp = g.tl;
                    else if (on_t && on_r) cp = g.tr;
                    else if (on_b && on_l) cp = g.bl;
                    else if (on_b && on_r) cp = g.br;
                    else if (on_t || on_b) cp = g.h;
                    else cp = g.v;
                    buf_put(b, x, y, cp, this->border_style);
                }
            }
        }
        if (this->title != (const char *)0 && this->title[0] != 0 && r.h >= 1) {
            int lx = r.x + bit_on(sides, BORDER_LEFT);
            int rx = r.x + r.w - bit_on(sides, BORDER_RIGHT);
            if (rx > lx) {
                Rect ta = Rect(lx, r.y, rx - lx, 1);
                buf_text_align(b, ta, this->title, this->title_style, this->title_alignment);
            }
        }
        return this->inner(r);
    }
};

/* ------------------------------------------------------------------ */
/* Paragraph                                                           */
/* ------------------------------------------------------------------ */

static int paragraph_fit(const char *s, int len, int maxw, int wrap, int *used_w);

class Paragraph {
    const char *text;
    const Text *rich;
    Style style;
    int alignment;
    int wrap;
    int scroll;

    Paragraph() {
        this->text = (const char *)0;
        this->rich = (const Text *)0;
        this->style = Style();
        this->alignment = ALIGN_LEFT;
        this->wrap = 0;
        this->scroll = 0;
    }

    Paragraph(const char *text0, Style st, int wrap0, int align) {
        this->text = text0;
        this->rich = (const Text *)0;
        this->style = st;
        this->alignment = align;
        this->wrap = wrap0;
        this->scroll = 0;
    }

    Paragraph(const Text *t, int wrap0) {
        this->text = (const char *)0;
        this->rich = t;
        this->style = Style();
        this->alignment = ALIGN_LEFT;
        this->wrap = wrap0;
        this->scroll = 0;
    }

    void render(Buffer *b, Rect area) {
        if (ct_rect_empty(area)) return;
        buf_fill(b, area, ' ', this->style);
        if (this->rich != (const Text *)0) {
            this->rich->render(b, area, this->wrap, this->scroll);
            return;
        }
        if (this->text == (const char *)0) return;
        int row = 0;
        const char *s = this->text;
        while (*s != 0) {
            const char *eol = strchr(s, '\n');
            int line_len = eol != (const char *)0 ? (int)(eol - s) : (int)strlen(s);
            int pos = 0;
            if (line_len == 0) {
                row++;
            } else {
                while (pos < line_len) {
                    int seg_w = 0;
                    int fit = paragraph_fit(s + pos, line_len - pos, area.w, this->wrap, &seg_w);
                    if (fit <= 0) {
                        uint32_t cp = 0;
                        fit = ct_utf8_decode(s + pos, &cp);
                        if (fit <= 0) fit = 1;
                        seg_w = 1;
                    }
                    if (row >= this->scroll) {
                        int yy = area.y + (row - this->scroll);
                        if (yy >= ct_rect_bottom(area)) break;
                        int tx = area.x;
                        if (this->alignment == ALIGN_CENTER) tx += (area.w - seg_w) / 2;
                        else if (this->alignment == ALIGN_RIGHT) tx += area.w - seg_w;
                        if (tx < area.x) tx = area.x;
                        char tmp[1024] = {0};
                        int n = fit < 1023 ? fit : 1023;
                        if (n > 0) for (int mi = 0; mi < n; mi++) tmp[mi] = s[pos + mi];
                        buf_text(b, tx, yy, ct_rect_right(area) - tx, tmp, this->style);
                    }
                    row++;
                    pos += fit;
                    if (this->wrap) {
                        while (pos < line_len && s[pos] == ' ') pos++;
                    } else {
                        break;
                    }
                }
            }
            if (row >= this->scroll + area.h) break;
            if (eol == (const char *)0) break;
            s = eol + 1;
        }
    }
};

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

/* ------------------------------------------------------------------ */
/* List + ListState                                                    */
/* ------------------------------------------------------------------ */

class ListState {
    int selected;
    int offset;
    int column;

    ListState() {
        this->selected = -1;
        this->offset = 0;
        this->column = -1;
    }

    void init(void) {
        this->selected = -1;
        this->offset = 0;
        this->column = -1;
    }

    void select(int idx) {
        this->selected = idx;
        if (idx < 0) this->offset = 0;
    }

    void next(void) {
        if (this->selected < 0) this->selected = 0;
        else if (this->selected < 1000000) this->selected++;
    }

    void previous(void) {
        if (this->selected > 0) this->selected--;
    }

    void first(void) { this->selected = 0; }
    void last(void) { this->selected = 1000000; }

    void scroll(int delta) {
        int v = this->selected < 0 ? 0 : this->selected;
        v += delta;
        if (v < 0) v = 0;
        this->selected = v;
    }
};

class ListWidget {
    StrList items;
    Style style;
    Style highlight_style;
    const char *highlight_symbol;
    int highlight_spacing;
    int show_index;

    ListWidget() {
        this->style = Style();
        this->highlight_style = Style(Color(), Color(), ATTR_REVERSED);
        this->highlight_symbol = "▸ ";
        this->highlight_spacing = 1;
        this->show_index = 0;
    }

    void add_item(const char *s) {
        this->items.push(s);
    }

    int count(void) {
        return this->items.length();
    }

    void render(Buffer *b, Rect area, ListState *st) {
        if (ct_rect_empty(area) || this->items.length() <= 0) return;
        buf_fill(b, area, ' ', this->style);
        if (st->selected >= this->items.length()) st->selected = this->items.length() - 1;
        if (st->selected < -1) st->selected = -1;
        if (st->selected >= 0) {
            if (st->selected < st->offset) st->offset = st->selected;
            if (st->selected >= st->offset + area.h) st->offset = st->selected - area.h + 1;
        }
        int max_off = this->items.length() > area.h ? this->items.length() - area.h : 0;
        if (st->offset > max_off) st->offset = max_off;
        if (st->offset < 0) st->offset = 0;

        const char *sym = this->highlight_symbol != (const char *)0 ? this->highlight_symbol : "";
        int prefix = text_width(sym);
        if (this->highlight_spacing == 2 || (this->highlight_spacing == 1 && st->selected < 0)) prefix = 0;
        if (prefix > area.w) prefix = area.w;

        for (int row = 0; row < area.h; row++) {
            int idx = st->offset + row;
            if (idx >= this->items.length()) break;
            int selected = idx == st->selected;
            Rect rr = ct_rect_row(area, row);
            if (selected) buf_fill(b, rr, ' ', this->highlight_style);
            Style s = selected ? ct_style_patch(this->style, this->highlight_style) : this->style;
            if (prefix > 0 && selected) buf_text(b, rr.x, rr.y, prefix, sym, s);
            const char *is = this->items.at((size_t)idx);
            char line[512];
            if (this->show_index) snprintf(line, sizeof(line), "%2d %s", idx + 1, is);
            else snprintf(line, sizeof(line), "%s", is);
            buf_text(b, rr.x + prefix, rr.y, rr.w - prefix, line, s);
        }
    }
    void init(void) {
        this->items.clear();
        this->style = Style();
        this->highlight_style = Style(Color(), Color(), ATTR_REVERSED);
        this->highlight_symbol = "▸ ";
        this->highlight_spacing = 1;
        this->show_index = 0;
    }


    void drop(void) {
        this->items.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Table + TableState                                                  */
/* ------------------------------------------------------------------ */

class TableState {
    int selected;
    int offset;
    int column;

    TableState() {
        this->selected = -1;
        this->offset = 0;
        this->column = -1;
    }

    void init(void) {
        this->selected = -1;
        this->offset = 0;
        this->column = -1;
    }

    void select(int row, int col) {
        this->selected = row;
        this->column = col;
        if (row < 0) this->offset = 0;
    }

    void next(void) {
        if (this->selected < 0) this->selected = 0;
        else if (this->selected < 1000000) this->selected++;
    }

    void previous(void) {
        if (this->selected > 0) this->selected--;
    }

    void scroll(int rows) {
        int v = this->selected < 0 ? 0 : this->selected;
        v += rows;
        if (v < 0) v = 0;
        this->selected = v;
    }
};

class TableWidget {
    StrList headers;
    StrList cells;
    int ncols;
    int nrows;
    IntList w_kind;
    DblList w_a;
    DblList w_b;
    Style style;
    Style header_style;
    Style row_highlight_style;
    Style column_highlight_style;
    Style cell_highlight_style;
    const char *highlight_symbol;
    int highlight_spacing;
    int column_spacing;

    TableWidget() {
        this->ncols = 0;
        this->nrows = 0;
        this->style = Style();
        this->header_style = Style(Color(), Color(), ATTR_BOLD);
        this->row_highlight_style = Style(Color(), Color(), ATTR_REVERSED);
        this->column_highlight_style = Style();
        this->cell_highlight_style = Style();
        this->highlight_symbol = "▸ ";
        this->highlight_spacing = 1;
        this->column_spacing = 1;
    }

    void add_header(const char *h) {
        this->headers.push(h);
        this->ncols++;
    }

    void add_cell(const char *c) {
        this->cells.push(c);
    }

    void add_width(Constraint c) {
        this->w_kind.push(c.kind);
        this->w_a.push(c.a);
        this->w_b.push(c.b);
    }

    void render(Buffer *b, Rect area, TableState *st) {
        if (ct_rect_empty(area) || this->ncols <= 0) return;
        buf_fill(b, area, ' ', this->style);
        if (this->nrows <= 0) {
            st->selected = -1;
            st->offset = 0;
            st->column = -1;
            return;
        }
        if (st->selected >= this->nrows) st->selected = this->nrows - 1;
        if (st->selected < -1) st->selected = -1;
        if (st->column >= this->ncols) st->column = this->ncols - 1;
        if (st->column < -1) st->column = -1;

        const char *sym = this->highlight_symbol != (const char *)0 ? this->highlight_symbol : "";
        int prefix = text_width(sym);
        if (this->highlight_spacing == 2 || (this->highlight_spacing == 1 && st->selected < 0)) prefix = 0;
        if (prefix > area.w) prefix = area.w;

        Layout l = Layout(DIR_HORIZONTAL);
        l.spacing = this->column_spacing;
        if (this->w_kind.length() > 0) {
            for (int i = 0; i < this->w_kind.length() && i < this->ncols; i++)
                l.add_constraint(Constraint(this->w_kind.at((size_t)i), this->w_a.at((size_t)i), this->w_b.at((size_t)i)));
            for (int i = this->w_kind.length(); i < this->ncols; i++) l.add_constraint(Constraint(CONSTRAINT_FILL, 1.0, 0.0));
        } else {
            int w = area.w / this->ncols;
            for (int i = 0; i < this->ncols; i++) l.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)w, 0.0));
        }
        int nc = l.split(Rect(area.x + prefix, area.y, area.w - prefix, 1), 8);
        if (nc > this->ncols) nc = this->ncols;

        int top = area.y;
        if (this->headers.length() > 0) {
            for (int c = 0; c < nc; c++) {
                const char *h = this->headers.at((size_t)c);
                if (h == (const char *)0) h = "";
                Rect __ra0 = l.rect_at((size_t)c);
                Rect colr = __ra0;
                buf_text(b, colr.x, top, colr.w, h, this->header_style);
            }
            top++;
        }
        int avail = ct_rect_bottom(area) - top;
        if (avail <= 0) return;

        if (st->selected >= 0) {
            if (st->selected < st->offset) st->offset = st->selected;
            if (st->selected >= st->offset + avail) st->offset = st->selected - avail + 1;
        }
        int max_off = this->nrows > avail ? this->nrows - avail : 0;
        if (st->offset > max_off) st->offset = max_off;
        if (st->offset < 0) st->offset = 0;

        for (int row = 0; row < avail; row++) {
            int idx = st->offset + row;
            if (idx >= this->nrows) break;
            int y = top + row;
            int selected = idx == st->selected;
            Style s = selected ? ct_style_patch(this->style, this->row_highlight_style) : this->style;
            if (selected) {
                Rect __h9 = Rect(area.x, y, area.w, 1);
                buf_fill(b, __h9, ' ', this->row_highlight_style);
                if (prefix > 0) buf_text(b, area.x, y, prefix, sym, s);
            }
            for (int c = 0; c < nc; c++) {
                const char *cell = this->cells.at((size_t)(idx * this->ncols + c));
                if (cell == (const char *)0) cell = "";
                Rect __ra1 = l.rect_at((size_t)c);
                Rect colr = __ra1;
                buf_text(b, colr.x, y, colr.w, cell, s);
            }
        }

        if (st->column >= 0 && st->column < nc) {
            Rect __ra2 = l.rect_at((size_t)st->column);
            Rect ccol = __ra2;
            Rect band = Rect(ccol.x, top, ccol.w, avail);
            buf_paint(b, band, this->column_highlight_style);
            if (st->selected >= st->offset && st->selected < st->offset + avail) {
                int y = top + (st->selected - st->offset);
                Rect __h23 = Rect(band.x, y, band.w, 1);
                buf_paint(b, __h23, this->cell_highlight_style);
            }
        }
    }
    void init(void) {
        this->headers.clear();
        this->cells.clear();
        this->ncols = 0;
        this->nrows = 0;
        this->w_kind.clear();
        this->w_a.clear();
        this->w_b.clear();
        this->style = Style();
        this->header_style = Style(Color(), Color(), ATTR_BOLD);
        this->row_highlight_style = Style(Color(), Color(), ATTR_REVERSED);
        this->column_highlight_style = Style();
        this->cell_highlight_style = Style();
        this->highlight_symbol = "▸ ";
        this->highlight_spacing = 1;
        this->column_spacing = 1;
    }


    void drop(void) {
        this->headers.drop();
        this->cells.drop();
        this->w_kind.drop();
        this->w_a.drop();
        this->w_b.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Tabs                                                                */
/* ------------------------------------------------------------------ */

class Tabs {
    StrList titles;
    int selected;
    const char *divider;
    const char *left;
    const char *right;
    Style style;
    Style highlight_style;

    Tabs() {
        this->selected = 0;
        this->divider = "│";
        this->left = " ";
        this->right = " ";
        this->style = Style();
        this->highlight_style = Style(Color(), Color(), ATTR_REVERSED);
    }

    void add_title(const char *s) {
        this->titles.push(s);
    }

    int count(void) {
        return this->titles.length();
    }

    void render(Buffer *b, Rect area) {
        if (ct_rect_empty(area) || this->titles.length() <= 0) return;
        buf_fill(b, area, ' ', this->style);
        int x = area.x;
        int right = ct_rect_right(area);
        for (int i = 0; i < this->titles.length(); i++) {
            if (i > 0) x += buf_text(b, x, area.y, right - x, this->divider ? this->divider : "│", this->style);
            x += buf_text(b, x, area.y, right - x, this->left ? this->left : " ", this->style);
            if (x >= right) break;
            const char *title = this->titles.at((size_t)i);
            if (title == (const char *)0) title = "";
            int tw = text_width(title);
            int w = tw < right - x ? tw : right - x;
            if (w < 0) w = 0;
            buf_text(b, x, area.y, w, title, this->style);
            Rect __h24 = Rect(x, area.y, w, 1);
            if (this->selected == i) buf_paint(b, __h24, this->highlight_style);
            x += w;
            if (x >= right) break;
            x += buf_text(b, x, area.y, right - x, this->right ? this->right : " ", this->style);
            if (x >= right) break;
        }
    }
    void init(void) {
        this->titles.clear();
        this->selected = 0;
        this->divider = "│";
        this->left = " ";
        this->right = " ";
        this->style = Style();
        this->highlight_style = Style(Color(), Color(), ATTR_REVERSED);
    }


    void drop(void) {
        this->titles.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Gauge                                                               */
/* ------------------------------------------------------------------ */

static uint32_t block_symbol(int level) {
    if (level <= 0) return ' ';
    if (level >= 8) return 0x2588u;
    return (uint32_t)(0x2590 - level);
}

class Gauge {
    double ratio;
    Style style;
    Style gauge_style;
    const char *label;
    Style label_style;
    int unicode;

    Gauge() {
        this->ratio = 0.0;
        this->style = Style();
        this->gauge_style = Style();
        this->label = (const char *)0;
        this->label_style = Style(Color(), Color(), 0);
        this->unicode = 0;
    }

    Gauge(double ratio0, const char *label0) {
        this->ratio = ratio0;
        this->style = Style();
        this->gauge_style = Style();
        this->label = label0;
        this->label_style = Style(Color(), Color(), 0);
        this->unicode = 0;
    }

    void render(Buffer *b, Rect area) {
        Rect __ar3 = b->area();
        Rect a = ct_rect_intersect(area, __ar3);
        if (ct_rect_empty(a)) return;
        double ratio = this->ratio;
        if (ratio < 0.0) ratio = 0.0;
        if (ratio > 1.0) ratio = 1.0;
        char lbuf[64];
        const char *label = this->label;
        if (label == (const char *)0) {
            snprintf(lbuf, sizeof(lbuf), "%d%%", (int)(ratio * 100.0 + 0.5));
            label = lbuf;
        }
        Style base = ct_style_patch(this->style, this->gauge_style);
        buf_fill(b, a, ' ', base);
        Color fgc = base.fg;
        Color bgc = base.bg;
        double fill = (double)a.w * ratio;
        int n = this->unicode ? (int)fill : (int)(fill + 0.5);
        if (n < 0) n = 0;
        if (n > a.w) n = a.w;
        for (int y = a.y; y < ct_rect_bottom(a); y++) {
            Style __h1 = Style(fgc, bgc, 0);
            for (int x = 0; x < n; x++) buf_put(b, a.x + x, y, 0x2588u, __h1);
            if (this->unicode && n < a.w) {
                int frac = (int)((fill - (double)n) * 8.0 + 0.5);
                Style __h2 = Style(fgc, bgc, 0);
                if (frac > 0) buf_put(b, a.x + n, y, block_symbol(frac), __h2);
            }
        }
        int lw = text_width(label);
        if (lw > a.w) lw = a.w;
        int lx = a.x + (a.w - lw) / 2;
        int ly = a.y + a.h / 2;
        for (int i = 0; i < lw; i++) {
            Style __h3 = Style(bgc, fgc, 0);
            if (lx + i >= a.x && lx + i < ct_rect_right(a))
                buf_put(b, lx + i, ly, ' ', __h3);
        }
        buf_text(b, lx, ly, lw, label, this->label_style);
    }
};

/* ------------------------------------------------------------------ */
/* BarChart                                                            */
/* ------------------------------------------------------------------ */

class Bar {
    long value;
    const char *label;
    const char *display;
    Style style;
    Style value_style;

    Bar() {
        this->value = 0;
        this->label = (const char *)0;
        this->display = (const char *)0;
        this->style = Style();
        this->value_style = Style();
    }

    Bar(const char *label0, long value0, Style st) {
        this->value = value0;
        this->label = label0;
        this->display = (const char *)0;
        this->style = st;
        this->value_style = Style();
    }
};

class BarGroup {
    int start;
    int count;
    const char *label;
    int alignment;

    BarGroup() {
        this->start = 0;
        this->count = 0;
        this->label = (const char *)0;
        this->alignment = ALIGN_LEFT;
    }

    BarGroup(const char *label0, int start0, int align0) {
        this->start = start0;
        this->count = 0;
        this->label = label0;
        this->alignment = align0;
    }
};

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

class BarChart {
    LongList bar_value;
    StrList bar_label;
    StrList bar_display;
    StyleList bar_style;
    StyleList bar_vstyle;
    IntList grp_start;
    IntList grp_count;
    StrList grp_label;
    IntList grp_align;
    Style style;
    Style bar_base_style;
    Style value_style;
    Style label_style;
    int direction;
    int bar_width;
    int bar_gap;
    int group_gap;
    long maximum;

    BarChart() {
        this->style = Style();
        this->bar_base_style = Style();
        this->value_style = Style();
        this->label_style = Style(Color(CT_DGRAY), Color(), 0);
        this->direction = DIR_VERTICAL;
        this->bar_width = 1;
        this->bar_gap = 1;
        this->group_gap = 0;
        this->maximum = 0;
    }

    void init(void) {
        this->bar_value.clear();
        this->bar_label.clear();
        this->bar_display.clear();
        this->bar_style.clear();
        this->bar_vstyle.clear();
        this->grp_start.clear();
        this->grp_count.clear();
        this->grp_label.clear();
        this->grp_align.clear();
        this->style = Style();
        this->bar_base_style = Style();
        this->value_style = Style();
        this->label_style = Style(Color(CT_DGRAY), Color(), 0);
        this->direction = DIR_VERTICAL;
        this->bar_width = 1;
        this->bar_gap = 1;
        this->group_gap = 0;
        this->maximum = 0;
    }

    int add_group(const char *label, int alignment) {
        this->grp_start.push(this->bar_value.length());
        this->grp_count.push(0);
        this->grp_label.push(label);
        this->grp_align.push(alignment);
        return this->grp_start.length() - 1;
    }

    void add_bar(int gi, const char *label, long value, Style st) {
        this->bar_value.push(value);
        this->bar_label.push(label);
        this->bar_display.push((const char *)0);
        this->bar_style.push(st);
        this->bar_vstyle.push(Style());
        if (gi >= 0 && gi < this->grp_count.length()) {
            this->grp_count.set((size_t)gi, this->grp_count.at((size_t)gi) + 1);
        }
    }

    void add_bar_first(const char *label, long value, Style st) {
        if (this->grp_count.length() == 0) this->add_group("", ALIGN_LEFT);
        this->add_bar(0, label, value, st);
    }

    void render(Buffer *b, Rect area) {
        Rect __ar4 = b->area();
        Rect a = ct_rect_intersect(area, __ar4);
        if (ct_rect_empty(a) || this->bar_width <= 0) return;
        buf_fill(b, a, ' ', this->style);
        long peak = 1;
        int label_size = 0;
        int has_group_label = 0;
        for (int gi = 0; gi < this->grp_count.length(); gi++) {
            const char *gl = this->grp_label.at((size_t)gi);
            if (gl != (const char *)0 && gl[0] != 0) has_group_label = 1;
            int cnt = this->grp_count.at((size_t)gi);
            int st0 = this->grp_start.at((size_t)gi);
            for (int bi = 0; bi < cnt; bi++) {
                const char *bl = this->bar_label.at((size_t)(st0 + bi));
                int lw = text_width(bl);
                if (lw > label_size) label_size = lw;
                long bv = this->bar_value.at((size_t)(st0 + bi));
                if (bv > peak) peak = bv;
            }
        }
        if (this->maximum > 0) peak = this->maximum;
        if (peak < 1) peak = 1;
        int step = this->bar_width + this->bar_gap;
        if (step <= 0) step = 1;

        if (this->direction == DIR_HORIZONTAL) {
            int margin = label_size == 0 ? 0 : label_size + 1;
            int pos = 0;
            for (int gi = 0; gi < this->grp_count.length(); gi++) {
                int gcount = this->grp_count.at((size_t)gi);
                if (gcount <= 0) continue;
                int avail = a.h - pos;
                if (avail <= 0) break;
                int maxb = (avail + this->bar_gap) / step;
                int cnt = gcount < maxb ? gcount : maxb;
                if (cnt <= 0) break;
                int gstart = this->grp_start.at((size_t)gi);
                for (int bi = 0; bi < cnt; bi++) {
                    int bidx = gstart + bi;
                    long bval = this->bar_value.at((size_t)bidx);
                    const char *blabel = this->bar_label.at((size_t)bidx);
                    const char *bdisp = this->bar_display.at((size_t)bidx);
                    Style bst = this->bar_style.at((size_t)bidx);
                    Style bvst = this->bar_vstyle.at((size_t)bidx);
                    Rect r = Rect(a.x, a.y + pos, a.w, this->bar_width);
                    Style st = ct_style_patch(this->bar_base_style, bst);
                    int size = r.w - margin;
                    int len = 0;
                    if (size > 0) {
                        len = scale_ticks(bval, peak, size) / 8;
                        for (int y = r.y; y < ct_rect_bottom(r); y++) {
                            for (int i = 0; i < len; i++) buf_put(b, r.x + margin + i, y, 0x2588u, st);
                        }
                    }
                    int ymid = r.y + r.h / 2;
                    if (blabel != (const char *)0 && margin > 0) {
                        buf_text(b, r.x, ymid, margin - 1 < 0 ? 0 : margin - 1, blabel, this->label_style);
                    }
                    if (size > 0) {
                        char vbuf[32];
                        const char *val = bdisp;
                        if (val == (const char *)0) {
                            snprintf(vbuf, sizeof(vbuf), "%ld", bval);
                            val = vbuf;
                        }
                        buf_text(b, r.x + margin, ymid, size, val, st);
                        int vw = text_width(val);
                        if (vw > len) vw = len;
                        Rect __h25 = Rect(r.x + margin, ymid, vw, 1);
                        Style __h26 = ct_style_patch(this->value_style, bvst);
                        if (vw > 0) buf_paint(b, __h25, __h26);
                    }
                    pos += step;
                }
                const char *gl = this->grp_label.at((size_t)gi);
                if (has_group_label && gl != (const char *)0 && gl[0] != 0 && this->group_gap > 0) {
                    int y = a.y + pos - this->bar_gap;
                    if (y >= a.y && y < ct_rect_bottom(a)) {
                        Rect lr = Rect(a.x + margin, y, a.w - margin, 1);
                        buf_text_align(b, lr, gl, this->label_style, this->grp_align.at((size_t)gi));
                    }
                }
                pos += this->group_gap;
            }
            return;
        }

        int labels = (label_size > 0 && a.h > 1) ? 1 : 0;
        int group_labels = (has_group_label && a.h > labels + 1) ? 1 : 0;
        int height = a.h - labels - group_labels;
        if (height < 1) height = 1;
        int pos = 0;
        for (int gi = 0; gi < this->grp_count.length(); gi++) {
            int gcount = this->grp_count.at((size_t)gi);
            if (gcount <= 0) continue;
            int avail = a.w - pos;
            if (avail <= 0) break;
            int maxb = (avail + this->bar_gap) / step;
            int cnt = gcount < maxb ? gcount : maxb;
            if (cnt <= 0) break;
            int gstartp = pos;
            int gstart = this->grp_start.at((size_t)gi);
            for (int bi = 0; bi < cnt; bi++) {
                int bidx = gstart + bi;
                long bval = this->bar_value.at((size_t)bidx);
                const char *blabel = this->bar_label.at((size_t)bidx);
                const char *bdisp = this->bar_display.at((size_t)bidx);
                Style bst = this->bar_style.at((size_t)bidx);
                Style bvst = this->bar_vstyle.at((size_t)bidx);
                Rect r = Rect(a.x + pos, a.y, this->bar_width, height);
                int ticks = scale_ticks(bval, peak, r.h);
                Style st = ct_style_patch(this->bar_base_style, bst);
                for (int row = 0; row < r.h; row++) {
                    int lvl = ticks - row * 8;
                    if (lvl < 0) lvl = 0;
                    if (lvl > 8) lvl = 8;
                    uint32_t cp = bar_symbol(lvl);
                    for (int x = r.x; x < ct_rect_right(r); x++)
                        buf_put(b, x, r.y + r.h - 1 - row, cp, st);
                }
                if (bval > 0) {
                    char vbuf[32];
                    const char *val = bdisp;
                    if (val == (const char *)0) {
                        snprintf(vbuf, sizeof(vbuf), "%ld", bval);
                        val = vbuf;
                    }
                    int vw = text_width(val);
                    if (vw < r.w || (vw == r.w && ticks >= 8)) {
                        Rect vr = Rect(r.x, r.y + r.h - 1, r.w, 1);
                        Style __h57 = ct_style_patch(this->value_style, bvst);
                        buf_text_align(b, vr, val, __h57, ALIGN_CENTER);
                    }
                }
                if (labels && blabel != (const char *)0) {
                    Rect lr = Rect(r.x, r.y + r.h, r.w, 1);
                    buf_text_align(b, lr, blabel, this->label_style, ALIGN_CENTER);
                }
                pos += step;
            }
            const char *gl = this->grp_label.at((size_t)gi);
            if (group_labels && gl != (const char *)0 && gl[0] != 0) {
                Rect lr = Rect(a.x + gstartp, ct_rect_bottom(a) - 1, cnt * step - this->bar_gap, 1);
                if (lr.w > 0) buf_text_align(b, lr, gl, this->label_style, this->grp_align.at((size_t)gi));
            }
            pos += this->group_gap;
        }
    }

    void drop(void) {
        this->bar_value.drop();
        this->bar_label.drop();
        this->bar_display.drop();
        this->bar_style.drop();
        this->bar_vstyle.drop();
        this->grp_start.drop();
        this->grp_count.drop();
        this->grp_label.drop();
        this->grp_align.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Sparkline                                                           */
/* ------------------------------------------------------------------ */

class Sparkline {
    DblList values;
    double maximum;
    Style style;
    int rtl;

    Sparkline() {
        this->maximum = 0.0;
        this->style = Style();
        this->rtl = 0;
    }

    Sparkline(const double *vals, int count, Style st) {
        this->maximum = 0.0;
        this->style = st;
        this->rtl = 0;
        for (int i = 0; i < count; i++) this->values.push(vals[i]);
    }

    void render(Buffer *b, Rect area) {
        Rect __ar5 = b->area();
        Rect a = ct_rect_intersect(area, __ar5);
        if (ct_rect_empty(a) || this->values.length() <= 0) return;
        buf_fill(b, a, ' ', this->style);
        double peak = this->maximum;
        if (peak <= 0.0) {
            for (int i = 0; i < this->values.length(); i++) {
                if (this->values.at((size_t)i) > peak) peak = this->values.at((size_t)i);
            }
        }
        if (peak <= 0.0) peak = 1.0;
        static const uint32_t ticks[9] = {' ', 0x2581u, 0x2582u, 0x2583u, 0x2584u,
                                          0x2585u, 0x2586u, 0x2587u, 0x2588u};
        int cols = this->values.length() < a.w ? this->values.length() : a.w;
        for (int i = 0; i < cols; i++) {
            int x = this->rtl ? ct_rect_right(a) - 1 - i : a.x + i;
            double v = this->values.at((size_t)i);
            if (v < 0.0) v = 0.0;
            int t = (int)(v / peak * (double)(a.h * 8) + 0.5);
            if (t > a.h * 8) t = a.h * 8;
            for (int dy = 0; dy < a.h; dy++) {
                int lvl = t - dy * 8;
                if (lvl < 1) break;
                if (lvl > 8) lvl = 8;
                buf_put(b, x, ct_rect_bottom(a) - 1 - dy, ticks[lvl], this->style);
            }
        }
    }

    void drop(void) {
        this->values.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Scrollbar                                                           */
/* ------------------------------------------------------------------ */

#define SCROLLBAR_VERTICAL_RIGHT   0
#define SCROLLBAR_VERTICAL_LEFT    1
#define SCROLLBAR_HORIZONTAL_TOP   2
#define SCROLLBAR_HORIZONTAL_BOTTOM 3

class Span {
    const char *symbol;
    Style style;

    Span() {
        this->symbol = (const char *)0;
        this->style = Style();
    }

    Span(const char *symbol0, Style st) {
        this->symbol = symbol0;
        this->style = st;
    }
};

class ScrollbarState {
    int length;
    int position;
    int viewport;

    ScrollbarState() {
        this->length = 0;
        this->position = 0;
        this->viewport = 0;
    }

    void next(void) {
        if (this->position < this->length - 1) this->position++;
    }

    void previous(void) {
        if (this->position > 0) this->position--;
    }
};

class Scrollbar {
    int orientation;
    Span begin;
    Span end;
    Span thumb;
    Span track;

    Scrollbar() {
        this->orientation = SCROLLBAR_VERTICAL_RIGHT;
        this->begin = Span("▲", Style());
        this->end = Span("▼", Style());
        this->thumb = Span("█", Style());
        this->track = Span("║", Style());
    }

    void init(void) {
        this->orientation = SCROLLBAR_VERTICAL_RIGHT;
        this->begin = Span("▲", Style());
        this->end = Span("▼", Style());
        this->thumb = Span("█", Style());
        this->track = Span("║", Style());
    }

    void render(Buffer *b, Rect area, ScrollbarState *st) {
        Rect __ar6 = b->area();
        Rect a = ct_rect_intersect(area, __ar6);
        if (ct_rect_empty(a) || st->length <= 0) return;
        int vertical = this->orientation == SCROLLBAR_VERTICAL_LEFT || this->orientation == SCROLLBAR_VERTICAL_RIGHT;
        int size = vertical ? a.h : a.w;
        int first = text_width(this->begin.symbol);
        int track_cells = size - first - text_width(this->end.symbol);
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
                x = this->orientation == SCROLLBAR_VERTICAL_LEFT ? a.x : ct_rect_right(a) - 1;
                y = a.y + i;
            } else {
                y = this->orientation == SCROLLBAR_HORIZONTAL_TOP ? a.y : ct_rect_bottom(a) - 1;
                x = a.x + i;
            }
            Span part = this->track;
            if (i < first) part = this->begin;
            else if (i >= first + track_cells) part = this->end;
            else if (i >= start && i < start + len) part = this->thumb;
            if (part.symbol != (const char *)0 && part.symbol[0] != 0)
                buf_text(b, x, y, 1, part.symbol, part.style);
        }
    }
};

/* ------------------------------------------------------------------ */
/* Clear / Spacer                                                      */
/* ------------------------------------------------------------------ */

static void clear_render(Buffer *b, Rect area) {
    Rect __ar7 = b->area();
    Rect a = ct_rect_intersect(area, __ar7);
    if (ct_rect_empty(a)) return;
    buf_clear_rect(b, a);
}

static void spacer_render(Buffer *b, Rect area, Style st) {
    Rect __ar8 = b->area();
    Rect a = ct_rect_intersect(area, __ar8);
    if (ct_rect_empty(a)) return;
    buf_fill(b, a, ' ', st);
}

/* ------------------------------------------------------------------ */
/* Braille canvas (2x4 sub-pixels per cell)                            */
/* ------------------------------------------------------------------ */

#define CANVAS_POINT  0
#define CANVAS_LINE   1
#define CANVAS_RECT   2
#define CANVAS_CIRCLE 3

static void braille_set_dot(Buffer *g, int x, int y, Style st) {
    int px = g->width() * 2;
    int py = g->height() * 4;
    if (x < 0 || y < 0 || x >= px || y >= py) return;
    int cx = x / 2;
    int cy = y / 4;
    int bx = x % 2;
    int by = y % 4;
    int bit;
    if (bx == 0) bit = by == 0 ? 0 : by == 1 ? 1 : by == 2 ? 2 : 6;
    else bit = by == 0 ? 3 : by == 1 ? 4 : by == 2 ? 5 : 7;
    Cell c = g->get(cx, cy);
    uint32_t bits = 0;
    if (c.cp >= 0x2800u && c.cp <= 0x28FFu) bits = c.cp - 0x2800u;
    if (bits == 0) c.style.fg = st.fg;
    c.style.bg = st.bg;
    c.style.attrs = st.attrs;
    bits = bits | (1u << bit);
    c.cp = 0x2800u + bits;
    g->set(cx, cy, c);
}

static void braille_line(Buffer *g, int x0, int y0, int x1, int y1, Style st) {
    int dx = x1 - x0;
    if (dx < 0) dx = -dx;
    int dy = y1 - y0;
    if (dy < 0) dy = -dy;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    int guard = 0;
    while (guard < 100000) {
        braille_set_dot(g, x0, y0, st);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
        guard++;
    }
}

static void braille_rect(Buffer *g, int x0, int y0, int x1, int y1, Style st, int filled) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (filled) {
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) braille_set_dot(g, x, y, st);
    } else {
        braille_line(g, x0, y0, x1, y0, st);
        braille_line(g, x1, y0, x1, y1, st);
        braille_line(g, x1, y1, x0, y1, st);
        braille_line(g, x0, y1, x0, y0, st);
    }
}

static void braille_circle(Buffer *g, int cx, int cy, int r, Style st, int filled) {
    if (r <= 0) { braille_set_dot(g, cx, cy, st); return; }
    if (filled) {
        for (int y = -r; y <= r; y++)
            for (int x = -r; x <= r; x++)
                if (x * x + y * y <= r * r) braille_set_dot(g, cx + x, cy + y, st);
    } else {
        int x = r;
        int y = 0;
        int err = 1 - r;
        while (x >= y) {
            braille_set_dot(g, cx + x, cy + y, st);
            braille_set_dot(g, cx + y, cy + x, st);
            braille_set_dot(g, cx - y, cy + x, st);
            braille_set_dot(g, cx - x, cy + y, st);
            braille_set_dot(g, cx - x, cy - y, st);
            braille_set_dot(g, cx - y, cy - x, st);
            braille_set_dot(g, cx + y, cy - x, st);
            braille_set_dot(g, cx + x, cy - y, st);
            y++;
            if (err < 0) err += 2 * y + 1;
            else { x--; err += 2 * (y - x) + 1; }
        }
    }
}

static void braille_render(Buffer *g, Buffer *b, Rect area, Style base) {
    for (int cy = 0; cy < g->height(); cy++) {
        for (int cx = 0; cx < g->width(); cx++) {
            Cell c = g->get(cx, cy);
            if (c.cp < 0x2800u || c.cp > 0x28FFu) continue;
            int tx = area.x + cx;
            int ty = area.y + cy;
            if (tx >= area.x + area.w || ty >= area.y + area.h) continue;
            Style __h4 = ct_style_patch(base, c.style);
            buf_put(b, tx, ty, c.cp, __h4);
        }
    }
}

/* Braille glyph for a single dot mask (also used by tests). */
static uint32_t braille_char(int dots) {
    if (dots < 0) dots = 0;
    if (dots > 255) dots = 255;
    return 0x2800u + (uint32_t)dots;
}

/* ------------------------------------------------------------------ */
/* Canvas widget: points / lines / rects / circles in data space       */
/* ------------------------------------------------------------------ */

class CanvasShape {
    int kind;
    double x1;
    double y1;
    double x2;
    double y2;
    Color color;
    int filled;

    CanvasShape() {
        this->kind = CANVAS_POINT;
        this->x1 = 0.0; this->y1 = 0.0; this->x2 = 0.0; this->y2 = 0.0;
        this->color = Color();
        this->filled = 0;
    }
};

class CanvasWidget {
    IntList sh_kind;
    DblList sh_x1;
    DblList sh_y1;
    DblList sh_x2;
    DblList sh_y2;
    StyleList sh_color;
    IntList sh_filled;
    double x_min;
    double x_max;
    double y_min;
    double y_max;

    CanvasWidget() {
        this->x_min = 0.0; this->x_max = 1.0; this->y_min = 0.0; this->y_max = 1.0;
    }

    void init(double xmin, double xmax, double ymin, double ymax) {
        this->sh_kind.clear();
        this->sh_x1.clear(); this->sh_y1.clear(); this->sh_x2.clear(); this->sh_y2.clear();
        this->sh_color.clear();
        this->sh_filled.clear();
        this->x_min = xmin;
        this->x_max = xmax;
        this->y_min = ymin;
        this->y_max = ymax;
    }

    void add_shape(int kind, double x1, double y1, double x2, double y2, Color col, int filled) {
        if (this->sh_kind.length() >= 16) return;
        this->sh_kind.push(kind);
        this->sh_x1.push(x1); this->sh_y1.push(y1); this->sh_x2.push(x2); this->sh_y2.push(y2);
        this->sh_color.push(Style(col, Color(), 0));
        this->sh_filled.push(filled);
    }

    void add_point(double x, double y, Color col) {
        this->add_shape(CANVAS_POINT, x, y, 0.0, 0.0, col, 1);
    }

    void add_line(double x1, double y1, double x2, double y2, Color col) {
        this->add_shape(CANVAS_LINE, x1, y1, x2, y2, col, 0);
    }

    void add_rect(double x1, double y1, double x2, double y2, Color col, int filled) {
        this->add_shape(CANVAS_RECT, x1, y1, x2, y2, col, filled);
    }

    void add_circle(double cx, double cy, double r, Color col, int filled) {
        this->add_shape(CANVAS_CIRCLE, cx, cy, r, 0.0, col, filled);
    }

    int canvas_map_x(double x, int px) {
        double span = this->x_max - this->x_min;
        if (span <= 0.000001) span = 1.0;
        double t = (x - this->x_min) / span;
        int v = (int)(t * (double)(px - 1) + 0.5);
        if (v < 0) v = 0;
        if (v >= px) v = px - 1;
        return v;
    }

    int canvas_map_y(double y, int py) {
        double span = this->y_max - this->y_min;
        if (span <= 0.000001) span = 1.0;
        double t = (this->y_max - y) / span;
        int v = (int)(t * (double)(py - 1) + 0.5);
        if (v < 0) v = 0;
        if (v >= py) v = py - 1;
        return v;
    }

    void render(Buffer *b, Rect area) {
        Rect __ar9 = b->area();
        Rect a = ct_rect_intersect(area, __ar9);
        if (ct_rect_empty(a)) return;
        Style __h10 = Style();
        buf_fill(b, a, ' ', __h10);
        Buffer grid = Buffer();
        if (grid.init(a.w, a.h) != 0) { grid.drop(); return; }
        int gw = grid.width() * 2;
        int gh = grid.height() * 4;
        for (int i = 0; i < this->sh_kind.length(); i++) {
            int kind = this->sh_kind.at((size_t)i);
            double x1 = this->sh_x1.at((size_t)i);
            double y1 = this->sh_y1.at((size_t)i);
            double x2 = this->sh_x2.at((size_t)i);
            double y2 = this->sh_y2.at((size_t)i);
            Style st = this->sh_color.at((size_t)i);
            int filled = this->sh_filled.at((size_t)i);
            if (kind == CANVAS_POINT) {
                int pmx = this->canvas_map_x(x1, gw);
                int pmy = this->canvas_map_y(y1, gh);
                braille_set_dot(&grid, pmx, pmy, st);
            } else if (kind == CANVAS_LINE) {
                int px0 = this->canvas_map_x(x1, gw);
                int py0 = this->canvas_map_y(y1, gh);
                int px1 = this->canvas_map_x(x2, gw);
                int py1 = this->canvas_map_y(y2, gh);
                braille_line(&grid, px0, py0, px1, py1, st);
            } else if (kind == CANVAS_RECT) {
                int rx0 = this->canvas_map_x(x1, gw);
                int ry0 = this->canvas_map_y(y1, gh);
                int rx1 = this->canvas_map_x(x2, gw);
                int ry1 = this->canvas_map_y(y2, gh);
                braille_rect(&grid, rx0, ry0, rx1, ry1, st, filled);
            } else if (kind == CANVAS_CIRCLE) {
                int cx = this->canvas_map_x(x1, gw);
                int cy = this->canvas_map_y(y1, gh);
                double spanx = this->x_max - this->x_min;
                double spany = this->y_max - this->y_min;
                if (spanx <= 0.000001) spanx = 1.0;
                if (spany <= 0.000001) spany = 1.0;
                int rx = (int)(x2 / spanx * (double)(gw - 1) + 0.5);
                int ry = (int)(x2 / spany * (double)(gh - 1) + 0.5);
                int r = rx < ry ? rx : ry;
                if (r < 1) r = 1;
                braille_circle(&grid, cx, cy, r, st, filled);
            }
        }
        Style __h66 = Style();
        braille_render(&grid, b, a, __h66);
        grid.drop();
    }

    void drop(void) {
        this->sh_kind.drop();
        this->sh_x1.drop();
        this->sh_y1.drop();
        this->sh_x2.drop();
        this->sh_y2.drop();
        this->sh_color.drop();
        this->sh_filled.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Chart (braille plot with axes, labels and legend)                   */
/* ------------------------------------------------------------------ */

#define CHART_SCATTER 0
#define CHART_LINE    1
#define CHART_BAR     2

#define CHART_MAX_DATASETS 4
#define CHART_MAX_TICKS 8

class ChartDataset {
    const double *x;
    const double *y;
    int count;
    const char *name;
    Color color;
    int kind;

    ChartDataset() {
        this->x = (const double *)0;
        this->y = (const double *)0;
        this->count = 0;
        this->name = (const char *)0;
        this->color = Color();
        this->kind = CHART_SCATTER;
    }

    ChartDataset(const double *xs, const double *ys, int cnt, const char *nm, Color col, int k) {
        this->x = xs;
        this->y = ys;
        this->count = cnt;
        this->name = nm;
        this->color = col;
        this->kind = k;
    }
};

class Chart {
    DblPtrList ds_x;
    DblPtrList ds_y;
    IntList ds_count;
    StrList ds_name;
    StyleList ds_style;
    IntList ds_kind;
    double x_min;
    double x_max;
    double y_min;
    double y_max;
    const char *x_title;
    const char *y_title;
    DblList x_ticks;
    StrList x_labels;
    DblList y_ticks;
    StrList y_labels;
    int show_legend;
    int show_axes;

    Chart() {
        this->x_min = 0.0; this->x_max = 1.0; this->y_min = 0.0; this->y_max = 1.0;
        this->x_title = "";
        this->y_title = "";
        this->show_legend = 1;
        this->show_axes = 1;
    }

    Chart(double xmin, double xmax, double ymin, double ymax) {
        this->x_min = xmin;
        this->x_max = xmax;
        this->y_min = ymin;
        this->y_max = ymax;
        this->x_title = "";
        this->y_title = "";
        this->show_legend = 1;
        this->show_axes = 1;
    }

    void init(double xmin, double xmax, double ymin, double ymax) {
        this->ds_x.clear(); this->ds_y.clear();
        this->ds_count.clear(); this->ds_name.clear();
        this->ds_style.clear(); this->ds_kind.clear();
        this->x_ticks.clear(); this->x_labels.clear();
        this->y_ticks.clear(); this->y_labels.clear();
        this->x_min = xmin;
        this->x_max = xmax;
        this->y_min = ymin;
        this->y_max = ymax;
        this->x_title = "";
        this->y_title = "";
        this->show_legend = 1;
        this->show_axes = 1;
    }

    void add_dataset(const double *x, const double *y, int count,
                     const char *name, Color col, int kind) {
        if (this->ds_x.length() >= CHART_MAX_DATASETS) return;
        this->ds_x.push(x);
        this->ds_y.push(y);
        this->ds_count.push(count);
        this->ds_name.push(name);
        this->ds_style.push(Style(col, Color(), 0));
        this->ds_kind.push(kind);
    }

    void add_x_tick(double v, const char *label) {
        if (this->x_ticks.length() >= CHART_MAX_TICKS) return;
        this->x_ticks.push(v);
        this->x_labels.push(label);
    }

    void add_y_tick(double v, const char *label) {
        if (this->y_ticks.length() >= CHART_MAX_TICKS) return;
        this->y_ticks.push(v);
        this->y_labels.push(label);
    }

    int chart_map_x(double x, int px) {
        double span = this->x_max - this->x_min;
        if (span <= 0.000001) span = 1.0;
        double t = (x - this->x_min) / span;
        int v = (int)(t * (double)(px - 1) + 0.5);
        if (v < 0) v = 0;
        if (v >= px) v = px - 1;
        return v;
    }

    int chart_map_y(double y, int py) {
        double span = this->y_max - this->y_min;
        if (span <= 0.000001) span = 1.0;
        double t = (this->y_max - y) / span;
        int v = (int)(t * (double)(py - 1) + 0.5);
        if (v < 0) v = 0;
        if (v >= py) v = py - 1;
        return v;
    }

    const char *x_label(int i) {
        return this->x_labels.at((size_t)i);
    }

    const char *y_label(int i) {
        return this->y_labels.at((size_t)i);
    }

    void render(Buffer *b, Rect area) {
        Rect __ar10 = b->area();
        Rect a = ct_rect_intersect(area, __ar10);
        if (ct_rect_empty(a) || a.w < 8 || a.h < 4) return;
        int y_label_w = 0;
        for (int i = 0; i < this->y_ticks.length(); i++) {
            int w = text_width(this->y_label(i));
            if (w > y_label_w) y_label_w = w;
        }
        if (this->show_axes && y_label_w > 0 && y_label_w + 4 < a.w) y_label_w += 2;
        int x_label_h = this->show_axes ? 2 : 0;
        int legend_h = 0;
        if (this->show_legend) {
            for (int i = 0; i < this->ds_x.length(); i++) {
                const char *dn = this->ds_name.at((size_t)i);
                if (dn != (const char *)0 && dn[0] != 0) legend_h = 1;
            }
        }
        int plot_x = a.x + y_label_w + (this->show_axes ? 1 : 0);
        int plot_y = a.y + legend_h;
        int plot_w = ct_rect_right(a) - plot_x;
        int plot_h = ct_rect_bottom(a) - plot_y - x_label_h - 1;
        if (plot_w < 3 || plot_h < 2) return;
        Rect plot = Rect(plot_x, plot_y, plot_w, plot_h);

        if (this->show_axes) {
            Style axis = Style(Color(CT_DGRAY), Color(), 0);
            for (int y = plot.y; y < ct_rect_bottom(plot); y++) buf_put(b, plot.x - 1, y, 0x2502u, axis);
            for (int x = plot.x - 1; x < ct_rect_right(plot); x++) buf_put(b, x, ct_rect_bottom(plot), 0x2500u, axis);
            buf_put(b, plot.x - 1, ct_rect_bottom(plot), 0x2514u, axis);
            for (int i = 0; i < this->y_ticks.length(); i++) {
                int row = this->chart_map_y(this->y_ticks.at((size_t)i), plot.h);
                if (row < 0 || row >= plot.h) continue;
                buf_put(b, plot.x - 2, plot.y + row, 0x253Cu, axis);
                const char *yl = this->y_label(i);
                int lw = text_width(yl);
                int lx = plot.x - 3 - lw;
                Style __h27 = Style(Color(CT_GRAY), Color(), 0);
                if (lx >= a.x) buf_text(b, lx, plot.y + row, lw, yl, __h27);
            }
            for (int i = 0; i < this->x_ticks.length(); i++) {
                int col = this->chart_map_x(this->x_ticks.at((size_t)i), plot.w);
                if (col < 0 || col >= plot.w) continue;
                buf_put(b, plot.x + col, ct_rect_bottom(plot), 0x252Cu, axis);
                const char *xl = this->x_label(i);
                int lw = text_width(xl);
                int lx = plot.x + col - lw / 2;
                Style __h28 = Style(Color(CT_GRAY), Color(), 0);
                if (lx >= a.x && lx + lw <= ct_rect_right(a))
                    buf_text(b, lx, ct_rect_bottom(plot) + 1, lw, xl, __h28);
            }
            if (this->x_title != (const char *)0 && this->x_title[0] != 0 && a.h > x_label_h + 1) {
                Rect __h58 = Rect(a.x, ct_rect_bottom(a) - 1, a.w, 1);
                Style __h59 = Style(Color(CT_DGRAY), Color(), 0);
                buf_text_align(b, __h58, this->x_title, __h59, ALIGN_CENTER);
            }
        }

        Buffer grid = Buffer();
        if (grid.init(plot.w, plot.h) != 0) { grid.drop(); return; }
        int gw = grid.width() * 2;
        int gh = grid.height() * 4;
        for (int si = 0; si < this->ds_x.length(); si++) {
            const double *dx = this->ds_x.at((size_t)si);
            const double *dy = this->ds_y.at((size_t)si);
            int dc = this->ds_count.at((size_t)si);
            Style st = this->ds_style.at((size_t)si);
            int dk = this->ds_kind.at((size_t)si);
            if (dk == CHART_BAR) {
                int base = this->chart_map_y(this->y_min, gh);
                for (int i = 0; i < dc - 1; i++) {
                    int x0 = this->chart_map_x(dx[i], gw);
                    int x1 = this->chart_map_x(dx[i + 1], gw);
                    int top = this->chart_map_y(dy[i], gh);
                    if (x1 <= x0) x1 = x0 + 1;
                    braille_rect(&grid, x0, top, x1 - 1, base, st, 1);
                }
            } else if (dk == CHART_LINE) {
                for (int i = 0; i + 1 < dc; i++) {
                    int x0 = this->chart_map_x(dx[i], gw);
                    int y0 = this->chart_map_y(dy[i], gh);
                    int x1 = this->chart_map_x(dx[i + 1], gw);
                    int y1 = this->chart_map_y(dy[i + 1], gh);
                    braille_line(&grid, x0, y0, x1, y1, st);
                }
            } else {
                for (int i = 0; i < dc; i++) {
                    int x = this->chart_map_x(dx[i], gw);
                    int y = this->chart_map_y(dy[i], gh);
                    braille_set_dot(&grid, x, y, st);
                    braille_set_dot(&grid, x + 1, y, st);
                    braille_set_dot(&grid, x, y + 1, st);
                    braille_set_dot(&grid, x + 1, y + 1, st);
                }
            }
        }
        Style __h67 = Style();
        braille_render(&grid, b, plot, __h67);
        grid.drop();

        if (legend_h) {
            int x = a.x;
            for (int i = 0; i < this->ds_x.length(); i++) {
                const char *dn = this->ds_name.at((size_t)i);
                Style dst = this->ds_style.at((size_t)i);
                if (dn == (const char *)0 || dn[0] == 0) continue;
                buf_put(b, x, a.y, 0x25A0u, dst);
                x += 2;
                x += buf_text(b, x, a.y, ct_rect_right(a) - x, dn, dst);
                x += 2;
            }
        }
    }

    void drop(void) {
        this->ds_x.drop();
        this->ds_y.drop();
        this->ds_count.drop();
        this->ds_name.drop();
        this->ds_style.drop();
        this->ds_kind.drop();
        this->x_ticks.drop();
        this->x_labels.drop();
        this->y_ticks.drop();
        this->y_labels.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Calendar                                                            */
/* ------------------------------------------------------------------ */

static int cal_is_leap(int y) {
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

static const int CAL_MDAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
static const char *const CAL_MONTHS[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

static int cal_days_in_month(int y, int m) {
    if (m == 1 && cal_is_leap(y)) return 29;
    if (m < 0 || m > 11) return 30;
    return CAL_MDAYS[m];
}

/* Day of week for the first of the month, Monday = 0. */
static int cal_first_weekday(int y, int m) {
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    int yy = y;
    if (m < 2) yy -= 1;
    int dow = (yy + yy / 4 - yy / 100 + yy / 400 + t[m] + 1) % 7; /* 0 = Sunday */
    return (dow + 6) % 7; /* Monday = 0 */
}

class Calendar {
    int year;
    int month;
    int day;
    IntList event_days;
    Style style;
    Style header_style;
    Style highlight_style;
    Style event_style;

    Calendar() {
        this->year = 0;
        this->month = 0;
        this->day = 1;
        this->style = Style();
        this->header_style = Style(Color(CT_LBLUE), Color(), ATTR_BOLD);
        this->highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        this->event_style = Style(Color(CT_LCYAN), Color(), 0);
    }

    Calendar(int y, int m, int d) {
        this->year = y;
        this->month = m;
        this->day = d;
        this->style = Style();
        this->header_style = Style(Color(CT_LBLUE), Color(), ATTR_BOLD);
        this->highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        this->event_style = Style(Color(CT_LCYAN), Color(), 0);
    }

    void init(int y, int m, int d) {
        int zy = y; int zm = m; int zd = d;
        (void)zy; (void)zm; (void)zd;
        this->year = y;
        this->month = m;
        this->day = d;
        this->event_days.clear();
        this->style = Style();
        this->header_style = Style(Color(CT_LBLUE), Color(), ATTR_BOLD);
        this->highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        this->event_style = Style(Color(CT_LCYAN), Color(), 0);
    }

    void add_event(int d) {
        this->event_days.push(d);
    }

    int has_event(int d) {
        for (int i = 0; i < this->event_days.length(); i++) if (this->event_days.at((size_t)i) == d) return 1;
        return 0;
    }

    void render(Buffer *b, Rect area) {
        Rect __ar11 = b->area();
        Rect a = ct_rect_intersect(area, __ar11);
        if (ct_rect_empty(a)) return;
        buf_fill(b, a, ' ', this->style);
        char head[64];
        snprintf(head, sizeof(head), "%s %d", CAL_MONTHS[this->month], this->year);
        Rect __h60 = Rect(a.x, a.y, a.w, 1);
        buf_text_align(b, __h60, head, this->header_style, ALIGN_CENTER);
        static const char *const wd[7] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
        int start = a.y + 1;
        if (start >= ct_rect_bottom(a)) return;
        for (int i = 0; i < 7; i++) {
            Rect cellr = Rect(a.x + i * 3, start, 3, 1);
            if (cellr.x + 3 > ct_rect_right(a)) break;
            buf_text_align(b, cellr, wd[i], this->header_style, ALIGN_CENTER);
        }
        int first = cal_first_weekday(this->year, this->month);
        int ndays = cal_days_in_month(this->year, this->month);
        int row = start + 1;
        int col = first;
        for (int day = 1; day <= ndays; day++) {
            if (row >= ct_rect_bottom(a)) break;
            int x = a.x + col * 3;
            if (x + 3 <= ct_rect_right(a)) {
                char lbl[8];
                snprintf(lbl, sizeof(lbl), "%2d ", day);
                Style st = this->style;
                if (this->has_event(day)) st = ct_style_patch(st, this->event_style);
                if (day == this->day) {
                    Rect __h11 = Rect(x, row, 3, 1);
                    buf_fill(b, __h11, ' ', this->highlight_style);
                    st = this->highlight_style;
                }
                buf_text(b, x, row, 3, lbl, st);
            }
            col++;
            if (col == 7) { col = 0; row++; }
        }
    }

    void drop(void) {
        this->event_days.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Throbber (spinner) and LineGauge                                    */
/* ------------------------------------------------------------------ */

static const char *const THROBBER_BRAILLE[10] = {
    "⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"
};
static const char *const THROBBER_DOTS[8] = {"⣾", "⣽", "⣻", "⢿", "⡿", "⣟", "⣯", "⣷"};

class Throbber {
    StrList frames;
    Style style;
    const char *label;

    Throbber() {
        this->style = Style();
        this->label = (const char *)0;
        for (int i = 0; i < 10; i++) this->frames.push(THROBBER_BRAILLE[i]);
    }

    Throbber(Style st, const char *label0) {
        this->style = st;
        this->label = label0;
        for (int i = 0; i < 10; i++) this->frames.push(THROBBER_BRAILLE[i]);
    }

    void init(Style st, const char *label0) {
        this->style = st;
        this->label = label0;
        this->frames.clear();
        for (int i = 0; i < 10; i++) this->frames.push(THROBBER_BRAILLE[i]);
    }

    int count(void) {
        return this->frames.length();
    }

    void render(Buffer *b, Rect area, int frame) {
        if (ct_rect_empty(area) || this->frames.length() <= 0) return;
        int idx = frame % this->frames.length();
        if (idx < 0) idx += this->frames.length();
        int x = area.x;
        const char *fs = this->frames.at((size_t)idx);
        buf_text(b, x, area.y, area.w, fs, this->style);
        x += 2;
        if (this->label != (const char *)0) buf_text(b, x, area.y, ct_rect_right(area) - x, this->label, this->style);
    }

    void drop(void) {
        this->frames.drop();
    }
};

class LineGauge {
    double ratio;
    Style line_style;
    Style filled_style;
    Style label_style;
    const char *label;

    LineGauge() {
        this->ratio = 0.0;
        this->line_style = Style(Color(CT_GRAY), Color(), 0);
        this->filled_style = Style(Color(CT_LGREEN), Color(), ATTR_BOLD);
        this->label_style = Style(Color(CT_WHITE), Color(), 0);
        this->label = (const char *)0;
    }

    LineGauge(double ratio0, const char *label0) {
        this->ratio = ratio0;
        this->line_style = Style(Color(CT_GRAY), Color(), 0);
        this->filled_style = Style(Color(CT_LGREEN), Color(), ATTR_BOLD);
        this->label_style = Style(Color(CT_WHITE), Color(), 0);
        this->label = label0;
    }

    void init(double ratio0, const char *label0) {
        this->ratio = ratio0;
        this->line_style = Style(Color(CT_GRAY), Color(), 0);
        this->filled_style = Style(Color(CT_LGREEN), Color(), ATTR_BOLD);
        this->label_style = Style(Color(CT_WHITE), Color(), 0);
        this->label = label0;
    }

    void render(Buffer *b, Rect area) {
        Rect __ar12 = b->area();
        Rect a = ct_rect_intersect(area, __ar12);
        if (ct_rect_empty(a) || a.w < 3) return;
        double ratio = this->ratio;
        if (ratio < 0.0) ratio = 0.0;
        if (ratio > 1.0) ratio = 1.0;
        int inner = a.w - 2;
        int filled = (int)((double)inner * ratio + 0.5);
        if (filled > inner) filled = inner;
        buf_put(b, a.x, a.y, 0x251Cu, this->line_style);
        for (int i = 0; i < inner; i++) {
            if (i < filled) buf_put(b, a.x + 1 + i, a.y, 0x2501u, this->filled_style);
            else buf_put(b, a.x + 1 + i, a.y, 0x2500u, this->line_style);
        }
        buf_put(b, a.x + a.w - 1, a.y, 0x2524u, this->line_style);
        char lbuf[64];
        const char *label = this->label;
        if (label == (const char *)0) {
            snprintf(lbuf, sizeof(lbuf), "%d%%", (int)(ratio * 100.0 + 0.5));
            label = lbuf;
        }
        int lw = text_width(label);
        if (lw <= inner) {
            int x = a.x + 1 + (inner - lw) / 2;
            for (int i = 0; i < lw; i++) buf_put(b, x + i, a.y, ' ', this->label_style);
            buf_text(b, x, a.y, lw, label, this->label_style);
        }
    }
};

/* ------------------------------------------------------------------ */
/* Tree (flattened TreeItem list with expand / collapse)               */
/* ------------------------------------------------------------------ */

class TreeItem {
    const char *label;
    int depth;
    int expanded;
    Style style;

    TreeItem() {
        this->label = (const char *)0;
        this->depth = 0;
        this->expanded = 1;
        this->style = Style();
    }

    TreeItem(const char *label0, int depth0, int expanded0, Style st) {
        this->label = label0;
        this->depth = depth0;
        this->expanded = expanded0;
        this->style = st;
    }
};

class Tree {
    StrList item_label;
    IntList item_depth;
    IntList item_expanded;
    StyleList item_style;
    Style style;
    Style highlight_style;
    const char *highlight_symbol;
    int highlight_spacing;

    Tree() {
        this->style = Style();
        this->highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        this->highlight_symbol = "▸ ";
        this->highlight_spacing = 1;
    }

    void init(void) {
        this->item_label.clear();
        this->item_depth.clear();
        this->item_expanded.clear();
        this->item_style.clear();
        this->style = Style();
        this->highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        this->highlight_symbol = "▸ ";
        this->highlight_spacing = 1;
    }

    void add_item(const char *label, int depth, int expanded, Style st) {
        this->item_label.push(label);
        this->item_depth.push(depth);
        this->item_expanded.push(expanded);
        this->item_style.push(st);
    }

    int count(void) {
        return this->item_label.length();
    }

    void render(Buffer *b, Rect area, ListState *st) {
        if (ct_rect_empty(area) || this->item_label.length() <= 0) return;
        buf_fill(b, area, ' ', this->style);
        int expanded_stack[16];
        for (int i = 0; i < 16; i++) expanded_stack[i] = 1;
        int visible = 0;
        int sel_visible = -1;
        int scroll = st->offset;
        for (int pass = 0; pass < 2; pass++) {
            visible = 0;
            for (int i = 0; i < this->item_label.length(); i++) {
                int d = this->item_depth.at((size_t)i);
                int exp = this->item_expanded.at((size_t)i);
                if (d < 0) d = 0;
                if (d > 15) d = 15;
                int hidden = 0;
                for (int k = 0; k < d; k++) if (!expanded_stack[k]) hidden = 1;
                expanded_stack[d] = exp;
                if (hidden) continue;
                int is_selected = (st->selected >= 0 && visible == st->selected);
                if (pass == 0) {
                    if (is_selected) sel_visible = visible;
                } else {
                    if (is_selected) {
                        if (visible < scroll) scroll = visible;
                        if (visible >= scroll + area.h) scroll = visible - area.h + 1;
                        if (scroll < 0) scroll = 0;
                    }
                }
                visible++;
            }
        }
        if (scroll > 0) { st->offset = scroll; }
        int max_scroll = visible > area.h ? visible - area.h : 0;
        if (scroll > max_scroll) scroll = max_scroll;
        st->offset = scroll;

        for (int i = 0; i < 16; i++) expanded_stack[i] = 1;
        visible = 0;
        const char *sym = this->highlight_symbol != (const char *)0 ? this->highlight_symbol : "";
        int prefix_w = text_width(sym);
        if (this->highlight_spacing == 2) prefix_w = 0;
        if (prefix_w > area.w) prefix_w = area.w;
        for (int i = 0; i < this->item_label.length(); i++) {
            int d = this->item_depth.at((size_t)i);
            int exp = this->item_expanded.at((size_t)i);
            Style ist = this->item_style.at((size_t)i);
            const char *ilbl = this->item_label.at((size_t)i);
            if (d < 0) d = 0;
            if (d > 15) d = 15;
            int hidden = 0;
            for (int k = 0; k < d; k++) if (!expanded_stack[k]) hidden = 1;
            expanded_stack[d] = exp;
            if (hidden) continue;
            int row = visible - scroll;
            visible++;
            if (row < 0 || row >= area.h) continue;
            int selected = st->selected >= 0 && visible - 1 == st->selected;
            Style rowst = selected ? ct_style_patch(this->style, this->highlight_style) : this->style;
            Rect __h12 = ct_rect_row(area, row);
            if (selected) buf_fill(b, __h12, ' ', this->highlight_style);
            int x = area.x;
            if (prefix_w > 0 && selected) buf_text(b, x, area.y + row, prefix_w, sym, rowst);
            x += prefix_w;
            char line[512];
            int n = 0;
            for (int k = 0; k < d; k++) {
                if (n + 3 < 512) { line[n++] = ' '; line[n++] = ' '; }
            }
            if (d > 0) {
                int is_last = 1;
                for (int j = i + 1; j < this->item_label.length(); j++) {
                    int jd = this->item_depth.at((size_t)j);
                    if (jd < d) break;
                    if (jd == d) { is_last = 0; break; }
                }
                const char *conn = is_last ? "└─ " : "├─ ";
                for (int k = 0; conn[k] != 0 && n + 1 < 512; k++) line[n++] = conn[k];
            }
            const char *lbl = ilbl != (const char *)0 ? ilbl : "";
            for (int k = 0; lbl[k] != 0 && n + 1 < 512; k++) line[n++] = lbl[k];
            line[n] = 0;
            Style __h29 = ct_style_patch(rowst, ist);
            buf_text(b, x, area.y + row, ct_rect_right(area) - x, line, __h29);
        }
    }

    void drop(void) {
        this->item_label.drop();
        this->item_depth.drop();
        this->item_expanded.drop();
        this->item_style.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Input field (TextEdit-like helper with cursor + key handling)       */
/* ------------------------------------------------------------------ */

#define INPUT_MAX 256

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

class KeyEvent {
    int code;
    uint32_t ch;
    int mods;

    KeyEvent() {
        this->code = KEY_UNKNOWN;
        this->ch = 0;
        this->mods = 0;
    }

    KeyEvent(int c, uint32_t ch0, int m) {
        this->code = c;
        this->ch = ch0;
        this->mods = m;
    }
};


class InputState {
    CharList text;
    int cursor;
    int scroll;
    Style style;
    Style cursor_style;
    const char *placeholder;
    int focused;

    InputState() {
        this->cursor = 0;
        this->scroll = 0;
        this->style = Style();
        this->cursor_style = Style(Color(), Color(), ATTR_REVERSED);
        this->placeholder = "";
        this->focused = 1;
    }

    void init(const char *initial) {
        this->text.clear();
        if (initial != (const char *)0) {
            int n = (int)strlen(initial);
            if (n > INPUT_MAX - 1) n = INPUT_MAX - 1;
            for (int i = 0; i < n; i++) this->text.push(initial[i]);
        }
        this->cursor = this->text.length();
        this->scroll = 0;
        this->style = Style();
        this->cursor_style = Style(Color(), Color(), ATTR_REVERSED);
        this->placeholder = "";
        this->focused = 1;
    }

    int text_len(void) {
        return this->text.length();
    }

    int prev_cp(int pos) {
        if (pos <= 0) return 0;
        pos--;
        while (pos > 0 && ((unsigned char)this->text.at((size_t)pos) & 0xC0u) == 0x80u) pos--;
        return pos;
    }

    int next_cp(int pos) {
        if (pos >= this->text.length()) return this->text.length();
        pos++;
        while (pos < this->text.length() && ((unsigned char)this->text.at((size_t)pos) & 0xC0u) == 0x80u) pos++;
        return pos;
    }

    void move_left(int word) {
        if (word) {
            while (this->cursor > 0 && this->text.at((size_t)(this->cursor - 1)) == ' ') this->cursor--;
            while (this->cursor > 0 && this->text.at((size_t)(this->cursor - 1)) != ' ') this->cursor = this->prev_cp(this->cursor);
        } else {
            this->cursor = this->prev_cp(this->cursor);
        }
    }

    void move_right(int word) {
        if (word) {
            while (this->cursor < this->text.length() && this->text.at((size_t)this->cursor) == ' ') this->cursor++;
            while (this->cursor < this->text.length() && this->text.at((size_t)this->cursor) != ' ') this->cursor = this->next_cp(this->cursor);
        } else {
            this->cursor = this->next_cp(this->cursor);
        }
    }

    int insert_bytes(const char *bytes, int n) {
        if (n <= 0 || this->text.length() + n > INPUT_MAX - 1) return 0;
        if (this->cursor < 0) this->cursor = 0;
        if (this->cursor > this->text.length()) this->cursor = this->text.length();
        char old[INPUT_MAX];
        int oldlen = this->text.length();
        for (int i = 0; i < oldlen; i++) old[i] = this->text.at((size_t)i);
        this->text.clear();
        for (int i = 0; i < this->cursor; i++) this->text.push(old[i]);
        for (int i = 0; i < n; i++) this->text.push(bytes[i]);
        for (int i = this->cursor; i < oldlen; i++) this->text.push(old[i]);
        this->cursor += n;
        return 1;
    }

    int insert_cp(uint32_t cp) {
        char tmp[4];
        int n = ct_utf8_encode(cp, tmp);
        return this->insert_bytes(tmp, n);
    }

    int backspace(void) {
        if (this->cursor <= 0) return 0;
        int prev = this->prev_cp(this->cursor);
        int n = this->cursor - prev;
        char old[INPUT_MAX];
        int oldlen = this->text.length();
        for (int i = 0; i < oldlen; i++) old[i] = this->text.at((size_t)i);
        this->text.clear();
        for (int i = 0; i < prev; i++) this->text.push(old[i]);
        for (int i = this->cursor; i < oldlen; i++) this->text.push(old[i]);
        this->cursor = prev;
        (void)n;
        return 1;
    }

    int del(void) {
        if (this->cursor >= this->text.length()) return 0;
        int next = this->next_cp(this->cursor);
        char old[INPUT_MAX];
        int oldlen = this->text.length();
        for (int i = 0; i < oldlen; i++) old[i] = this->text.at((size_t)i);
        this->text.clear();
        for (int i = 0; i < this->cursor; i++) this->text.push(old[i]);
        for (int i = next; i < oldlen; i++) this->text.push(old[i]);
        return 1;
    }

    void render(Buffer *b, Rect area) {
        Rect __ar13 = b->area();
        Rect a = ct_rect_intersect(area, __ar13);
        if (ct_rect_empty(a)) return;
        buf_fill(b, a, ' ', this->style);
        if (this->text.length() == 0 && this->placeholder != (const char *)0 && this->placeholder[0] != 0) {
            Style __h30 = Style(Color(CT_DGRAY), Color(), 0);
            buf_text(b, a.x, a.y, a.w, this->placeholder, __h30);
        }
        int curw = text_width_n(this->text.c_str(), this->cursor);
        if (curw < this->scroll) this->scroll = curw;
        if (curw >= this->scroll + a.w) this->scroll = curw - a.w + 1;
        if (this->scroll < 0) this->scroll = 0;
        buf_text_n(b, a.x, a.y, a.w, this->text.c_str(), this->text.length(), this->scroll, this->style);
        if (this->focused) {
            int cx = curw - this->scroll;
            if (cx >= 0 && cx < a.w) {
                uint32_t cp = ' ';
                if (this->cursor < this->text.length()) {
                    int used = ct_utf8_decode(this->text.c_str() + this->cursor, &cp);
                    (void)used;
                }
                Style __h5 = ct_style_patch(this->style, this->cursor_style);
                buf_put(b, a.x + cx, a.y, cp, __h5);
            }
        }
    }
    int handle_key(KeyEvent k) {
        if (k.code == KEY_CHAR) {
            if (k.mods & KEY_MOD_CONTROL) {
                if (k.ch == 'a') { this->cursor = 0; return 1; }
                if (k.ch == 'e') { this->cursor = this->text.length(); return 1; }
                if (k.ch == 'u') { this->text.clear(); this->cursor = 0; return 1; }
                if (k.ch == 'w') {
                    int before = this->cursor;
                    this->move_left(1);
                    int n = before - this->cursor;
                    if (n > 0) {
                        char old[INPUT_MAX];
                        int oldlen = this->text.length();
                        for (int i = 0; i < oldlen; i++) old[i] = this->text.at((size_t)i);
                        this->text.clear();
                        for (int i = 0; i < this->cursor; i++) this->text.push(old[i]);
                        for (int i = before; i < oldlen; i++) this->text.push(old[i]);
                    }
                    return 1;
                }
                if (k.ch == 'k') {
                    char old[INPUT_MAX];
                    int oldlen = this->text.length();
                    for (int i = 0; i < oldlen; i++) old[i] = this->text.at((size_t)i);
                    this->text.clear();
                    for (int i = 0; i < this->cursor; i++) this->text.push(old[i]);
                    return 1;
                }
                return 0;
            }
            if (k.mods & KEY_MOD_ALT) {
                if (k.ch == 'b') { this->move_left(1); return 1; }
                if (k.ch == 'f') { this->move_right(1); return 1; }
                return 0;
            }
            return this->insert_cp(k.ch);
        }
        if (k.code == KEY_BACKSPACE) return this->backspace();
        if (k.code == KEY_DELETE) return this->del();
        if (k.code == KEY_LEFT) { this->move_left(0); return 1; }
        if (k.code == KEY_RIGHT) { this->move_right(0); return 1; }
        if (k.code == KEY_HOME) { this->cursor = 0; return 1; }
        if (k.code == KEY_END) { this->cursor = this->text.length(); return 1; }
        return 0;
    }


    void drop(void) {
        this->text.drop();
    }
};

/* ------------------------------------------------------------------ */
/* ANSI writer (diff + full)                                           */
/* ------------------------------------------------------------------ */

static void ct_emit_color(Out *o, Color c, int fg) {
    if (ct_color_is_default(c)) return;
    if (c.kind == COLOR_KIND_RGB) {
        o->printf(";%d;2;%d;%d;%d", fg ? 38 : 48, (int)c.r, (int)c.g, (int)c.b);
        return;
    }
    if (c.index < 8) o->printf(";%d", (fg ? 30 : 40) + (int)c.index);
    else if (c.index < 16) o->printf(";%d", (fg ? 90 : 100) + ((int)c.index - 8));
    else o->printf(";%d;5;%d", fg ? 38 : 48, (int)c.index);
}

static void ct_emit_sgr(Out *o, Style s) {
    o->append("\x1b[0");
    if (s.attrs & ATTR_BOLD) o->append(";1");
    if (s.attrs & ATTR_DIM) o->append(";2");
    if (s.attrs & ATTR_ITALIC) o->append(";3");
    if (s.attrs & ATTR_UNDERLINED) o->append(";4");
    if (s.attrs & ATTR_SLOW_BLINK) o->append(";5");
    if (s.attrs & ATTR_RAPID_BLINK) o->append(";6");
    if (s.attrs & ATTR_REVERSED) o->append(";7");
    if (s.attrs & ATTR_HIDDEN) o->append(";8");
    if (s.attrs & ATTR_CROSSED_OUT) o->append(";9");
    ct_emit_color(o, s.fg, 1);
    ct_emit_color(o, s.bg, 0);
    o->append("m");
}



/* Emit only cells that differ from `prev` (or all cells when has_prev is 0).
 * Consecutive changed cells in a row with the same style are coalesced. */
static void ct_diff_at(Buffer *prev, Buffer *cur, Out *out, int has_prev, int ox, int oy) {
    Style cur_st = Style();
    ct_emit_sgr(out, cur_st);
    for (int y = 0; y < cur->height(); y++) {
        int x = 0;
        while (x < cur->width()) {
            Cell c = cur->get(x, y);
            if (has_prev && c.eq(prev->get(x, y))) {
                x++;
                continue;
            }
            if (c.cp == 0) { /* continuation cell of a wide glyph already emitted */
                x++;
                continue;
            }
            out->printf("\x1b[%d;%dH", y + oy + 1, x + ox + 1);
            Style want = c.style;
            if (!want.eq(cur_st)) {
                ct_emit_sgr(out, want);
                cur_st = want;
            }
            out->append_cp(c.cp);
            x++;
            while (x < cur->width()) {
                Cell n = cur->get(x, y);
                if (has_prev && n.eq(prev->get(x, y))) break;
                if (n.cp == 0) break;
                if (!n.style.eq(cur_st)) break;
                out->append_cp(n.cp);
                x++;
            }
        }
    }
    out->append("\x1b[0m");
}

static void ct_diff(Buffer *prev, Buffer *cur, Out *out, int has_prev) {
    ct_diff_at(prev, cur, out, has_prev, 0, 0);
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
    int ox;
    int oy;
    int cursor_visible;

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
        this->ox = 0;
        this->oy = 0;
        this->cursor_visible = 0;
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
        } else if (this->ox != 0 || this->oy != 0) {
            ct_diff_at(this->prev, this->cur, out, this->full ? 0 : 1, this->ox, this->oy);
        } else {
            ansi_backend_present(this->prev, this->cur, out, this->full);
        }
        Buffer *tmp = this->prev;
        this->prev = this->cur;
        this->cur = tmp;
        this->full = 0;
        this->frames++;
    }

    /* Place the rendered frame at (ox, oy) on the real terminal: an inline
     * viewport instead of the full alternate screen. */
    void set_viewport(int x, int y) {
        this->ox = x;
        this->oy = y;
        this->full = 1;
    }

    void cursor_to(Out *out, int x, int y) {
        out->printf("\x1b[%d;%dH", y + 1, x + 1);
    }

    void show_cursor(Out *out) {
        out->append("\x1b[?25h");
        this->cursor_visible = 1;
    }

    void hide_cursor(Out *out) {
        out->append("\x1b[?25l");
        this->cursor_visible = 0;
    }

    void clear(Out *out) {
        out->append("\x1b[2J\x1b[H");
    }

    void enter_alternate(Out *out) {
        out->append("\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H");
    }

    void leave_alternate(Out *out) {
        out->append("\x1b[0m\x1b[?25h\x1b[?1049l");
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

enum {
    MOUSE_DOWN = 0, MOUSE_UP, MOUSE_DRAG, MOUSE_MOVED,
    MOUSE_SCROLL_UP, MOUSE_SCROLL_DOWN, MOUSE_SCROLL_LEFT, MOUSE_SCROLL_RIGHT
};

class MouseEvent {
    int kind;
    int button;
    int x;
    int y;
    int mods;

    MouseEvent() {
        this->kind = MOUSE_DOWN;
        this->button = 0;
        this->x = 0;
        this->y = 0;
        this->mods = 0;
    }
};

enum { EVENT_KEY = 0, EVENT_MOUSE, EVENT_RESIZE, EVENT_TICK, EVENT_FOCUS, EVENT_PASTE };

class Event {
    int kind;
    KeyEvent key;
    MouseEvent mouse;
    Rect resize;
    int focus;
    string<arena> paste;

    Event() {
        this->kind = EVENT_TICK;
        this->key = KeyEvent();
        this->mouse = MouseEvent();
        this->resize = Rect();
        this->focus = 0;
    }

    void set_key_special(int code, int mods) {
        this->kind = EVENT_KEY;
        this->key = KeyEvent(code, 0, mods);
    }

    void drop(void) {
        this->paste.drop();
    }
};

class EventQueue {
    vector<int, arena> kinds;
    vector<int, arena> key_codes;
    vector<uint32_t, arena> key_chs;
    vector<int, arena> key_mods;
    vector<int, arena> mouse_kinds;
    vector<int, arena> mouse_buttons;
    vector<int, arena> mouse_xs;
    vector<int, arena> mouse_ys;
    vector<int, arena> mouse_mods;
    RectList resizes;
    vector<int, arena> focuses;
    vector<const char *, arena> pastes;

    EventQueue() {
    }

    void drop(void) {
        this->kinds.drop();
        this->key_codes.drop();
        this->key_chs.drop();
        this->key_mods.drop();
        this->mouse_kinds.drop();
        this->mouse_buttons.drop();
        this->mouse_xs.drop();
        this->mouse_ys.drop();
        this->mouse_mods.drop();
        this->resizes.drop();
        this->focuses.drop();
        this->pastes.drop();
    }

    void clear(void) {
        this->kinds.clear();
        this->key_codes.clear();
        this->key_chs.clear();
        this->key_mods.clear();
        this->mouse_kinds.clear();
        this->mouse_buttons.clear();
        this->mouse_xs.clear();
        this->mouse_ys.clear();
        this->mouse_mods.clear();
        this->resizes.clear();
        this->focuses.clear();
        this->pastes.clear();
    }

    int size(void) {
        return this->kinds.length();
    }

    void push_event(Event *ev) {
        this->kinds.push(ev->kind);
        this->key_codes.push(ev->key.code);
        this->key_chs.push(ev->key.ch);
        this->key_mods.push(ev->key.mods);
        this->mouse_kinds.push(ev->mouse.kind);
        this->mouse_buttons.push(ev->mouse.button);
        this->mouse_xs.push(ev->mouse.x);
        this->mouse_ys.push(ev->mouse.y);
        this->mouse_mods.push(ev->mouse.mods);
        this->resizes.push(ev->resize);
        this->focuses.push(ev->focus);
        this->pastes.push(strdup(ev->paste.c_str()));
    }

    int kind_at(int i) { return this->kinds.at((size_t)i); }
    KeyEvent key_at(int i) { return KeyEvent(this->key_codes.at((size_t)i), this->key_chs.at((size_t)i), this->key_mods.at((size_t)i)); }
    MouseEvent mouse_at(int i) {
        MouseEvent m = MouseEvent();
        m.kind = this->mouse_kinds.at((size_t)i);
        m.button = this->mouse_buttons.at((size_t)i);
        m.x = this->mouse_xs.at((size_t)i);
        m.y = this->mouse_ys.at((size_t)i);
        m.mods = this->mouse_mods.at((size_t)i);
        return m;
    }
    Rect resize_at(int i) { return this->resizes.at((size_t)i); }
    int focus_at(int i) { return this->focuses.at((size_t)i); }
    const char *paste_at(int i) {
        return this->pastes.at((size_t)i);
    }
};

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


/* Decode complete terminal events from `input`. Returns the number of events
 * written and stores the number of bytes consumed in *consumed; any trailing
 * incomplete escape sequence is left unconsumed for the next call. */
static int event_decode(const char *input, size_t len, EventQueue *out, int max_out, size_t *consumed) {
    size_t i = 0;
    int count = 0;
    while (i < len && count < max_out) {
        unsigned char c = (unsigned char)input[i];
        Event ev = Event();
        if (c == 0x1b) {
            if (i + 1 >= len) {
                ev.kind = EVENT_KEY;
                ev.key = KeyEvent(KEY_ESC, 0, 0);
                out->push_event(&ev); count++;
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
                    if (pay > 255) pay = 255;
                    for (size_t pi = 0; pi < pay; pi++) ev.paste.push(input[body + pi]);
                    out->push_event(&ev); count++;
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
                        out->push_event(&ev); count++;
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
                    ev.set_key_special(code, mods);
                    handled = 1;
                } else if (fin == 'H' || fin == 'F') {
                    ev.set_key_special(fin == 'H' ? KEY_HOME : KEY_END, mods);
                    handled = 1;
                } else if (fin == 'Z') {
                    ev.set_key_special(KEY_BACKTAB, mods | KEY_MOD_SHIFT);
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
                    ev.set_key_special(KEY_F1 + (fin - 'P'), mods);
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
                        ev.set_key_special(code, mods);
                        handled = 1;
                    }
                } else if (fin == 'u') {
                    int cpnum = (int)strtol(params, (char **)0, 10);
                    if (cpnum > 0) {
                        ev.kind = EVENT_KEY;
                        ev.key = KeyEvent(KEY_CHAR, (uint32_t)cpnum, mods);
                        handled = 1;
                    }
                }
                if (handled) out->push_event(&ev); count++;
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
                    ev.key = KeyEvent(code, 0, 0);
                    out->push_event(&ev); count++;
                }
                i += 3;
                continue;
            } else if (n1 == 0x1b) {
                ev.kind = EVENT_KEY;
                ev.key = KeyEvent(KEY_ESC, 0, 0);
                out->push_event(&ev); count++;
                i++;
                continue;
            } else {
                uint32_t cp = 0;
                int used = 1;
                if (!decode_utf8_avail((const unsigned char *)(input + i + 1), len - i - 1, &cp, &used))
                    break;
                ev.kind = EVENT_KEY;
                ev.key = KeyEvent(KEY_CHAR, cp, KEY_MOD_ALT);
                out->push_event(&ev); count++;
                i += 1 + (size_t)used;
                continue;
            }
        }

        if (c == 9) {
            ev.kind = EVENT_KEY;
            ev.key = KeyEvent(KEY_TAB, 0, 0);
            out->push_event(&ev); count++;
            i++;
            continue;
        }
        if (c == 10 || c == 13) {
            ev.kind = EVENT_KEY;
            ev.key = KeyEvent(KEY_ENTER, 0, 0);
            out->push_event(&ev); count++;
            i++;
            continue;
        }
        if (c == 127 || c == 8) {
            ev.kind = EVENT_KEY;
            ev.key = KeyEvent(KEY_BACKSPACE, 0, 0);
            out->push_event(&ev); count++;
            i++;
            continue;
        }
        if (c >= 1 && c <= 26) {
            uint32_t letter = (uint32_t)('a' + (c - 1));
            ev.kind = EVENT_KEY;
            ev.key = KeyEvent(KEY_CHAR, letter, KEY_MOD_CONTROL);
            out->push_event(&ev); count++;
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
        ev.key = KeyEvent(KEY_CHAR, cp, 0);
        out->push_event(&ev); count++;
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

static void event_format(EventQueue *q, int idx, Out *o) {
    int kind = q->kind_at(idx);
    if (kind == EVENT_KEY) {
        KeyEvent k = q->key_at(idx);
        if (k.code == KEY_CHAR) {
            char tmp[8] = {0};
            ct_utf8_encode(k.ch, tmp);
            o->printf("Key:Char(%s) mods=", tmp);
        } else {
            o->printf("Key:%s mods=", key_code_name(k.code));
        }
        mods_write(k.mods, o);
    } else if (kind == EVENT_MOUSE) {
        MouseEvent m = q->mouse_at(idx);
        o->printf("Mouse:%s button=%d x=%d y=%d mods=", mouse_kind_name(m.kind),
                  m.button, m.x, m.y);
        mods_write(m.mods, o);
    } else if (kind == EVENT_RESIZE) {
        Rect r = q->resize_at(idx);
        o->printf("Resize:%dx%d", r.w, r.h);
    } else if (kind == EVENT_TICK) {
        o->append("Tick");
    } else if (kind == EVENT_FOCUS) {
        o->printf("Focus:%s", q->focus_at(idx) ? "on" : "off");
    } else if (kind == EVENT_PASTE) {
        o->printf("Paste:%s", q->paste_at(idx));
    }
}

/* Apply a decoded key event; returns 1 when the text or cursor changed. */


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
    int alt;
    int tty_fd;

    TermGuard() {
        this->active = 0;
        this->alt = 0;
        this->tty_fd = -1;
    }

    void drop(void) {
        if (this->active) {
            tcsetattr(this->tty_fd, TCSAFLUSH, &this->saved);
            if (this->alt) {
                const char *bye = "\x1b[0m\x1b[?25h\x1b[?1049l";
                ssize_t ignored = write(STDOUT_FILENO, bye, strlen(bye));
                (void)ignored;
            } else {
                const char *bye = "\x1b[0m\x1b[?25h\r\n";
                ssize_t ignored = write(STDOUT_FILENO, bye, strlen(bye));
                (void)ignored;
            }
            this->active = 0;
        }
    }

    int enter_raw(void) {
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
        this->active = 1;
        return 0;
    }

    /* Enter raw mode + alternate screen. Returns 0 on success. */
    int enter(void) {
        if (this->enter_raw() != 0) return -1;
        const char *hi = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
        ssize_t ignored = write(STDOUT_FILENO, hi, strlen(hi));
        (void)ignored;
        this->alt = 1;
        return 0;
    }

    /* Inline viewport: raw mode only, keep the terminal scrollback intact. */
    int enter_inline(void) {
        if (this->enter_raw() != 0) return -1;
        const char *hi = "\x1b[?25l";
        ssize_t ignored = write(STDOUT_FILENO, hi, strlen(hi));
        (void)ignored;
        this->alt = 0;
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

#define CT_DEMO_COUNT 14
static const char *const CT_DEMOS[CT_DEMO_COUNT] = {
    "dashboard", "gallery", "colours", "layout", "barchart", "sparkline", "table",
    "list", "tabs", "gauge", "calendar", "canvas", "chart", "inline"
};

static int ct_demo_index(const char *name) {
    if (name == (const char *)0) return -1;
    for (int i = 0; i < CT_DEMO_COUNT; i++) {
        if (strcmp(name, CT_DEMOS[i]) == 0) return i;
    }
    if (strcmp(name, "widgets") == 0) return 1;
    return -1;
}

class DemoState {
    int selected;
    int screen;
    int paused;
    int tab;
    int cal_year;
    int cal_month;
    int cal_day;
    InputState input;

    DemoState() {
        this->selected = 0;
        this->screen = 0;
        this->paused = 0;
        this->tab = 0;
        this->cal_year = 2026;
        this->cal_month = 11;
        this->cal_day = 26;
        this->input.init("catatui");
    }

    void init(void) {
        this->selected = 0;
        this->screen = 0;
        this->paused = 0;
        this->tab = 0;
        this->cal_year = 2026;
        this->cal_month = 11;
        this->cal_day = 26;
        this->input.init("catatui");
    }

    void drop(void) {
        this->input.drop();
    }
};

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
    b->clear();
    Rect full = Rect(0, 0, b->width(), b->height());
    Block root = Block(" catatui \xC2\xB7 live dashboard ", wt_title());
    Rect inner = root.render(b, full);
    if (inner.w < 24 || inner.h < 5) {
        Style __h31 = Style(Color(CT_LRED), Color(), 0);
        buf_text(b, inner.x, inner.y, inner.w, "catatui: terminal too small", __h31);
        return;
    }

    Layout vl = Layout(DIR_VERTICAL);
    vl.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    vl.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)1, 0.0));
    vl.split(inner, 2);
    Rect __ra4 = vl.rect_at((size_t)(0));
    Rect body = __ra4;
    Rect __ra5 = vl.rect_at((size_t)(1));
    Rect footer = __ra5;

    Layout bl = Layout(DIR_VERTICAL);
    if (body.h >= 12) bl.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)6, 0.0));
    else bl.add_constraint(Constraint(CONSTRAINT_PERCENTAGE, (double)35, 0.0));
    bl.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    bl.split(body, 2);
    Rect __ra6 = bl.rect_at((size_t)(0));
    Rect top = __ra6;
    Rect __ra7 = bl.rect_at((size_t)(1));
    Rect rest = __ra7;

    Layout th = Layout(DIR_HORIZONTAL);
    th.add_constraint(Constraint(CONSTRAINT_PERCENTAGE, (double)50, 0.0));
    th.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    th.split(top, 2);

    /* --- CPU panel --- */
    {
        Block cpu_blk = Block(" CPU ", wt_dim());
        Rect __ra8 = th.rect_at((size_t)(0));
        Rect cpu_in = cpu_blk.render(b, __ra8);
        if (cpu_in.w >= 4 && cpu_in.h >= 1) {
            Layout cv = Layout(DIR_VERTICAL);
            cv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)1, 0.0));
            cv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
            cv.split(cpu_in, 2);
            Gauge g = Gauge(0.25 + 0.65 * ct_sim(0, frame), "cpu");
            g.gauge_style = Style(Color(CT_LGREEN), Color(), 0);
            g.label_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
            Rect __ra9 = cv.rect_at((size_t)(0));
            g.render(b, __ra9);
            double vals[64];
            Rect __ra10 = cv.rect_at((size_t)(1));
            Rect __ra11 = cv.rect_at((size_t)(1));
            int n = __ra10.w < 64 ? __ra11.w : 64;
            if (n < 1) n = 1;
            for (int i = 0; i < n; i++) vals[i] = ct_sim(11, frame - (n - 1 - i));
            Sparkline sp = Sparkline(vals, n, Style(Color(CT_LCYAN), Color(), 0));
            sp.maximum = 1.0;
            Rect __ra12 = cv.rect_at((size_t)(1));
            sp.render(b, __ra12);
        }
    }
    /* --- Memory panel --- */
    {
        Block mem_blk = Block(" Memory ", wt_dim());
        Rect __ra13 = th.rect_at((size_t)(1));
        Rect mem_in = mem_blk.render(b, __ra13);
        if (mem_in.w >= 4 && mem_in.h >= 1) {
            Layout mv = Layout(DIR_VERTICAL);
            mv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)1, 0.0));
            mv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
            mv.split(mem_in, 2);
            double mem = 0.44 + 0.22 * ct_sim(3, frame / 3);
            Gauge g = Gauge(mem, "ram");
            g.gauge_style = Style(Color(CT_LYELLOW), Color(), 0);
            g.label_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
            Rect __ra14 = mv.rect_at((size_t)(0));
            g.render(b, __ra14);
            double vals[64];
            Rect __ra15 = mv.rect_at((size_t)(1));
            Rect __ra16 = mv.rect_at((size_t)(1));
            int n = __ra15.w < 64 ? __ra16.w : 64;
            if (n < 1) n = 1;
            for (int i = 0; i < n; i++) vals[i] = ct_sim(23, frame / 2 - (n - 1 - i));
            Sparkline sp = Sparkline(vals, n, Style(Color(CT_LMAGENTA), Color(), 0));
            sp.maximum = 1.0;
            Rect __ra17 = mv.rect_at((size_t)(1));
            sp.render(b, __ra17);
        }
    }

    if (rest.h > 0) {
        Layout rh = Layout(DIR_HORIZONTAL);
        rh.add_constraint(Constraint(CONSTRAINT_PERCENTAGE, (double)62, 0.0));
        rh.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        rh.split(rest, 2);

        /* --- Processes table --- */
        {
            Block tb = Block(" Processes ", wt_dim());
            Rect __ra18 = rh.rect_at((size_t)(0));
            Rect table_in = tb.render(b, __ra18);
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
            TableWidget tw = TableWidget();
            tw.init();
            for (int hi = 0; hi < 4; hi++) tw.add_header(hdrs[hi]);
            for (int ri = 0; ri < nrows; ri++)
                for (int ci = 0; ci < 4; ci++) tw.add_cell(cells[ri * 4 + ci]);
            tw.nrows = nrows;
            tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)6, 0.0));
            tw.add_width(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
            tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)8, 0.0));
            tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)6, 0.0));
            tw.style = wt_plain();
            tw.header_style = Style(Color(CT_LBLUE), Color(CT_DEFAULT), ATTR_BOLD);
            tw.row_highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
            tw.highlight_spacing = 2;
            tw.column_spacing = 1;
            TableState ts = TableState();
            ts.init();
            ts.selected = state->selected % 12;
            if (ts.selected >= nrows) ts.selected = nrows > 0 ? nrows - 1 : -1;
            tw.render(b, table_in, &ts);
        }

        /* --- Events list --- */
        {
            Block eb = Block(" Events ", wt_dim());
            Rect __ra19 = rh.rect_at((size_t)(1));
            Rect ev_in = eb.render(b, __ra19);
            ListWidget lw = ListWidget();
            lw.init();
            for (int li = 0; li < 9; li++) lw.add_item(CT_EVENTS[li]);
            lw.style = wt_plain();
            lw.highlight_style = Style(Color(CT_LCYAN), Color(CT_DEFAULT), ATTR_BOLD);
            lw.highlight_symbol = "▸ ";
            lw.highlight_spacing = 1;
            lw.show_index = 0;
            ListState ls = ListState();
            ls.init();
            ls.selected = state->selected % 9;
            lw.render(b, ev_in, &ls);
        }
    }

    /* footer */
    Style __h13 = Style();
    buf_fill(b, footer, ' ', __h13);
    char fn[200];
    snprintf(fn, sizeof(fn), " frame %04d  |  %s  |  ↑/↓ select  Tab screen  p %s  q quit",
             frame, state->paused ? "PAUSED" : "running", state->paused ? "resume" : "pause");
    Style __h32 = Style(Color(CT_DGRAY), Color(), 0);
    buf_text(b, footer.x, footer.y, footer.w, fn, __h32);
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
    b->clear();
    Rect full = Rect(0, 0, b->width(), b->height());
    Block root = Block(" catatui \xC2\xB7 widget gallery ", wt_title());
    Rect inner = root.render(b, full);
    if (inner.w < 24 || inner.h < 8) {
        Style __h33 = Style(Color(CT_LRED), Color(), 0);
        buf_text(b, inner.x, inner.y, inner.w, "catatui: terminal too small", __h33);
        return;
    }

    Layout vl = Layout(DIR_VERTICAL);
    vl.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)3, 0.0));
    vl.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    vl.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)1, 0.0));
    vl.split(inner, 3);
    Rect __ra20 = vl.rect_at((size_t)(0));
    Rect tabs_area = __ra20;
    Rect __ra21 = vl.rect_at((size_t)(1));
    Rect body = __ra21;
    Rect __ra22 = vl.rect_at((size_t)(2));
    Rect footer = __ra22;

    Block tabs_block = Block(" Tabs ", wt_dim());
    Rect tabs_in = tabs_block.render(b, tabs_area);
    static const char *const tab_titles[3] = {" Overview ", " Widgets ", " Layout "};
    Tabs tabs = Tabs();
    tabs.init();
    for (int ti = 0; ti < 3; ti++) tabs.add_title(tab_titles[ti]);
    tabs.selected = ((state->tab % 3) + 3) % 3;
    tabs.style = Style();
    tabs.highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
    tabs.divider = "│";
    tabs.left = " ";
    tabs.right = " ";
    tabs.render(b, tabs_in);

    Rect lcol, rcol;
    int wide = body.w >= 60;
    if (wide) {
        Layout bh = Layout(DIR_HORIZONTAL);
        bh.add_constraint(Constraint(CONSTRAINT_PERCENTAGE, (double)45, 0.0));
        bh.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        bh.split(body, 2);
        Rect __ra23 = bh.rect_at((size_t)(0));
        lcol = __ra23;
        Rect __ra24 = bh.rect_at((size_t)(1));
        rcol = __ra24;
    } else {
        Layout bv = Layout(DIR_VERTICAL);
        bv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        bv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        bv.split(body, 2);
        Rect __ra25 = bv.rect_at((size_t)(0));
        lcol = __ra25;
        Rect __ra26 = bv.rect_at((size_t)(1));
        rcol = __ra26;
    }

    /* --- Left column: paragraph, list, gauge, sparkline --- */
    Layout lv = Layout(DIR_VERTICAL);
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)5, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)3, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)3, 0.0));
    lv.split(lcol, 4);

    {
        Block pb = Block(" Paragraph (wrap, center) ", wt_dim());
        Rect __ra27 = lv.rect_at((size_t)(0));
        Rect pin = pb.render(b, __ra27);
        Paragraph p = Paragraph("catatui renders styled lines into a flat cell arena, diffs frames and writes "
            "changed cells. Paragraphs wrap words and align left, center or right inside any Rect.", Style(), 1, ALIGN_CENTER);
        p.render(b, pin);
    }
    {
        Block lb = Block(" List (stateful) ", wt_dim());
        Rect __ra28 = lv.rect_at((size_t)(1));
        Rect lin = lb.render(b, __ra28);
        ListWidget lw = ListWidget();
        lw.init();
        for (int li = 0; li < 12; li++) lw.add_item(CT_PROC_NAMES[li]);
        lw.style = Style();
        lw.highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        lw.highlight_symbol = "▸ ";
        lw.highlight_spacing = 1;
        lw.show_index = 1;
        ListState ls = ListState();
        ls.init();
        ls.selected = ((state->selected % 12) + 12) % 12;
        lw.render(b, lin, &ls);
    }
    {
        Block gb = Block(" Gauge ", wt_dim());
        Rect __ra29 = lv.rect_at((size_t)(2));
        Rect gin = gb.render(b, __ra29);
        Gauge g = Gauge(0.42 + 0.5 * ct_sim(5, frame), "disk");
        g.gauge_style = Style(Color(CT_LGREEN), Color(), 0);
        g.label_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
        g.render(b, gin);
    }
    {
        Block sb = Block(" Sparkline ", wt_dim());
        Rect __ra30 = lv.rect_at((size_t)(3));
        Rect sin = sb.render(b, __ra30);
        double vals[64];
        int n = sin.w < 64 ? sin.w : 64;
        if (n < 1) n = 1;
        for (int i = 0; i < n; i++) vals[i] = ct_sim(9, frame - (n - 1 - i));
        Sparkline sp = Sparkline(vals, n, Style(Color(CT_LCYAN), Color(), 0));
        sp.maximum = 1.0;
        sp.render(b, sin);
    }

    /* --- Right column: block styles, table, barchart, scrollbar --- */
    Layout rv = Layout(DIR_VERTICAL);
    rv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)5, 0.0));
    rv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    rv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)7, 0.0));
    rv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)3, 0.0));
    rv.split(rcol, 4);

    {
        Block panel = Block(" Block styles ", wt_dim());
        Rect __ra31 = rv.rect_at((size_t)(0));
        Rect bin = panel.render(b, __ra31);
        Layout bh = Layout(DIR_HORIZONTAL);
        bh.spacing = 1;
        for (int i = 0; i < 4; i++) bh.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        bh.split(bin, 4);
        static const char *const btitles[4] = {"Plain", "Rounded", "Thick", "Double"};
        int balign[4] = {ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT, ALIGN_LEFT};
        for (int i = 0; i < 4; i++) {
            Block mini = Block(btitles[i], Style(Color(CT_DGRAY), Color(), 0));
            mini.border_type = i;
            mini.title_alignment = balign[i];
            mini.title_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), 0);
            Rect __ra32 = bh.rect_at((size_t)(i));
            mini.render(b, __ra32);
        }
    }
    {
        Block tb = Block(" Table ", wt_dim());
        Rect __ra33 = rv.rect_at((size_t)(1));
        Rect tin = tb.render(b, __ra33);
        TableWidget tw = TableWidget();
        tw.init();
        for (int hi = 0; hi < 3; hi++) tw.add_header(CT_GALLERY_HEADERS[hi]);
        for (int ri = 0; ri < 4; ri++)
            for (int ci = 0; ci < 3; ci++) tw.add_cell(CT_GALLERY_CELLS[ri * 3 + ci]);
        tw.nrows = 4;
        tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)10, 0.0));
        tw.add_width(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)8, 0.0));
        tw.style = Style();
        tw.header_style = Style(Color(CT_LBLUE), Color(CT_DEFAULT), ATTR_BOLD);
        tw.row_highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        tw.highlight_symbol = "▸ ";
        tw.highlight_spacing = 1;
        tw.column_spacing = 1;
        TableState ts = TableState();
        ts.init();
        ts.selected = ((state->selected % 4) + 4) % 4;
        tw.render(b, tin, &ts);
    }
    {
        Block bb = Block(" BarChart ", wt_dim());
        Rect __ra34 = rv.rect_at((size_t)(2));
        Rect bin = bb.render(b, __ra34);
        BarChart bc = BarChart();
        bc.init();
        int gi = bc.add_group("", ALIGN_CENTER);
        bc.add_bar(gi, "Red", 30, Style(Color(CT_RED), Color(), 0));
        bc.add_bar(gi, "Blue", 20, Style(Color(CT_BLUE), Color(), 0));
        bc.add_bar(gi, "Green", 15, Style(Color(CT_GREEN), Color(), 0));
        bc.add_bar(gi, "Yellow", 10, Style(Color(CT_YELLOW), Color(), 0));
        bc.bar_width = 6;
        bc.bar_gap = 1;
        bc.label_style = Style(Color(CT_DGRAY), Color(), 0);
        bc.render(b, bin);
    }
    {
        Block sbb = Block(" Scrollbar ", wt_dim());
        Rect __ra35 = rv.rect_at((size_t)(3));
        Rect sbin = sbb.render(b, __ra35);
        Scrollbar hs = Scrollbar();
        hs.init();
        hs.orientation = SCROLLBAR_HORIZONTAL_BOTTOM;
        ScrollbarState hst = ScrollbarState();
        hst.length = 40;
        hst.position = 12;
        hst.viewport = 12;
        hs.render(b, sbin, &hst);
    }

    /* footer */
    Style __h14 = Style();
    buf_fill(b, footer, ' ', __h14);
    char fn[200];
    snprintf(fn, sizeof(fn), " frame %04d  |  ↑/↓ select   Tab screen   p %s   q quit",
             frame, state->paused ? "resume" : "pause");
    Style __h34 = Style(Color(CT_DGRAY), Color(), 0);
    buf_text(b, footer.x, footer.y, footer.w, fn, __h34);
}


/* ------------------------------------------------------------------ */
/* Additional demo screens                                             */
/* ------------------------------------------------------------------ */

static Rect demo_root(Buffer *b, const char *title) {
    b->clear();
    Rect full = Rect(0, 0, b->width(), b->height());
    Block root = Block(title, wt_title());
    return root.render(b, full);
}

static Rect demo_panel(Buffer *b, Rect r, const char *title, int border_type) {
    Rect rv = Rect(r.x, r.y, r.w, r.h);
    Block blk = Block(title, Style(Color(CT_DGRAY), Color(), 0));
    blk.border_type = border_type;
    blk.title_style = Style(Color(CT_LBLUE), Color(CT_DEFAULT), ATTR_BOLD);
    return blk.render(b, rv);
}

static void demo_too_small(Buffer *b, Rect inner) {
    Style __h35 = Style(Color(CT_LRED), Color(), 0);
    buf_text(b, inner.x, inner.y, inner.w, "catatui: terminal too small", __h35);
}

static void demo_footer(Buffer *b, Rect footer, int frame, const char *hint) {
    Style __h15 = Style();
    buf_fill(b, footer, ' ', __h15);
    char fn[240];
    snprintf(fn, sizeof(fn), " frame %04d  |  %s", frame, hint);
    Style __h36 = Style(Color(CT_DGRAY), Color(), 0);
    buf_text(b, footer.x, footer.y, footer.w, fn, __h36);
}

/* --- colours & styles showcase --- */
static void ct_build_colours(Buffer *b, int frame) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 colours & styles showcase ");
    if (inner.w < 40 || inner.h < 12) { demo_too_small(b, inner); return; }
    Layout lv = Layout(DIR_VERTICAL);
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)3, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)8, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)4, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)5, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    lv.split(inner, 5);

    {
        Rect __ra36 = lv.rect_at((size_t)(0));
        Rect __h68 = __ra36;
        Rect p = demo_panel(b, __h68, " ANSI 16 colours ", BORDER_ROUNDED);
        int sw = p.w / 16;
        if (sw < 2) sw = 2;
        static const char *const names[16] = {"blk", "red", "grn", "yel", "blu", "mag", "cyn", "gry",
                                              "dgy", "lrd", "lgr", "lyl", "lbl", "lmg", "lcy", "wht"};
        for (int i = 0; i < 16; i++) {
            int x = p.x + i * sw;
            if (x + sw > p.x + p.w) break;
            Color bg = Color((uint8_t)i);
            Style st = Style(i >= 8 || i == 3 || i == 6 || i == 7 ? Color(CT_BLACK) : Color(CT_WHITE), bg, ATTR_BOLD);
            Rect __h16 = Rect(x, p.y, sw, 1);
            buf_fill(b, __h16, ' ', st);
            buf_text(b, x, p.y, sw, names[i], st);
        }
    }
    {
        Rect __ra37 = lv.rect_at((size_t)(1));
        Rect __h69 = __ra37;
        Rect p = demo_panel(b, __h69, " 256-colour cube (16..231) ", BORDER_ROUNDED);
        int sw = p.w / 36;
        if (sw < 1) sw = 1;
        for (int g = 0; g < 6; g++) {
            if (g >= p.h) break;
            for (int r = 0; r < 6; r++) {
                for (int bl = 0; bl < 6; bl++) {
                    int col = r * 6 + bl;
                    int x = p.x + col * sw;
                    if (x >= p.x + p.w) break;
                    int idx = 16 + 36 * r + 6 * g + bl;
                    Color bg = Color((uint8_t)idx);
                    Style st = Style(Color(), bg, 0);
                    Rect __h17 = Rect(x, p.y + g, sw, 1);
                    buf_fill(b, __h17, ' ', st);
                }
            }
        }
    }
    {
        Rect __ra38 = lv.rect_at((size_t)(2));
        Rect __h70 = __ra38;
        Rect p = demo_panel(b, __h70, " 24-bit RGB gradients ", BORDER_ROUNDED);
        for (int row = 0; row < 2; row++) {
            if (row >= p.h) break;
            for (int x = 0; x < p.w; x++) {
                double t = p.w > 1 ? (double)x / (double)(p.w - 1) : 0.0;
                int r, g, bl;
                if (row == 0) {
                    r = (int)(255.0 * t);
                    g = (int)(160.0 * (1.0 - t));
                    bl = (int)(255.0 * (1.0 - t));
                } else {
                    r = (int)(127.5 + 127.5 * __builtin_sin(t * 6.2831853));
                    g = (int)(127.5 + 127.5 * __builtin_sin(t * 6.2831853 + 2.0943951));
                    bl = (int)(127.5 + 127.5 * __builtin_sin(t * 6.2831853 + 4.1887902));
                }
                Style st = Style(Color(), Color((uint8_t)r, (uint8_t)g, (uint8_t)bl), 0);
                buf_put(b, p.x + x, p.y + row, ' ', st);
            }
        }
    }
    {
        Rect __ra39 = lv.rect_at((size_t)(3));
        Rect __h71 = __ra39;
        Rect p = demo_panel(b, __h71, " Modifiers ", BORDER_ROUNDED);
        static const char *const mnames[9] = {"bold", "dim", "italic", "underlined", "reversed",
                                              "crossed_out", "slow_blink", "rapid_blink", "hidden"};
        static const uint32_t mbits[9] = {ATTR_BOLD, ATTR_DIM, ATTR_ITALIC, ATTR_UNDERLINED, ATTR_REVERSED,
                                          ATTR_CROSSED_OUT, ATTR_SLOW_BLINK, ATTR_RAPID_BLINK, ATTR_HIDDEN};
        int colw = p.w / 3;
        if (colw < 12) colw = 12;
        for (int i = 0; i < 9; i++) {
            int cx = p.x + (i % 3) * colw;
            int cy = p.y + (i / 3);
            if (cy >= p.y + p.h) break;
            Style st = Style(Color(CT_WHITE), Color(CT_DEFAULT), mbits[i]);
            buf_text(b, cx, cy, colw, mnames[i], st);
        }
    }
    {
        Rect __ra40 = lv.rect_at((size_t)(4));
        Rect __h72 = __ra40;
        Rect p = demo_panel(b, __h72, " Rich text (Span / Line / Text) ", BORDER_ROUNDED);
        if (p.h < 4) return;
        Text t = Text();
        t.init();
        int tline = t.add_line(ALIGN_LEFT, "catatui ", Style(Color(CT_LBLUE), Color(CT_DEFAULT), ATTR_BOLD));
        t.line_push(tline, "renders ", Style());
        t.line_push(tline, "styled spans", Style(Color(255, 140, 0), Color(), ATTR_BOLD));
        t.line_push(tline, " inside lines that wrap at word boundaries and align left, center or right,", Style());
        t.line_push(tline, " just like Ratatui's Text -> Line -> Span model.", Style(Color(CT_GRAY), Color(), 0));
        int tline2 = t.add_line(ALIGN_CENTER, "centered line with ", Style());
        t.line_push(tline2, "underlined", Style(Color(), Color(), ATTR_UNDERLINED));
        t.line_push(tline2, " and ", Style());
        t.line_push(tline2, "reversed", Style(Color(), Color(), ATTR_REVERSED));
        t.line_push(tline2, " spans", Style());
        int top_h = 3 < p.h ? 3 : p.h;
        Rect top = Rect(p.x, p.y, p.w, top_h);
        Paragraph pr = Paragraph(&t, 1);
        pr.style = Style();
        pr.render(b, top);
        if (p.h > 4) {
            int avail = p.h - 4;
            int idx = frame % avail;
            for (int i = 0; i < 16; i++) {
                int x = p.x + i * 2;
                if (x + 2 > p.x + p.w) break;
                int c = (i + frame) % 16;
                Rect __h18 = Rect(x, p.y + 3 + idx, 2, 1);
                Style __h19 = Style(Color(), Color((uint8_t)c), 0);
                buf_fill(b, __h18, ' ', __h19);
            }
            char lbl[64];
            snprintf(lbl, sizeof(lbl), " frame %04d: animated indexed swatches", frame);
            Style __h37 = Style(Color(CT_DGRAY), Color(), 0);
            if (idx + 1 < avail) buf_text(b, p.x, p.y + 4 + idx, p.w, lbl, __h37);
        }
    }
}

static void demo_label_box(Buffer *b, Rect r, const char *title, const char *detail, Style border_st) {
    Rect rv = Rect(r.x, r.y, r.w, r.h);
    Style bsv = Style(border_st.fg, border_st.bg, border_st.attrs);
    Block blk = Block(title, bsv);
    blk.border_type = BORDER_ROUNDED;
    blk.title_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
    Rect in = blk.render(b, rv);
    if (detail != (const char *)0 && detail[0] != 0 && in.h >= 1 && in.w >= 4) {
        Rect __h61 = ct_rect_row(in, 0);
        Style __h62 = Style(Color(CT_GRAY), Color(), 0);
        buf_text_align(b, __h61, detail, __h62, ALIGN_CENTER);
    }
}

/* --- layout constraints showcase --- */
static void ct_build_layout(Buffer *b, int frame) {
    (void)frame;
    Rect inner = demo_root(b, " catatui \xC2\xB7 layout constraints showcase ");
    if (inner.w < 44 || inner.h < 12) { demo_too_small(b, inner); return; }
    Layout row = Layout(DIR_HORIZONTAL);
    row.spacing = 1;
    row.add_constraint(Constraint(CONSTRAINT_PERCENTAGE, (double)25, 0.0));
    row.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    row.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)22, 0.0));
    row.split(inner, 3);

    {
        Layout col = Layout(DIR_VERTICAL);
        col.spacing = 1;
        col.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)2, 0.0));
        col.add_constraint(Constraint(CONSTRAINT_MIN, (double)3, 0.0));
        col.add_constraint(Constraint(CONSTRAINT_RATIO, (double)1, (double)4));
        col.add_constraint(Constraint(CONSTRAINT_MAX, (double)4, 0.0));
        col.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        Rect __ra41 = row.rect_at((size_t)(0));
        int n = col.split(__ra41, 5);
        static const char *const len_titles[5] = {"Length(2)", "Min(3)", "Ratio(1,4)", "Max(4)", "Fill(1)"};
        for (int i = 0; i < n && i < 5; i++) {
            char d[48];
            Rect __ra42 = col.rect_at((size_t)(i));
            Rect __ra43 = col.rect_at((size_t)(i));
            snprintf(d, sizeof(d), "%dx%d", __ra42.w, __ra43.h);
            Rect __ra44 = col.rect_at((size_t)(i));
            Rect __h86 = __ra44;
            Style __h87 = Style(Color(CT_LGREEN), Color(), 0);
            demo_label_box(b, __h86, len_titles[i], d, __h87);
        }
    }
    {
        Layout col = Layout(DIR_VERTICAL);
        col.spacing = 1;
        col.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)3, 0.0));
        col.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        col.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)3, 0.0));
        Rect __ra45 = row.rect_at((size_t)(1));
        col.split(__ra45, 3);
        char d[64];
        Rect __ra46 = col.rect_at((size_t)(0));
        Rect __ra47 = col.rect_at((size_t)(0));
        snprintf(d, sizeof(d), "Percentage(25) column %dx%d", __ra46.w, __ra47.h);
        Rect __ra48 = col.rect_at((size_t)(0));
        Rect __h88 = __ra48;
        Style __h89 = Style(Color(CT_LCYAN), Color(), 0);
        demo_label_box(b, __h88, "top strip", d, __h89);
        Layout mid = Layout(DIR_HORIZONTAL);
        mid.spacing = 1;
        mid.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        mid.add_constraint(Constraint(CONSTRAINT_FILL, (double)2, 0.0));
        mid.add_constraint(Constraint(CONSTRAINT_MIN, (double)6, 0.0));
        Rect __ra49 = col.rect_at((size_t)(1));
        mid.split(__ra49, 3);
        static const char *const mt_mid[3] = {"Fill(1)", "Fill(2)", "Min(6)"};
        for (int i = 0; i < 3; i++) {
            Rect __ra50 = mid.rect_at((size_t)(i));
            Rect __ra51 = mid.rect_at((size_t)(i));
            snprintf(d, sizeof(d), "%dx%d", __ra50.w, __ra51.h);
            Rect __ra52 = mid.rect_at((size_t)(i));
            Rect __h90 = __ra52;
            Style __h91 = Style(Color(CT_LYELLOW), Color(), 0);
            demo_label_box(b, __h90, mt_mid[i], d, __h91);
        }
        Rect __ra53 = col.rect_at((size_t)(2));
        Rect __ra54 = col.rect_at((size_t)(2));
        snprintf(d, sizeof(d), "spacing=1 between every cell %dx%d", __ra53.w, __ra54.h);
        Rect __ra55 = col.rect_at((size_t)(2));
        Rect __h92 = __ra55;
        Style __h93 = Style(Color(CT_LMAGENTA), Color(), 0);
        demo_label_box(b, __h92, "bottom strip", d, __h93);
    }
    {
        Layout col = Layout(DIR_VERTICAL);
        col.spacing = 1;
        for (int i = 0; i < 4; i++) col.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        Rect __ra56 = row.rect_at((size_t)(2));
        col.split(__ra56, 4);
        static const char *const flexnames[4] = {"flex=start", "flex=center", "flex=end", "flex=space-between"};
        static const int flexes[4] = {FLEX_START, FLEX_CENTER, FLEX_END, FLEX_SPACE_BETWEEN};
        for (int i = 0; i < 4; i++) {
            Layout fl = Layout(DIR_HORIZONTAL);
            fl.flex = flexes[i];
            fl.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)4, 0.0));
            fl.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)4, 0.0));
            Rect __ra57 = col.rect_at((size_t)(i));
            Rect __h0 = (__ra57);
            fl.split(ct_rect_inner(__h0, 1, 1), 2);
            Rect __ra58 = col.rect_at((size_t)(i));
            Rect __h94 = __ra58;
            Style __h95 = Style(Color(CT_DGRAY), Color(), 0);
            demo_label_box(b, __h94, flexnames[i], "", __h95);
            for (int k = 0; k < 2; k++) {
                Block ib = Block(k == 0 ? "A" : "B", Style(Color(CT_LCYAN), Color(), 0));
                ib.border_type = BORDER_ROUNDED;
                Rect __ra59 = fl.rect_at((size_t)(k));
                ib.render(b, __ra59);
            }
        }
    }
}

/* --- bar chart demo --- */
static void ct_build_barchart_demo(Buffer *b, int frame) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 bar chart demo ");
    if (inner.w < 44 || inner.h < 12) { demo_too_small(b, inner); return; }
    Layout row = Layout(DIR_HORIZONTAL);
    row.spacing = 1;
    row.add_constraint(Constraint(CONSTRAINT_PERCENTAGE, (double)60, 0.0));
    row.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    row.split(inner, 2);
    int wobble[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; i++) wobble[i] = (int)((frame + i * 3) % 7);
    {
        Rect __ra60 = row.rect_at((size_t)(0));
        Rect __h73 = __ra60;
        Rect p = demo_panel(b, __h73, " Vertical groups ", BORDER_ROUNDED);
        BarChart bc = BarChart();
        bc.init();
        int gi1 = bc.add_group("Week 1", ALIGN_CENTER);
        bc.add_bar(gi1, "Mon", 30 + wobble[0], Style(Color(CT_LRED), Color(), 0));
        bc.add_bar(gi1, "Tue", 46 + wobble[1], Style(Color(CT_LGREEN), Color(), 0));
        bc.add_bar(gi1, "Wed", 22 + wobble[2], Style(Color(CT_LYELLOW), Color(), 0));
        int gi2 = bc.add_group("Week 2", ALIGN_CENTER);
        bc.add_bar(gi2, "Thu", 38 + wobble[3], Style(Color(CT_LBLUE), Color(), 0));
        bc.add_bar(gi2, "Fri", 28, Style(Color(CT_LMAGENTA), Color(), 0));
        bc.add_bar(gi2, "Sat", 52, Style(Color(CT_LCYAN), Color(), 0));
        bc.bar_width = 5;
        bc.bar_gap = 1;
        bc.group_gap = 1;
        bc.maximum = 60;
        bc.label_style = Style(Color(CT_GRAY), Color(), 0);
        bc.value_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
        bc.render(b, p);
    }
    {
        Rect __ra61 = row.rect_at((size_t)(1));
        Rect __h74 = __ra61;
        Rect p = demo_panel(b, __h74, " Horizontal bars ", BORDER_ROUNDED);
        BarChart bc = BarChart();
        bc.init();
        int gi = bc.add_group("", ALIGN_LEFT);
        bc.add_bar(gi, "cpsh", 48, Style(Color(CT_LCYAN), Color(), 0));
        bc.add_bar(gi, "cpip", 36, Style(Color(CT_LGREEN), Color(), 0));
        bc.add_bar(gi, "uq", 27, Style(Color(CT_LYELLOW), Color(), 0));
        bc.add_bar(gi, "cgrep", 19, Style(Color(CT_LMAGENTA), Color(), 0));
        bc.add_bar(gi, "cdu", 12, Style(Color(CT_LRED), Color(), 0));
        bc.direction = DIR_HORIZONTAL;
        bc.bar_width = 1;
        bc.bar_gap = 1;
        bc.maximum = 50;
        bc.label_style = Style(Color(CT_GRAY), Color(), 0);
        bc.value_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
        bc.render(b, p);
    }
}

/* --- sparkline demo --- */
static void ct_build_sparkline_demo(Buffer *b, int frame) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 sparkline demo ");
    if (inner.w < 40 || inner.h < 12) { demo_too_small(b, inner); return; }
    Layout lv = Layout(DIR_VERTICAL);
    lv.spacing = 1;
    lv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_FILL, (double)2, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    lv.split(inner, 3);
    double vals[128];
    static const char *const sp_titles[3] = {" CPU  (0..100%)", " Network MB/s  (max=8, rtl)", " Requests/s  (0..250)"};
    int seeds[3] = {11, 23, 37};
    double peaks[3] = {1.0, 8.0, 250.0};
    for (int k = 0; k < 3; k++) {
        Rect __ra62 = lv.rect_at((size_t)(k));
        Rect __h75 = __ra62;
        Rect p = demo_panel(b, __h75, sp_titles[k], BORDER_ROUNDED);
        int n = p.w < 128 ? p.w : 128;
        if (n < 1) n = 1;
        for (int i = 0; i < n; i++) vals[i] = ct_sim(seeds[k], frame - (n - 1 - i)) * peaks[k];
        Sparkline sp = Sparkline(vals, n, Style(Color(k == 0 ? CT_LGREEN : k == 1 ? CT_LCYAN : CT_LMAGENTA), Color(), 0));
        sp.maximum = peaks[k];
        sp.rtl = k == 1;
        sp.render(b, p);
    }
}


/* --- table demo --- */
static void ct_build_table_demo(Buffer *b, int frame, const DemoState *state) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 table demo ");
    if (inner.w < 40 || inner.h < 10) { demo_too_small(b, inner); return; }
    static const char *const hdr[6] = {"ID", "SERVICE", "REGION", "STATUS", "LATENCY", "MEMORY"};
    static const char *const svc_names[16] = {
        "cpsh", "cpip", "uq", "cgrep", "cfd", "cdu", "cjq", "cawk",
        "ctools", "mu", "catatui", "cplusdb", "rivet", "stillroom", "python-parser", "smoo"
    };
    static const char *const svc_regions[4] = {"us-east", "eu-west", "ap-south", "us-west"};
    static const char *const svc_states[3] = {"healthy", "degraded", "starting"};
    const char *cells[96];
    char ids[16][8];
    char lats[16][8];
    char mems[16][8];
    for (int i = 0; i < 16; i++) {
        snprintf(ids[i], sizeof(ids[i]), "%03d", 101 + i);
        snprintf(lats[i], sizeof(lats[i]), "%4.1fms", 4.0 + 31.0 * ct_sim(50 + i, frame));
        snprintf(mems[i], sizeof(mems[i]), "%4.1fM", 12.0 + 90.0 * ct_sim(70 + i, frame / 2));
        cells[i * 6 + 0] = ids[i];
        cells[i * 6 + 1] = svc_names[i];
        cells[i * 6 + 2] = svc_regions[i % 4];
        cells[i * 6 + 3] = svc_states[(i + frame / 9) % 3];
        cells[i * 6 + 4] = lats[i];
        cells[i * 6 + 5] = mems[i];
    }
    TableWidget tw = TableWidget();
    tw.init();
    tw.add_header(hdr[0]);
    tw.add_header(hdr[1]);
    tw.add_header(hdr[2]);
    tw.add_header(hdr[3]);
    tw.add_header(hdr[4]);
    tw.add_header(hdr[5]);
    for (int ri = 0; ri < 16; ri++)
        for (int ci = 0; ci < 6; ci++) tw.add_cell(cells[ri * 6 + ci]);
    tw.nrows = 16;
    tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)4, 0.0));
    tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)15, 0.0));
    tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)9, 0.0));
    tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)9, 0.0));
    tw.add_width(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)8, 0.0));
    tw.style = Style();
    tw.header_style = Style(Color(CT_LBLUE), Color(CT_DEFAULT), ATTR_BOLD);
    tw.row_highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
    tw.column_highlight_style = Style(Color(CT_DEFAULT), Color(CT_DEFAULT), ATTR_UNDERLINED);
    tw.cell_highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD | ATTR_UNDERLINED);
    tw.highlight_symbol = "▸ ";
    tw.highlight_spacing = 1;
    tw.column_spacing = 1;
    TableState ts = TableState();
    ts.init();
    ts.selected = ((state->selected % 16) + 16) % 16;
    ts.column = ((state->tab % 6) + 6) % 6;
    tw.render(b, inner, &ts);
}

/* --- list demo --- */
static void ct_build_list_demo(Buffer *b, int frame, const DemoState *state) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 list demo ");
    if (inner.w < 36 || inner.h < 10) { demo_too_small(b, inner); return; }
    Layout row = Layout(DIR_HORIZONTAL);
    row.spacing = 1;
    row.add_constraint(Constraint(CONSTRAINT_PERCENTAGE, (double)42, 0.0));
    row.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    row.split(inner, 2);
    static const char *const list_items[20] = {
        "dashboard", "gallery", "colours", "layout", "barchart", "sparkline",
        "table", "list", "tabs", "gauge", "calendar", "canvas", "chart", "inline",
        "block", "paragraph", "tree", "input", "throbber", "line"
    };
    {
        Rect __ra63 = row.rect_at((size_t)(0));
        Rect __h76 = __ra63;
        Rect p = demo_panel(b, __h76, " List (selectable, indexed) ", BORDER_ROUNDED);
        ListWidget lw = ListWidget();
        lw.init();
        for (int li = 0; li < 20; li++) lw.add_item(list_items[li]);
        lw.style = Style();
        lw.highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        lw.highlight_symbol = "▸ ";
        lw.highlight_spacing = 1;
        lw.show_index = 1;
        ListState ls = ListState();
        ls.init();
        ls.selected = ((state->selected % 20) + 20) % 20;
        lw.render(b, p, &ls);
    }
    {
        Rect __ra64 = row.rect_at((size_t)(1));
        Rect __h77 = __ra64;
        Rect p = demo_panel(b, __h77, " Details ", BORDER_ROUNDED);
        int sel = ((state->selected % 20) + 20) % 20;
        Text t = Text();
        t.init();
        int tline = t.add_line(ALIGN_LEFT, "selected: ", Style(Color(CT_GRAY), Color(), 0));
        t.line_push(tline, list_items[sel], Style(Color(CT_LCYAN), Color(CT_DEFAULT), ATTR_BOLD));
        t.add_line(ALIGN_LEFT, "", Style());
        t.add_line(ALIGN_LEFT, "ListState tracks the selected row and a scroll offset;", Style());
        t.add_line(ALIGN_LEFT, "the list moves its viewport so the selection stays visible.", Style());
        t.add_line(ALIGN_LEFT, "", Style());
        char fl[64];
        snprintf(fl, sizeof(fl), "frame %04d  |  up/down to move selection", frame);
        t.add_line(ALIGN_LEFT, fl, Style(Color(CT_DGRAY), Color(), 0));
        Paragraph pr = Paragraph(&t, 1);
        Rect text_area = p;
        if (p.h >= 4) {
            text_area = Rect(p.x, p.y, p.w, p.h - 2);
            InputState tmp = state->input;
            tmp.placeholder = "filter...";
            tmp.focused = 1;
            Style __h38 = Style(Color(CT_DGRAY), Color(), 0);
            buf_text(b, p.x, p.y + p.h - 2, p.w, "filter (type to edit):", __h38);
            tmp.render(b, ct_rect_row(p, p.h - 1));
        }
        pr.render(b, text_area);
    }
}

/* --- tabs demo --- */
static void ct_build_tabs_demo(Buffer *b, int frame, const DemoState *state) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 tabs demo ");
    if (inner.w < 36 || inner.h < 10) { demo_too_small(b, inner); return; }
    Layout lv = Layout(DIR_VERTICAL);
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)3, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    lv.split(inner, 2);
    static const char *const titles[5] = {" Overview ", " Metrics ", " Logs ", " Config ", " About "};
    int sel = ((state->tab % 5) + 5) % 5;
    {
        Rect __ra65 = lv.rect_at((size_t)(0));
        Rect __h78 = __ra65;
        Rect p = demo_panel(b, __h78, " Tabs ", BORDER_ROUNDED);
        Tabs tabs = Tabs();
        tabs.init();
        for (int ti = 0; ti < 5; ti++) tabs.add_title(titles[ti]);
        tabs.selected = sel;
        tabs.style = Style();
        tabs.highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        tabs.divider = "│";
        tabs.left = " ";
        tabs.right = " ";
        tabs.render(b, p);
    }
    Rect __ra66 = lv.rect_at((size_t)(1));
    Rect body = __ra66;
    if (sel == 0) {
        Rect p = demo_panel(b, body, " Overview ", BORDER_ROUNDED);
        Paragraph pr = Paragraph("Tabs is a stateless widget: give it a list of titles and the selected index. "
            "Arrow keys or h/l switch tabs in the live demo, and the body below re-renders the "
            "active pane with different widgets.", Style(), 1, ALIGN_LEFT);
        pr.render(b, p);
    } else if (sel == 1) {
        Rect p = demo_panel(b, body, " Metrics ", BORDER_ROUNDED);
        Gauge g = Gauge(0.35 + 0.55 * ct_sim(5, frame), "load");
        g.gauge_style = Style(Color(CT_LGREEN), Color(), 0);
        g.label_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
        g.render(b, ct_rect_row(p, 0));
        if (p.h > 2) {
            double vals[64];
            int n = p.w < 64 ? p.w : 64;
            if (n < 1) n = 1;
            for (int i = 0; i < n; i++) vals[i] = ct_sim(9, frame - (n - 1 - i));
            Sparkline sp = Sparkline(vals, n, Style(Color(CT_LCYAN), Color(), 0));
            sp.maximum = 1.0;
            int sh = p.h - 2 < 3 ? p.h - 2 : 3;
            sp.render(b, Rect(p.x, p.y + 2, p.w, sh));
        }
    } else if (sel == 2) {
        Rect p = demo_panel(b, body, " Logs ", BORDER_ROUNDED);
        static const char *const logs[5] = {
            "12:00:01 tick  frame rendered via ANSI diff",
            "12:00:02 input arrow keys move selection",
            "12:00:03 render 0 full redraws, all diffs",
            "12:00:04 gc cell arena reused, 0 leaks",
            "12:00:05 key 'p' pauses, 'q' quits"
        };
        for (int i = 0; i < 5; i++) {
            if (i >= p.h) break;
            Style __h39 = Style(Color(i == 0 ? CT_LCYAN : CT_GRAY), Color(), 0);
            buf_text(b, p.x, p.y + i, p.w, logs[(i + frame / 5) % 5], __h39);
        }
    } else if (sel == 3) {
        Rect p = demo_panel(b, body, " Config (Tree) ", BORDER_ROUNDED);
        Tree tr = Tree();
        tr.init();
        tr.add_item("catatui.toml", 0, 1, Style());
        tr.add_item("layout", 1, 1, Style(Color(CT_LGREEN), Color(), 0));
        tr.add_item("flex = space-between", 2, 1, Style());
        tr.add_item("theme", 1, 1, Style(Color(CT_LYELLOW), Color(), 0));
        tr.add_item("accent = rgb(255,140,0)", 2, 1, Style());
        ListState ts = ListState();
        ts.init();
        ts.selected = 2;
        tr.render(b, p, &ts);
    } else {
        Rect p = demo_panel(b, body, " About ", BORDER_ROUNDED);
        Paragraph pr = Paragraph("catatui is a Ratatui-equivalent toolkit in Modern C+: widgets, state, events, layout "
            "solver, braille canvas and an ANSI diff backend.", Style(), 1, ALIGN_LEFT);
        pr.render(b, p);
    }
}

/* --- gauge / line gauge demo --- */
static void ct_build_gauge_demo(Buffer *b, int frame) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 gauge demo ");
    if (inner.w < 36 || inner.h < 12) { demo_too_small(b, inner); return; }
    Layout lv = Layout(DIR_VERTICAL);
    lv.spacing = 1;
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)5, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)5, 0.0));
    lv.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    lv.split(inner, 3);
    double ratio = 0.2 + 0.7 * ct_sim(5, frame);
    {
        Rect __ra67 = lv.rect_at((size_t)(0));
        Rect __h79 = __ra67;
        Rect p = demo_panel(b, __h79, " Gauge (block) ", BORDER_ROUNDED);
        Gauge g = Gauge(ratio, "cpu");
        g.gauge_style = Style(Color(CT_LGREEN), Color(), 0);
        g.label_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
        g.render(b, p);
    }
    {
        Rect __ra68 = lv.rect_at((size_t)(1));
        Rect __h80 = __ra68;
        Rect p = demo_panel(b, __h80, " Gauge (unicode, 1/8 blocks) ", BORDER_ROUNDED);
        Gauge g = Gauge(1.0 - ratio, "disk");
        g.gauge_style = Style(Color(CT_LYELLOW), Color(), 0);
        g.label_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
        g.unicode = 1;
        g.render(b, p);
    }
    {
        Rect __ra69 = lv.rect_at((size_t)(2));
        Rect __h81 = __ra69;
        Rect p = demo_panel(b, __h81, " LineGauge + Throbber ", BORDER_ROUNDED);
        if (p.h >= 3) {
            LineGauge a = LineGauge();
            a.init(ratio, "percentage");
            a.filled_style = Style(Color(CT_LGREEN), Color(CT_DEFAULT), ATTR_BOLD);
            a.render(b, ct_rect_row(p, 0));
            LineGauge c = LineGauge();
            c.init(0.62, "memory 62%");
            c.filled_style = Style(Color(CT_LCYAN), Color(CT_DEFAULT), ATTR_BOLD);
            c.render(b, ct_rect_row(p, 2));
            if (p.h >= 5) {
                Throbber th = Throbber();
                th.init(Style(Color(CT_LMAGENTA), Color(CT_DEFAULT), ATTR_BOLD), "working...");
                th.render(b, ct_rect_row(p, 4), frame);
            }
        }
    }
}

/* --- calendar demo --- */
static void ct_build_calendar_demo(Buffer *b, int frame, const DemoState *state) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 calendar demo ");
    if (inner.w < 44 || inner.h < 12) { demo_too_small(b, inner); return; }
    Layout row = Layout(DIR_HORIZONTAL);
    row.spacing = 1;
    row.add_constraint(Constraint(CONSTRAINT_LENGTH, (double)25, 0.0));
    row.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    row.split(inner, 2);
    static const int evdays[4] = {3, 10, 14, 26};
    {
        Rect __ra70 = row.rect_at((size_t)(0));
        Rect __h82 = __ra70;
        Rect p = demo_panel(b, __h82, " Calendar ", BORDER_ROUNDED);
        Calendar cal = Calendar();
        cal.init(state->cal_year, state->cal_month, state->cal_day);
        for (int ei = 0; ei < 4; ei++) cal.add_event(evdays[ei]);
        cal.render(b, p);
    }
    {
        Rect __ra71 = row.rect_at((size_t)(1));
        Rect __h83 = __ra71;
        Rect p = demo_panel(b, __h83, " Events on selected day ", BORDER_ROUNDED);
        static const char *const events[4] = {
            "09:30  standup", "11:00  design review: braille canvas",
            "14:00  port chart widget", "16:30  benchmarks + screenshots"
        };
        char head[80];
        snprintf(head, sizeof(head), "%s %02d, %d", CAL_MONTHS[state->cal_month], state->cal_day, state->cal_year);
        Style __h40 = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
        if (p.h >= 1) buf_text(b, p.x, p.y, p.w, head, __h40);
        for (int i = 0; i < 4; i++) {
            if (p.y + 2 + i >= p.y + p.h) break;
            Style __h41 = Style(Color(i == frame % 4 ? CT_LCYAN : CT_GRAY), Color(), 0);
            buf_text(b, p.x, p.y + 2 + i, p.w, events[i], __h41);
        }
        Style __h42 = Style(Color(CT_DGRAY), Color(), 0);
        if (p.h >= 7) buf_text(b, p.x, p.y + 6, p.w, "left/right: day  Tab: next demo", __h42);
    }
}

/* --- canvas demo (braille shapes) --- */
static void ct_build_canvas_demo(Buffer *b, int frame) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 canvas / braille demo ");
    if (inner.w < 44 || inner.h < 10) { demo_too_small(b, inner); return; }
    Layout row = Layout(DIR_HORIZONTAL);
    row.spacing = 1;
    row.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
    row.add_constraint(Constraint(CONSTRAINT_PERCENTAGE, (double)36, 0.0));
    row.split(inner, 2);
    {
        Rect __ra72 = row.rect_at((size_t)(0));
        Rect __h84 = __ra72;
        Rect p = demo_panel(b, __h84, " Canvas: circle, lines, rect, points ", BORDER_ROUNDED);
        CanvasWidget cv = CanvasWidget();
        cv.init(-10.0, 10.0, -5.0, 5.0);
        cv.add_circle(0.0, 0.0, 4.0, Color(255, 160, 0), 0);
        cv.add_circle(0.0, 0.0, 1.6, Color(CT_CYAN), 1);
        cv.add_rect(-8.0, -4.0, -5.0, -1.0, Color(CT_GREEN), 0);
        cv.add_line(-9.0, 4.0, 9.0, 4.0, Color(CT_DGRAY));
        cv.add_line(-9.0, -4.0, 9.0, -4.0, Color(CT_DGRAY));
        for (int i = 0; i < 9; i++) {
            double a = (double)(frame + i * 12) * 0.13;
            cv.add_point(7.0 * __builtin_cos(a), 3.6 * __builtin_sin(a), Color(CT_MAGENTA));
        }
        cv.render(b, p);
    }
    {
        Rect __ra73 = row.rect_at((size_t)(1));
        Rect __h85 = __ra73;
        Rect p = demo_panel(b, __h85, " Braille cell = 2x4 dots ", BORDER_ROUNDED);
        if (p.h >= 8 && p.w >= 20) {
            Style __h43 = Style();
            buf_text(b, p.x, p.y, p.w, "Each terminal cell is a 2x4 dot", __h43);
            Style __h44 = Style();
            buf_text(b, p.x, p.y + 1, p.w, "matrix (Unicode U+2800..U+28FF).", __h44);
            Style __h45 = Style(Color(CT_LCYAN), Color(CT_DEFAULT), ATTR_BOLD);
            buf_text(b, p.x, p.y + 3, p.w, "  ⠁ ⠃ ⠇ ⠏ ⠟ ⠿ ⡿ ⣿", __h45);
            Style __h46 = Style(Color(CT_GRAY), Color(), 0);
            buf_text(b, p.x, p.y + 5, p.w, "1 dot .. 255 dots per cell.", __h46);
            Style __h47 = Style(Color(CT_DGRAY), Color(), 0);
            buf_text(b, p.x, p.y + 7, p.w, "Frame-driven orbit of 9 points.", __h47);
        }
    }
}

/* --- chart demo --- */
static void ct_build_chart_demo(Buffer *b, int frame) {
    Rect inner = demo_root(b, " catatui \xC2\xB7 chart demo ");
    if (inner.w < 44 || inner.h < 12) { demo_too_small(b, inner); return; }
    double xs[24];
    double load[24];
    double target[24];
    for (int i = 0; i < 24; i++) {
        xs[i] = (double)i;
        load[i] = 50.0 + 32.0 * __builtin_sin((double)(i + frame) * 0.38) + 8.0 * __builtin_cos((double)i * 1.7);
        target[i] = 62.0 + 6.0 * __builtin_sin((double)i * 0.5);
    }
    Rect p = demo_panel(b, inner, " Chart (Line + Scatter, braille) ", BORDER_ROUNDED);
    if (p.w < 30 || p.h < 8) return;
    Chart c = Chart();
    c.init(0.0, 23.0, 0.0, 100.0);
    c.add_dataset(xs, load, 24, "load", Color(255, 170, 60), CHART_LINE);
    c.add_dataset(xs, target, 24, "target", Color(CT_CYAN), CHART_SCATTER);
    c.add_x_tick(0.0, "0");
    c.add_x_tick(6.0, "6");
    c.add_x_tick(12.0, "12");
    c.add_x_tick(18.0, "18");
    c.add_x_tick(23.0, "23");
    c.add_y_tick(0.0, "0");
    c.add_y_tick(25.0, "25");
    c.add_y_tick(50.0, "50");
    c.add_y_tick(75.0, "75");
    c.add_y_tick(100.0, "100");
    c.x_title = "frame";
    c.show_legend = 1;
    c.show_axes = 1;
    c.render(b, p);
}

/* --- inline viewport demo --- */
static void ct_build_inline_demo(Buffer *b, int frame) {
    b->clear();
    Rect full = Rect(0, 0, b->width(), b->height());
    if (full.w < 40 || full.h < 10) { demo_too_small(b, full); return; }
    int vh = full.h - 1 < 10 ? full.h - 1 : 10;
    int history = full.h - vh - 1;
    if (history < 0) history = 0;
    static const char *const hist[8] = {
        "$ catatui demo --inline",
        "  inline viewport: renders inside the terminal scrollback,",
        "  keeping earlier lines intact (no alternate screen).",
        "$ task run build --release",
        "  [1/4] compile   ok  0.9s",
        "  [2/4] link      ok  0.3s",
        "  [3/4] test      ok  12 suites, 0 failures",
        "  [4/4] package   working..."
    };
    for (int i = 0; i < history && i < 8; i++) {
        Style __h48 = i < 4 ? Style(Color(CT_GRAY), Color(), 0) : Style();
        buf_text(b, 0, i, full.w, hist[i], __h48);
    }
    Rect vp = Rect(0, full.h - vh, full.w, vh);
    Block root = Block(" inline viewport (10 rows) ", wt_title());
    Rect in = root.render(b, vp);
    if (in.h < 3) return;
    double ratio = 0.25 + 0.65 * ct_sim(7, frame);
    Gauge g = Gauge(ratio, "build");
    g.gauge_style = Style(Color(CT_LGREEN), Color(), 0);
    g.label_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
    g.render(b, ct_rect_row(in, 0));
    double vals[64];
    int n = in.w < 64 ? in.w : 64;
    if (n < 1) n = 1;
    for (int i = 0; i < n; i++) vals[i] = ct_sim(9, frame - (n - 1 - i));
    Sparkline sp = Sparkline(vals, n, Style(Color(CT_LCYAN), Color(), 0));
    sp.maximum = 1.0;
    if (in.h >= 4) {
        int sh = 2 < in.h - 1 ? 2 : in.h - 1;
        sp.render(b, Rect(in.x, in.y + 1, in.w, sh));
    }
    if (in.h >= 5) {
        Throbber th = Throbber();
        th.init(Style(Color(CT_LMAGENTA), Color(CT_DEFAULT), ATTR_BOLD), "packaging catatui-macos-arm64");
        th.render(b, ct_rect_row(in, 4), frame);
    }
    if (in.h >= 6) {
        char fn[160];
        snprintf(fn, sizeof(fn), "frame %04d | inline viewport sits at rows %d..%d | q quit", frame,
                 full.h - vh + 1, full.h);
        Style __h49 = Style(Color(CT_DGRAY), Color(), 0);
        buf_text(b, in.x, in.y + 5, in.w, fn, __h49);
    }
}

/* ------------------------------------------------------------------ */
/* Per-widget demo screens (used by `catatui widget <name>`)           */
/* ------------------------------------------------------------------ */

static void ct_build_widget(Buffer *b, const char *name, int frame) {
    b->clear();
    Rect full = Rect(0, 0, b->width(), b->height());

    if (strcmp(name, "block") == 0) {
        static const char *const block_titles[4] = {"Plain", "Rounded", "Thick", "Double"};
        int aligns[4] = {ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT, ALIGN_LEFT};
        Layout l = Layout(DIR_HORIZONTAL);
        l.spacing = 1;
        for (int i = 0; i < 4; i++) l.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        l.split(full, 4);
        for (int i = 0; i < 4; i++) {
            Block blk = Block(block_titles[i], Style(Color(CT_DGRAY), Color(), 0));
            blk.border_type = i;
            blk.title_alignment = aligns[i];
            Rect __ra74 = l.rect_at((size_t)(i));
            blk.render(b, __ra74);
        }
    } else if (strcmp(name, "paragraph") == 0) {
        static const char *const txt =
            "The quick brown fox jumps over the lazy dog while catatui wraps words "
            "inside a rectangle and aligns each line.";
        Layout l = Layout(DIR_VERTICAL);
        l.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        l.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        l.add_constraint(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        l.split(full, 3);
        for (int i = 0; i < 3; i++) {
            Paragraph p = Paragraph(txt, Style(), 1, i);
            Rect __ra75 = l.rect_at((size_t)(i));
            p.render(b, __ra75);
        }
    } else if (strcmp(name, "list") == 0) {
        ListWidget lw = ListWidget();
        lw.init();
        for (int li = 0; li < 12; li++) lw.add_item(CT_PROC_NAMES[li]);
        lw.style = Style();
        lw.highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        lw.highlight_symbol = "▸ ";
        lw.highlight_spacing = 1;
        lw.show_index = 1;
        ListState ls = ListState();
        ls.init();
        ls.selected = ((frame % 12) + 12) % 12;
        lw.render(b, full, &ls);
    } else if (strcmp(name, "table") == 0) {
        static const char *const hdr[3] = {"PID", "NAME", "USER"};
        static const char *const data[15] = {
            "1000", "catatui", "haseeb",
            "1001", "cpsh", "haseeb",
            "1002", "cpip", "haseeb",
            "1003", "uq", "haseeb",
            "1004", "kernel_task", "root"
        };
        TableWidget tw = TableWidget();
        tw.init();
        for (int hi = 0; hi < 3; hi++) tw.add_header(hdr[hi]);
        for (int ri = 0; ri < 5; ri++)
            for (int ci = 0; ci < 3; ci++) tw.add_cell(data[ri * 3 + ci]);
        tw.nrows = 5;
        tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)6, 0.0));
        tw.add_width(Constraint(CONSTRAINT_FILL, (double)1, 0.0));
        tw.add_width(Constraint(CONSTRAINT_LENGTH, (double)8, 0.0));
        tw.style = Style();
        tw.header_style = Style(Color(CT_LBLUE), Color(CT_DEFAULT), ATTR_BOLD);
        tw.row_highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        tw.highlight_symbol = "▸ ";
        tw.highlight_spacing = 1;
        tw.column_spacing = 1;
        TableState ts = TableState();
        ts.init();
        ts.selected = ((frame % 5) + 5) % 5;
        tw.render(b, full, &ts);
    } else if (strcmp(name, "tabs") == 0) {
        static const char *const demo_titles[3] = {"One", "Two", "Three"};
        Tabs t = Tabs();
        t.init();
        for (int ti = 0; ti < 3; ti++) t.add_title(demo_titles[ti]);
        t.selected = ((frame % 3) + 3) % 3;
        t.style = Style();
        t.highlight_style = Style(Color(CT_WHITE), Color(CT_BLUE), ATTR_BOLD);
        t.render(b, full);
    } else if (strcmp(name, "gauge") == 0) {
        double ratios[5] = {0.0, 0.25, 0.5, 0.75, 1.0};
        Gauge g = Gauge(ratios[((frame % 5) + 5) % 5], "gauge");
        g.gauge_style = Style(Color(CT_LGREEN), Color(), 0);
        g.label_style = Style(Color(CT_WHITE), Color(CT_DEFAULT), ATTR_BOLD);
        g.unicode = 0;
        g.render(b, full);
    } else if (strcmp(name, "barchart") == 0) {
        BarChart bc = BarChart();
        bc.init();
        int gi = bc.add_group("", ALIGN_CENTER);
        bc.add_bar(gi, "Red", 30, Style(Color(CT_RED), Color(), 0));
        bc.add_bar(gi, "Blue", 20, Style(Color(CT_BLUE), Color(), 0));
        bc.add_bar(gi, "Green", 15, Style(Color(CT_GREEN), Color(), 0));
        bc.add_bar(gi, "Yellow", 10, Style(Color(CT_YELLOW), Color(), 0));
        bc.bar_width = 6;
        bc.bar_gap = 1;
        bc.label_style = Style(Color(CT_DGRAY), Color(), 0);
        bc.render(b, full);
    } else if (strcmp(name, "sparkline") == 0) {
        double vals[16];
        for (int i = 0; i < 16; i++) vals[i] = (double)((i * 7 + frame * 3) % 11);
        Sparkline sp = Sparkline(vals, 16, Style(Color(CT_LCYAN), Color(), 0));
        sp.maximum = 10.0;
        sp.render(b, full);
    } else if (strcmp(name, "scrollbar") == 0) {
        Scrollbar vs = Scrollbar();
        vs.init();
        ScrollbarState st = ScrollbarState();
        st.length = 20;
        st.position = ((frame % 20) + 20) % 20;
        st.viewport = 5;
        vs.render(b, full, &st);
        if (full.h > 2) {
            Scrollbar hs = Scrollbar();
            hs.init();
            hs.orientation = SCROLLBAR_HORIZONTAL_BOTTOM;
            ScrollbarState st2 = ScrollbarState();
            st2.length = 40;
            st2.position = 12;
            st2.viewport = 10;
            hs.render(b, Rect(full.x, full.y + full.h - 1, full.w, 1), &st2);
        }
    } else if (strcmp(name, "clear") == 0) {
        Style __h20 = Style();
        buf_fill(b, full, '#', __h20);
        Rect __h63 = ct_rect_inner(full, 2, 1);
        clear_render(b, __h63);
    } else if (strcmp(name, "spacer") == 0) {
        Style __h21 = Style();
        buf_fill(b, full, '#', __h21);
        Rect __h64 = ct_rect_inner(full, 2, 1);
        Style __h65 = Style();
        spacer_render(b, __h64, __h65);
    } else if (strcmp(name, "text") == 0) {
        Text t = Text();
        t.init();
        int l1 = t.add_line(ALIGN_LEFT, "Styled ", Style());
        t.line_push(l1, "spans", Style(Color(CT_LCYAN), Color(CT_DEFAULT), ATTR_BOLD));
        t.line_push(l1, " in one wrapped ", Style());
        t.line_push(l1, "line", Style(Color(), Color(), ATTR_UNDERLINED));
        t.line_push(l1, ", centred and right-aligned lines below.", Style());
        int l2 = t.add_line(ALIGN_CENTER, "centre ", Style(Color(CT_LGREEN), Color(), 0));
        t.line_push(l2, "aligned", Style(Color(), Color(), ATTR_BOLD));
        int l3 = t.add_line(ALIGN_RIGHT, "right aligned", Style(Color(CT_LYELLOW), Color(), 0));
        Paragraph pr = Paragraph(&t, 1);
        pr.render(b, full);
    } else if (strcmp(name, "colors") == 0) {
        /* 16 ANSI + 256-colour strip + RGB strip + modifiers, one row each */
        int y = 0;
        for (int i = 0; i < 16; i++) {
            int x = i * (full.w / 16);
            Style st = Style(Color(CT_BLACK), Color((uint8_t)i), ATTR_BOLD);
            Rect __h22 = Rect(x, y, full.w / 16, 2);
            buf_fill(b, __h22, ' ', st);
        }
        y = 3;
        for (int i = 0; i < 72 && i < full.w; i++) {
            Style __h6 = Style(Color(), Color((uint8_t)(16 + i * 3)), 0);
            buf_put(b, i, y, ' ', __h6);
        }
        y = 5;
        for (int x = 0; x < full.w; x++) {
            int r = full.w > 1 ? x * 255 / (full.w - 1) : 0;
            Style __h7 = Style(Color(), Color((uint8_t)r, (uint8_t)(255 - r), 128), 0);
            buf_put(b, x, y, ' ', __h7);
        }
        y = 7;
        Style __h50 = Style();
        buf_text(b, 0, y, full.w, "bold dim italic underline reversed", __h50);
        Style __h51 = Style(Color(), Color(), ATTR_BOLD);
        buf_text(b, 0, y + 1, full.w, "bold", __h51);
        Style __h52 = Style(Color(), Color(), ATTR_DIM);
        buf_text(b, 6, y + 1, full.w, "dim", __h52);
        Style __h53 = Style(Color(), Color(), ATTR_ITALIC);
        buf_text(b, 10, y + 1, full.w, "italic", __h53);
        Style __h54 = Style(Color(), Color(), ATTR_UNDERLINED);
        buf_text(b, 17, y + 1, full.w, "underline", __h54);
        Style __h55 = Style(Color(), Color(), ATTR_REVERSED);
        buf_text(b, 27, y + 1, full.w, "reversed", __h55);
        Style __h56 = Style(Color(), Color(), ATTR_CROSSED_OUT);
        buf_text(b, 36, y + 1, full.w, "crossed", __h56);
    } else if (strcmp(name, "canvas") == 0) {
        CanvasWidget cv = CanvasWidget();
        cv.init(-10.0, 10.0, -5.0, 5.0);
        cv.add_circle(0.0, 0.0, 4.0, Color(255, 160, 0), 0);
        cv.add_line(-9.0, 0.0, 9.0, 0.0, Color(CT_CYAN));
        cv.add_line(0.0, -4.5, 0.0, 4.5, Color(CT_CYAN));
        cv.add_rect(-8.0, -4.0, -5.0, -1.0, Color(CT_GREEN), 0);
        cv.add_point(7.0, 3.0, Color(CT_MAGENTA));
        cv.add_circle(6.0, -3.0, 1.0, Color(CT_RED), 1);
        cv.render(b, full);
    } else if (strcmp(name, "chart") == 0) {
        double xs[16];
        double a[16];
        double c[16];
        for (int i = 0; i < 16; i++) {
            xs[i] = (double)i;
            a[i] = 50.0 + 35.0 * __builtin_sin((double)(i + frame) * 0.5);
            c[i] = 50.0 + 20.0 * __builtin_cos((double)i * 0.6);
        }
        Chart ch = Chart();
        ch.init(0.0, 15.0, 0.0, 100.0);
        ch.add_dataset(xs, a, 16, "line", Color(255, 170, 60), CHART_LINE);
        ch.add_dataset(xs, c, 16, "scatter", Color(CT_CYAN), CHART_SCATTER);
        ch.add_x_tick(0.0, "0");
        ch.add_x_tick(5.0, "5");
        ch.add_x_tick(10.0, "10");
        ch.add_x_tick(15.0, "15");
        ch.add_y_tick(0.0, "0");
        ch.add_y_tick(50.0, "50");
        ch.add_y_tick(100.0, "100");
        ch.render(b, full);
    } else if (strcmp(name, "calendar") == 0) {
        static const int ev[2] = {3, 26};
        Calendar cal = Calendar();
        cal.init(2026, 11, 26);
        for (int ei = 0; ei < 2; ei++) cal.add_event(ev[ei]);
        cal.render(b, full);
    } else if (strcmp(name, "throbber") == 0) {
        Throbber th = Throbber();
        th.init(Style(Color(CT_LMAGENTA), Color(CT_DEFAULT), ATTR_BOLD), "working...");
        th.render(b, full, frame);
    } else if (strcmp(name, "linegauge") == 0) {
        LineGauge g = LineGauge();
        g.init(0.5 + 0.05 * (double)(frame % 11), "progress");
        g.render(b, full);
    } else if (strcmp(name, "tree") == 0) {
        Tree tr = Tree();
        tr.init();
        tr.add_item("catatui", 0, 1, Style());
        tr.add_item("widgets", 1, 1, Style(Color(CT_LCYAN), Color(), 0));
        tr.add_item("block.rs", 2, 1, Style());
        tr.add_item("chart.rs", 2, 1, Style());
        tr.add_item("docs", 1, 0, Style(Color(CT_LYELLOW), Color(), 0));
        tr.add_item("hidden-child", 2, 1, Style());
        ListState ts = ListState();
        ts.init();
        ts.selected = (frame % 5);
        tr.render(b, full, &ts);
    } else if (strcmp(name, "input") == 0) {
        InputState in = InputState();
        in.init("catatui input");
        in.placeholder = "type here...";
        for (int i = 0; i < frame % 4; i++) in.move_left(0);
        in.render(b, full);
    }
}

static void ct_render(Buffer *b, int frame, const DemoState *state) {
    int s = state->screen;
    if (s == 1) ct_build_gallery(b, frame, state);
    else if (s == 2) ct_build_colours(b, frame);
    else if (s == 3) ct_build_layout(b, frame);
    else if (s == 4) ct_build_barchart_demo(b, frame);
    else if (s == 5) ct_build_sparkline_demo(b, frame);
    else if (s == 6) ct_build_table_demo(b, frame, state);
    else if (s == 7) ct_build_list_demo(b, frame, state);
    else if (s == 8) ct_build_tabs_demo(b, frame, state);
    else if (s == 9) ct_build_gauge_demo(b, frame);
    else if (s == 10) ct_build_calendar_demo(b, frame, state);
    else if (s == 11) ct_build_canvas_demo(b, frame);
    else if (s == 12) ct_build_chart_demo(b, frame);
    else if (s == 13) ct_build_inline_demo(b, frame);
    else ct_build_dashboard(b, frame, state);
}

/* ------------------------------------------------------------------ */
/* Interactive loop + event dispatch                                   */
/* ------------------------------------------------------------------ */

#define DEMO_CONTINUE 0
#define DEMO_REDRAW   1
#define DEMO_QUIT     2

static int demo_handle_event(DemoState *st, EventQueue *q, int idx) {
    int ev_kind = q->kind_at(idx);
    KeyEvent ev_key = q->key_at(idx);
    MouseEvent ev_mouse = q->mouse_at(idx);
    Rect ev_resize = q->resize_at(idx);
    int ev_focus = q->focus_at(idx);
    const char *ev_paste = q->paste_at(idx);
    if (ev_kind == EVENT_KEY) {
        int code = ev_key.code;
        /* In the list demo, the input field consumes text keys first. */
        if (st->screen == 7) {
            if (code == KEY_CHAR) {
                if (ev_key.mods & KEY_MOD_CONTROL) {
                    if (ev_key.ch == 'c' || ev_key.ch == 'd') return DEMO_QUIT;
                    if (ev_key.ch == 'n') { st->screen = (st->screen + 1) % CT_DEMO_COUNT; return DEMO_REDRAW; }
                    if (ev_key.ch == 'p') { st->screen = (st->screen + CT_DEMO_COUNT - 1) % CT_DEMO_COUNT; return DEMO_REDRAW; }
                    return st->input.handle_key(ev_key) ? DEMO_REDRAW : DEMO_CONTINUE;
                }
                if (ev_key.mods & KEY_MOD_ALT) return DEMO_CONTINUE;
                return st->input.handle_key(ev_key) ? DEMO_REDRAW : DEMO_CONTINUE;
            }
            if (code == KEY_BACKSPACE || code == KEY_DELETE || code == KEY_LEFT || code == KEY_RIGHT ||
                code == KEY_HOME || code == KEY_END) {
                return st->input.handle_key(ev_key) ? DEMO_REDRAW : DEMO_CONTINUE;
            }
        }
        if (code == KEY_CHAR) {
            uint32_t ch = ev_key.ch;
            if (ev_key.mods & KEY_MOD_CONTROL) {
                if (ch == 'c' || ch == 'd') return DEMO_QUIT;
                if (ch == 'n') { st->screen = (st->screen + 1) % CT_DEMO_COUNT; return DEMO_REDRAW; }
                if (ch == 'p') { st->screen = (st->screen + CT_DEMO_COUNT - 1) % CT_DEMO_COUNT; return DEMO_REDRAW; }
                return DEMO_CONTINUE;
            }
            if (ch == 'q') return DEMO_QUIT;
            if (ch == 'p') { st->paused = !st->paused; return DEMO_REDRAW; }
            if (ch == 'g') { st->screen = st->screen == 0 ? 1 : 0; return DEMO_REDRAW; }
            if (ch >= '1' && ch <= '9') { st->screen = (int)(ch - '1'); return DEMO_REDRAW; }
            if (ch == 'j') { st->selected = (st->selected + 1) % 20; return DEMO_REDRAW; }
            if (ch == 'k') { st->selected = (st->selected + 19) % 20; return DEMO_REDRAW; }
            if (ch == 'l') { st->tab = (st->tab + 1) % 6; return DEMO_REDRAW; }
            if (ch == 'h') { st->tab = (st->tab + 5) % 6; return DEMO_REDRAW; }
        } else if (code == KEY_TAB) {
            st->screen = (st->screen + 1) % CT_DEMO_COUNT;
            return DEMO_REDRAW;
        } else if (code == KEY_BACKTAB) {
            st->screen = (st->screen + CT_DEMO_COUNT - 1) % CT_DEMO_COUNT;
            return DEMO_REDRAW;
        } else if (code == KEY_UP) {
            if (st->screen == 10) {
                st->cal_day -= 7;
                if (st->cal_day < 1) st->cal_day += cal_days_in_month(st->cal_year, st->cal_month);
            } else st->selected = (st->selected + 19) % 20;
            return DEMO_REDRAW;
        } else if (code == KEY_DOWN) {
            if (st->screen == 10) {
                st->cal_day += 7;
                int dim = cal_days_in_month(st->cal_year, st->cal_month);
                if (st->cal_day > dim) st->cal_day -= dim;
            } else st->selected = (st->selected + 1) % 20;
            return DEMO_REDRAW;
        } else if (code == KEY_LEFT) {
            if (st->screen == 10) {
                st->cal_day--;
                if (st->cal_day < 1) st->cal_day = cal_days_in_month(st->cal_year, st->cal_month);
            } else st->tab = (st->tab + 5) % 6;
            return DEMO_REDRAW;
        } else if (code == KEY_RIGHT) {
            if (st->screen == 10) {
                st->cal_day++;
                int dim = cal_days_in_month(st->cal_year, st->cal_month);
                if (st->cal_day > dim) st->cal_day = 1;
            } else st->tab = (st->tab + 1) % 6;
            return DEMO_REDRAW;
        } else if (code == KEY_ESC) {
            return DEMO_QUIT;
        }
    } else if (ev_kind == EVENT_MOUSE) {
        if (ev_mouse.kind == MOUSE_SCROLL_UP) {
            st->selected = (st->selected + 19) % 20;
            return DEMO_REDRAW;
        }
        if (ev_mouse.kind == MOUSE_SCROLL_DOWN) {
            st->selected = (st->selected + 1) % 20;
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

static int ct_interactive(int fps, int start_screen, int inline_mode) {
    TermGuard guard = TermGuard();
    int entered = inline_mode ? guard.enter_inline() : guard.enter();
    if (entered != 0) {
        fprintf(stderr, "catatui: interactive mode needs a terminal (stdin/stdout is not a tty)\n");
        return 2;
    }
    signal(SIGINT, ct_on_signal);
    signal(SIGTERM, ct_on_signal);
    signal(SIGHUP, ct_on_signal);

    int w = 80, h = 24;
    ct_term_size(&w, &h);
    int vh = h;
    if (inline_mode) {
        vh = h - 1 < 10 ? h - 1 : 10;
        if (vh < 3) vh = 3;
        /* leave room so the viewport starts on a fresh line */
        const char *nl = "\r\n";
        ssize_t ignored = write(STDOUT_FILENO, nl, strlen(nl));
        (void)ignored;
    }
    Buffer buf_a = Buffer();
    Buffer buf_b = Buffer();
    Buffer screen = Buffer();
    Terminal term = Terminal();
    if (term.init(&buf_a, &buf_b, &screen, w, vh, BACKEND_ANSI) != 0) return 1;
    if (inline_mode) term.set_viewport(0, h - vh);
    Out out = Out();
    DemoState state = DemoState();
    state.init();
    state.screen = start_screen;
    int last_screen_seen = state.screen;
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
                EventQueue evs = EventQueue();
                size_t consumed = 0;
                int ne = event_decode((const char *)inbuf, inlen, &evs, 32, &consumed);
                for (int e = 0; e < ne; e++) {
                    int r = demo_handle_event(&state, &evs, e);
                    if (r == DEMO_QUIT) { running = 0; break; }
                    if (r == DEMO_REDRAW) dirty = 1;
                }
                evs.drop();
                if (consumed > 0 && consumed <= inlen) {
                    memmove(inbuf, inbuf + consumed, inlen - consumed);
                    inlen -= consumed;
                }
                if (state.screen != last_screen_seen) {
                    last_screen_seen = state.screen;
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
                if (inline_mode) {
                    int nvh = h - 1 < 10 ? h - 1 : 10;
                    if (nvh < 3) nvh = 3;
                    if (term.resize(w, nvh) == 0) {
                        term.set_viewport(0, h - nvh);
                        dirty = 1;
                    }
                } else if (term.resize(w, h) == 0) {
                    dirty = 1;
                }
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
    if (buf_a.init(w, h) != 0) return 1;
    if (buf_b.init(w, h) != 0) return 1;
    Buffer *prev = &buf_a;
    Buffer *cur = &buf_b;
    DemoState state = DemoState();
    state.init();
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
    "  catatui demo [--fps N] [--demo NAME] [--inline]\n"
    "                                         interactive demo gallery (Tab cycles demos)\n"
    "  catatui demos                          list the demo screen names\n"
    "  catatui render-frame [--demo NAME] [--frame N] [--width W] [--height H] [--ansi]\n"
    "                                         headless snapshot of one demo frame\n"
    "  catatui snapshot --frame N --width W --height H [--screen NAME]\n"
    "                                         render one frame as plain text\n"
    "  catatui ansi --frame N --width W --height H [--screen NAME]\n"
    "                                         render one frame with ANSI escapes\n"
    "  catatui bench --frames N --width W --height H [--screen NAME]\n"
    "                                         measure diff writer vs full redraw\n"
    "  catatui layout --width W --height H --constraints \"Length(4),Fill(1)\"\n"
    "                 [--direction h|v] [--spacing N] [--flex NAME] [--margin H,V]\n"
    "                                         run the constraint solver and print rects\n"
    "  catatui events --input STRING          decode key/mouse/paste events\n"
    "  catatui widget NAME --width W --height H [--frame N] [--ansi]\n"
    "                                         render a single widget screen\n"
    "  catatui --help | --version\n"
    "\n"
    "Demos: dashboard gallery colours layout barchart sparkline table list tabs\n"
    "       gauge calendar canvas chart inline\n"
    "Widgets: block paragraph list table tabs gauge barchart sparkline scrollbar\n"
    "         clear spacer text colors canvas chart calendar throbber linegauge\n"
    "         tree input\n";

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
        *out = Constraint(CONSTRAINT_LENGTH, (double)(int)v, 0.0);
        return 0;
    }
    if (strncmp(tok, "Percentage(", 11) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 11, &end, 10);
        if (end == tok + 11 || *end != ')') return -1;
        *out = Constraint(CONSTRAINT_PERCENTAGE, (double)(int)v, 0.0);
        return 0;
    }
    if (strncmp(tok, "Ratio(", 6) == 0) {
        char *end = nullptr;
        long a = strtol(tok + 6, &end, 10);
        if (end == tok + 6 || *end != ',') return -1;
        const char *p = end + 1;
        long b = strtol(p, &end, 10);
        if (end == p || *end != ')') return -1;
        *out = Constraint(CONSTRAINT_RATIO, (double)(int)a, (double)(int)b);
        return 0;
    }
    if (strncmp(tok, "Min(", 4) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 4, &end, 10);
        if (end == tok + 4 || *end != ')') return -1;
        *out = Constraint(CONSTRAINT_MIN, (double)(int)v, 0.0);
        return 0;
    }
    if (strncmp(tok, "Max(", 4) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 4, &end, 10);
        if (end == tok + 4 || *end != ')') return -1;
        *out = Constraint(CONSTRAINT_MAX, (double)(int)v, 0.0);
        return 0;
    }
    if (strncmp(tok, "Fill(", 5) == 0) {
        char *end = nullptr;
        long v = strtol(tok + 5, &end, 10);
        if (end == tok + 5 || *end != ')') return -1;
        *out = Constraint(CONSTRAINT_FILL, (double)(int)v, 0.0);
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
            Constraint c = Constraint();
            if (parse_constraint_token(tok, &c) != 0) return -1;
            l->add_constraint(c);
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
    EventQueue evs = EventQueue();
    size_t consumed = 0;
    size_t len = strlen(input);
    int n = event_decode(input, len, &evs, 64, &consumed);
    Out o = Out();
    for (int i = 0; i < n; i++) {
        event_format(&evs, i, &o);
        o.append("\n");
    }
    evs.drop();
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
    Layout l = Layout(dir);
    l.flex = flex;
    l.spacing = spacing;
    l.horizontal_margin = hmargin;
    l.vertical_margin = vmargin;
    if (parse_constraints_list(cons_str, &l) != 0) {
        fprintf(stderr, "catatui: invalid --constraints\n");
        return 2;
    }
    int n = l.split(Rect(0, 0, w, h), CT_MAX_CONSTRAINTS);
    for (int i = 0; i < n; i++) {
        Rect __ra76 = l.rect_at((size_t)(i));
        Rect __ra77 = l.rect_at((size_t)(i));
        Rect __ra78 = l.rect_at((size_t)(i));
        Rect __ra79 = l.rect_at((size_t)(i));
        printf("%d: x=%d y=%d w=%d h=%d\n", i, __ra76.x, __ra77.y, __ra78.w, __ra79.h);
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
    static const char *const names[20] = {
        "block", "paragraph", "list", "table", "tabs", "gauge",
        "barchart", "sparkline", "scrollbar", "clear", "spacer",
        "text", "colors", "canvas", "chart", "calendar", "throbber",
        "linegauge", "tree", "input"
    };
    int known = 0;
    for (int i = 0; i < 20; i++) if (strcmp(wname, names[i]) == 0) known = 1;
    if (!known) {
        fprintf(stderr, "catatui: unknown widget '%s'\n", wname);
        return 2;
    }
    if (w < 1 || h < 1 || w > 400 || h > 200) {
        fprintf(stderr, "catatui: width must be 1..400 and height must be 1..200\n");
        return 2;
    }
    Buffer b = Buffer();
    if (b.init(w, h) != 0) return 1;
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
    if (strcmp(cmd, "demos") == 0) {
        for (int i = 0; i < CT_DEMO_COUNT; i++) puts(CT_DEMOS[i]);
        return 0;
    }
    if (strcmp(cmd, "demo") == 0) {
        int fps = 10;
        int start_screen = 0;
        int inline_mode = 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
                if (ct_parse_int(argv[++i], &fps) != 0 || fps < 1 || fps > 120) {
                    fprintf(stderr, "catatui: invalid --fps (1..120)\n");
                    return 2;
                }
            } else if (strcmp(argv[i], "--demo") == 0 && i + 1 < argc) {
                start_screen = ct_demo_index(argv[++i]);
                if (start_screen < 0) {
                    fprintf(stderr, "catatui: unknown demo '%s'\n", argv[i]);
                    return 2;
                }
            } else if (strcmp(argv[i], "--inline") == 0) {
                inline_mode = 1;
            } else {
                fprintf(stderr, "catatui: unknown option '%s'\n", argv[i]);
                return 2;
            }
        }
        if (inline_mode && start_screen == 0) start_screen = 13;
        return ct_interactive(fps, start_screen, inline_mode);
    }
    if (strcmp(cmd, "layout") == 0) return ct_command_layout(argc, argv);
    if (strcmp(cmd, "events") == 0) return ct_command_events(argc, argv);
    if (strcmp(cmd, "widget") == 0) return ct_command_widget(argc, argv);
    if (strcmp(cmd, "snapshot") == 0 || strcmp(cmd, "ansi") == 0 || strcmp(cmd, "bench") == 0 ||
        strcmp(cmd, "render-frame") == 0) {
        int frame = 0, w = 80, h = 24, frames = 300;
        int screen = 0;
        int is_bench = strcmp(cmd, "bench") == 0;
        int is_ansi = strcmp(cmd, "ansi") == 0;
        int want_ansi = 0;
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
            } else if ((strcmp(argv[i], "--screen") == 0 || strcmp(argv[i], "--demo") == 0) && i + 1 < argc) {
                const char *sc = argv[++i];
                screen = ct_demo_index(sc);
                if (screen < 0) {
                    fprintf(stderr, "catatui: unknown screen '%s' (see `catatui demos`)\n", sc);
                    return 2;
                }
            } else if (strcmp(argv[i], "--ansi") == 0) {
                want_ansi = 1;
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
        if (want_ansi) is_ansi = 1;
        Buffer b = Buffer();
        if (b.init(w, h) != 0) return 1;
        DemoState state = DemoState();
        state.init();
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
