#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
/* ctmux — a terminal multiplexer written in Modern C+.
 *
 * Sessions own windows; windows own panes laid out by a binary split tree;
 * every pane runs its own shell on a POSIX pty and feeds a small VT screen
 * model with a per-pane scrollback history.  A per-session server process
 * (ctmux --server) keeps the ptys alive across detach/attach; clients talk
 * to it over a Unix domain socket.
 *
 * Build:  ./build.sh            (c+ src/ctmux.cp --release ...)
 * Run:    ./bin/ctmux --help
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <dirent.h>
#include <stdarg.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <cplus/cplus.h>
#include "stdlib/error.hp"
#include "stdlib/ctl/vector.hp"
#include "stdlib/ctl/string.hp"

#define CTMUX_VERSION "1.0.0"

#define MAX_PANES 12
#define MAX_WINDOWS 16
#define MAX_LAYOUT_NODES 64
#define MAX_POLLFD 200
#define MAX_HIST_DEFAULT 2000
#define MAX_LINE_CHARS 1024
#define PROMPT_MAX 160
#define SEARCH_MAX 128
#define MSG_MAX 200

#define SPLIT_V 0 /* left / right */
#define SPLIT_H 1 /* top / bottom */

#define COL_DEFAULT (-1)

#define ATTR_BOLD 1u
#define ATTR_DIM 2u
#define ATTR_ITALIC 4u
#define ATTR_UNDERLINE 8u
#define ATTR_REVERSE 16u

#define PREFIX_DEFAULT 0x02 /* Ctrl-b */

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static uint32_t ct_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull);
}

static void ct_sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, (struct timespec *)0);
}

static char *ct_strdup(const char *s) {
    size_t n = strlen(s);
    char *copy = (char *)stdlib_alloc(n + 1u);
    memcpy(copy, s, n + 1u);
    return copy;
}

/* Growable byte buffer backed by the stdlib string. */
class OutBuf {
public:
    string<arena> text;

    OutBuf() {
    }

    void init(void) {
        this->text.clear();
    }

    void release(void) {
        this->text.drop();
    }

    void putn(const char *s, size_t n) {
        for (size_t i = 0; i < n; i++)
            this->text.push(s[i]);
    }

    void puts(const char *s) {
        this->text.append(s);
    }

    void putc(char c) {
        this->text.push(c);
    }

    void printf(const char *fmt, ...) {
        char tmp[512];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
        va_end(ap);
        if (n < 0)
            return;
        if ((size_t)n >= sizeof tmp)
            n = (int)sizeof tmp - 1;
        this->putn(tmp, (size_t)n);
    }

    const char *cstr(void) {
        const char *s = this->text.c_str();
        return s == (const char *)0 ? "" : s;
    }

    size_t size(void) {
        return this->text.length();
    }
};

static int write_all(int fd, const char *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                ct_sleep_ms(1);
                continue;
            }
            return -1;
        }
        if (n == 0)
            return -1;
        off += (size_t)n;
    }
    return 0;
}

/* Encode a Unicode code point into UTF-8. Returns the byte count. */
static void utf8_store(char *out, int idx, uint32_t v) {
    unsigned char b = (unsigned char)v;
    memcpy(out + idx, &b, 1);
}

static int utf8_encode(uint32_t cp, char *out) {
    if (cp < 0x80u) {
        utf8_store(out, 0, cp);
        return 1;
    }
    if (cp < 0x800u) {
        utf8_store(out, 0, 0xC0u | (cp >> 6));
        utf8_store(out, 1, 0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        utf8_store(out, 0, 0xE0u | (cp >> 12));
        utf8_store(out, 1, 0x80u | ((cp >> 6) & 0x3Fu));
        utf8_store(out, 2, 0x80u | (cp & 0x3Fu));
        return 3;
    }
    utf8_store(out, 0, 0xF0u | (cp >> 18));
    utf8_store(out, 1, 0x80u | ((cp >> 12) & 0x3Fu));
    utf8_store(out, 2, 0x80u | ((cp >> 6) & 0x3Fu));
    utf8_store(out, 3, 0x80u | (cp & 0x3Fu));
    return 4;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void base64_encode(const unsigned char *in, size_t n, OutBuf *out) {
    size_t i = 0;
    while (i + 2u < n) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | (uint32_t)in[i + 2];
        out->putc( B64[(v >> 18) & 63u]);
        out->putc( B64[(v >> 12) & 63u]);
        out->putc( B64[(v >> 6) & 63u]);
        out->putc( B64[v & 63u]);
        i += 3u;
    }
    if (i < n) {
        uint32_t v = (uint32_t)in[i] << 16;
        int rem = (int)(n - i);
        if (rem == 2)
            v |= (uint32_t)in[i + 1] << 8;
        out->putc( B64[(v >> 18) & 63u]);
        out->putc( B64[(v >> 12) & 63u]);
        out->putc( rem == 2 ? B64[(v >> 6) & 63u] : '=');
        out->putc( '=');
    }
}

/* ------------------------------------------------------------------ */
/* Screen model                                                        */
/* ------------------------------------------------------------------ */

class Cell {
public:
    uint32_t ch;
    int32_t fg;
    int32_t bg;
    uint8_t attrs;

    Cell() {
        this->ch = 0;
        this->fg = 0;
        this->bg = 0;
        this->attrs = 0;
    }

    void reset(void) {
        this->ch = (uint32_t)' ';
        this->fg = COL_DEFAULT;
        this->bg = COL_DEFAULT;
        this->attrs = 0;
    }
};

class Pane {
public:
    int used;
    int master;
    pid_t pid;
    int alive;
    int width;
    int height;
    Cell *cells;
    int cur_x;
    int cur_y;
    int saved_x;
    int saved_y;
    int scroll_top;
    int scroll_bottom;
    int wrap_pending;
    int32_t cur_fg;
    int32_t cur_bg;
    uint8_t cur_attrs;
    char title[64];
    /* escape parser */
    int pstate;
    char seq[160];
    int seq_len;
    int seq_overflow;
    /* utf8 decoder */
    uint32_t u_cp;
    int u_need;
    /* scrollback ring of owned text lines */
    char **hist;
    int hist_cap;
    int hist_count;
    int hist_head;
    int hist_limit;

    Pane() {
        this->used = 0;
        this->master = -1;
        this->pid = -1;
        this->alive = 0;
        this->width = 0;
        this->height = 0;
        this->cells = (Cell *)0;
        this->hist = (char **)0;
        this->hist_cap = 0;
        this->hist_count = 0;
        this->hist_head = 0;
        this->hist_limit = 0;
    }

    int cell_index(int x, int y);
    Cell cell_at(int x, int y);
    void cell_put(int x, int y, Cell c);
    void cell_blank(int x, int y);
    void fill_blank(void);
    void release_history(void);
    void release(void);
    void hist_push(void);
    const char *hist_line(int i);
    void scroll_up(int n);
    void scroll_down(int n);
    void line_feed(void);
    void emit_char(uint32_t ch);
    void putc_run(const unsigned char *data, int n);
    void resize(int w, int h);
    int row_text(int y, char *out, int outsz);
    void sgr(const int *params, int n);
    void csi_exec(char final, const int *params, int n, int priv);
    void feed(const unsigned char *data, int len);
    void init(int cols, int rows);
    int spawn_shell(int cols, int rows);
    void terminate(void);
    void mark_dead(void);
    void write_input(const unsigned char *data, int len);
    int total_lines(void);
    int line_global(int copy_off, int copy_cy);
    void line_global_text(int g, char *out, int outsz);
    int search(const char *needle, int from, int dir);
};

enum {
    PS_GROUND = 0,
    PS_ESC = 1,
    PS_CSI = 2,
    PS_OSC = 3,
    PS_OSC_ESC = 4,
    PS_SKIP1 = 5
};

int Pane::cell_index(int x, int y) {
    if (x < 0)
        x = 0;
    if (x >= this->width)
        x = this->width - 1;
    if (y < 0)
        y = 0;
    if (y >= this->height)
        y = this->height - 1;
    return y * this->width + x;
}

Cell Pane::cell_at(int x, int y) {
    return this->cells[this->cell_index(x, y)];
}

void Pane::cell_put(int x, int y, Cell c) {
    this->cells[this->cell_index(x, y)] = c;
}

void Pane::cell_blank(int x, int y) {
    Cell c = Cell();
    c.reset();
    this->cell_put(x, y, c);
}

void Pane::fill_blank(void) {
    int i;
    int total = this->width * this->height;
    for (i = 0; i < total; i++) {
        Cell c = Cell();
        c.reset();
        this->cells[i] = c;
    }
}

void Pane::release_history(void) {
    int i;
    if (this->hist != (char **)0) {
        for (i = 0; i < this->hist_cap; i++) {
            if (this->hist[i] != (char *)0)
                stdlib_release(this->hist[i]);
        }
        stdlib_release(this->hist);
    }
    this->hist = (char **)0;
    this->hist_cap = 0;
    this->hist_count = 0;
    this->hist_head = 0;
}

void Pane::release(void) {
    if (this->cells != (Cell *)0)
        stdlib_release(this->cells);
    this->cells = (Cell *)0;
    this->release_history();
    this->used = 0;
}

void Pane::hist_push(void) {
    char buf[MAX_LINE_CHARS];
    int n = 0;
    int x;
    int limit = this->hist_limit > 0 ? this->hist_limit : MAX_HIST_DEFAULT;
    if (this->width > MAX_LINE_CHARS - 8)
        limit = limit; /* wide lines are truncated below */
    for (x = 0; x < this->width && n < MAX_LINE_CHARS - 8; x++) {
        uint32_t ch = this->cells[x].ch;
        if (ch == 0u)
            ch = (uint32_t)' ';
        n += utf8_encode(ch, &buf[n]);
    }
    while (n > 0 && buf[n - 1] == ' ')
        n--;
    buf[n] = '\0';
    if (limit <= 0)
        return;
    if (this->hist_cap == 0) {
        int cap = 64;
        if (cap > limit)
            cap = limit;
        char **h = (char **)stdlib_alloc((size_t)cap * sizeof(char *));
        int i;
        for (i = 0; i < cap; i++)
            h[i] = (char *)0;
        this->hist = h;
        this->hist_cap = cap;
    }
    if (this->hist_count == this->hist_cap && this->hist_cap < limit) {
        int next = this->hist_cap * 2;
        if (next > limit)
            next = limit;
        char **h = (char **)stdlib_alloc((size_t)next * sizeof(char *));
        int i;
        for (i = 0; i < next; i++)
            h[i] = (char *)0;
        for (i = 0; i < this->hist_count; i++)
            h[i] = this->hist[(this->hist_head + i) % this->hist_cap];
        stdlib_release(this->hist);
        this->hist = h;
        this->hist_cap = next;
        this->hist_head = 0;
    }
    if (this->hist_count < this->hist_cap) {
        int slot = (this->hist_head + this->hist_count) % this->hist_cap;
        this->hist[slot] = ct_strdup(buf);
        this->hist_count++;
    } else {
        /* ring is full: overwrite the oldest line */
        if (this->hist[this->hist_head] != (char *)0)
            stdlib_release(this->hist[this->hist_head]);
        this->hist[this->hist_head] = ct_strdup(buf);
        this->hist_head = (this->hist_head + 1) % this->hist_cap;
    }
}

/* History line i, 0 = oldest. */
const char *Pane::hist_line(int i) {
    if (i < 0 || i >= this->hist_count || this->hist_cap <= 0)
        return "";
    return this->hist[(this->hist_head + i) % this->hist_cap];
}

void Pane::scroll_up(int n) {
    int rows = this->scroll_bottom - this->scroll_top + 1;
    int k;
    if (n <= 0)
        return;
    if (n > rows)
        n = rows;
    for (k = 0; k < n; k++) {
        int y;
        if (this->scroll_top == 0)
            this->hist_push();
        for (y = this->scroll_top; y < this->scroll_bottom; y++) {
            int x;
            for (x = 0; x < this->width; x++)
                this->cells[y * this->width + x] = this->cells[(y + 1) * this->width + x];
        }
        int x;
        for (x = 0; x < this->width; x++)
            this->cells[this->scroll_bottom * this->width + x].reset();
    }
}

void Pane::scroll_down(int n) {
    int rows = this->scroll_bottom - this->scroll_top + 1;
    int k;
    if (n <= 0)
        return;
    if (n > rows)
        n = rows;
    for (k = 0; k < n; k++) {
        int y;
        for (y = this->scroll_bottom; y > this->scroll_top; y--) {
            int x;
            for (x = 0; x < this->width; x++)
                this->cells[y * this->width + x] = this->cells[(y - 1) * this->width + x];
        }
        int x;
        for (x = 0; x < this->width; x++)
            this->cells[this->scroll_top * this->width + x].reset();
    }
}

void Pane::line_feed(void) {
    this->wrap_pending = 0;
    if (this->cur_y == this->scroll_bottom) {
        this->scroll_up(1);
    } else if (this->cur_y < this->height - 1) {
        this->cur_y++;
    }
}

void Pane::emit_char(uint32_t ch) {
    if (this->wrap_pending) {
        this->wrap_pending = 0;
        this->cur_x = 0;
        this->line_feed();
    }
    Cell c = this->cell_at(this->cur_x, this->cur_y);
    c.ch = ch;
    c.fg = this->cur_fg;
    c.bg = this->cur_bg;
    c.attrs = this->cur_attrs;
    this->cell_put(this->cur_x, this->cur_y, c);
    if (this->cur_x + 1 >= this->width) {
        this->cur_x = this->width - 1;
        this->wrap_pending = 1;
    } else {
        this->cur_x++;
    }
}

/* Fast path: write a run of printable ASCII bytes into the current row. */
void Pane::putc_run(const unsigned char *data, int n) {
    int i = 0;
    while (i < n) {
        int space;
        int take;
        int k;
        if (this->wrap_pending) {
            this->wrap_pending = 0;
            this->cur_x = 0;
            this->line_feed();
        }
        space = this->width - this->cur_x;
        take = n - i;
        if (take > space)
            take = space;
        int x = this->cur_x;
        for (k = 0; k < take; k++) {
            Cell c = this->cell_at(x + k, this->cur_y);
            c.ch = (uint32_t)data[i + k];
            c.fg = this->cur_fg;
            c.bg = this->cur_bg;
            c.attrs = this->cur_attrs;
            this->cell_put(x + k, this->cur_y, c);
        }
        this->cur_x = x + take;
        i += take;
        if (this->cur_x >= this->width) {
            this->cur_x = this->width - 1;
            this->wrap_pending = 1;
        }
    }
}

void Pane::resize(int w, int h) {
    int old_w = this->width;
    int old_h = this->height;
    int y;
    if (w < 1)
        w = 1;
    if (h < 1)
        h = 1;
    if (w == old_w && h == old_h)
        return;
    Cell *nc = (Cell *)stdlib_alloc((size_t)w * (size_t)h * sizeof(Cell));
    int i;
    for (i = 0; i < w * h; i++) {
        Cell c = Cell();
        c.reset();
        nc[i] = c;
    }
    int max_y = h < old_h ? h : old_h;
    for (y = 0; y < max_y; y++) {
        int max_x = w < old_w ? w : old_w;
        int x;
        for (x = 0; x < max_x; x++) {
            Cell oldc = this->cells[y * old_w + x];
            if (oldc.ch != 0u)
                nc[y * w + x] = oldc;
        }
    }
    if (this->cells != (Cell *)0)
        stdlib_release(this->cells);
    this->cells = nc;
    this->width = w;
    this->height = h;
    if (this->cur_x >= w)
        this->cur_x = w - 1;
    if (this->cur_y >= h)
        this->cur_y = h - 1;
    if (this->saved_x >= w)
        this->saved_x = w - 1;
    if (this->saved_y >= h)
        this->saved_y = h - 1;
    this->scroll_top = 0;
    this->scroll_bottom = h - 1;
    this->wrap_pending = 0;
    if (this->master >= 0) {
        struct winsize ws;
        memset(&ws, 0, sizeof ws);
        ws.ws_row = (unsigned short)h;
        ws.ws_col = (unsigned short)w;
        ws.ws_xpixel = 0;
        ws.ws_ypixel = 0;
        ioctl(this->master, TIOCSWINSZ, &ws);
    }
}

/* Plain text of a screen row (right-trimmed). Returns characters written. */
int Pane::row_text(int y, char *out, int outsz) {
    int x;
    int n = 0;
    char line[MAX_LINE_CHARS];
    if (y < 0 || y >= this->height) {
        if (outsz > 0)
            out[0] = '\0';
        return 0;
    }
    for (x = 0; x < this->width && n < MAX_LINE_CHARS - 8; x++) {
        uint32_t ch = this->cells[y * this->width + x].ch;
        if (ch == 0u)
            ch = (uint32_t)' ';
        n += utf8_encode(ch, &line[n]);
    }
    while (n > 0 && line[n - 1] == ' ')
        n--;
    line[n] = '\0';
    if (n > outsz - 1)
        n = outsz - 1;
    memcpy(out, line, (size_t)n);
    out[n] = '\0';
    return n;
}

/* ------------------------------------------------------------------ */
/* VT parser: feed bytes from the pty into the pane screen             */
/* ------------------------------------------------------------------ */

static int csi_param_at(const int *params, int n, int idx, int def) {
    if (idx < 0 || idx >= n)
        return def;
    if (params[idx] <= 0)
        return def;
    return params[idx];
}

void Pane::sgr(const int *params, int n) {
    int i = 0;
    if (n == 0) {
        this->cur_fg = COL_DEFAULT;
        this->cur_bg = COL_DEFAULT;
        this->cur_attrs = 0;
        return;
    }
    while (i < n) {
        int v = params[i];
        if (v == 0) {
            this->cur_fg = COL_DEFAULT;
            this->cur_bg = COL_DEFAULT;
            this->cur_attrs = 0;
        } else if (v == 1) {
            this->cur_attrs |= ATTR_BOLD;
        } else if (v == 2) {
            this->cur_attrs |= ATTR_DIM;
        } else if (v == 3) {
            this->cur_attrs |= ATTR_ITALIC;
        } else if (v == 4) {
            this->cur_attrs |= ATTR_UNDERLINE;
        } else if (v == 7) {
            this->cur_attrs |= ATTR_REVERSE;
        } else if (v == 22) {
            this->cur_attrs &= (uint8_t)~(ATTR_BOLD | ATTR_DIM);
        } else if (v == 23) {
            this->cur_attrs &= (uint8_t)~ATTR_ITALIC;
        } else if (v == 24) {
            this->cur_attrs &= (uint8_t)~ATTR_UNDERLINE;
        } else if (v == 27) {
            this->cur_attrs &= (uint8_t)~ATTR_REVERSE;
        } else if (v >= 30 && v <= 37) {
            this->cur_fg = v - 30;
        } else if (v == 39) {
            this->cur_fg = COL_DEFAULT;
        } else if (v >= 40 && v <= 47) {
            this->cur_bg = v - 40;
        } else if (v == 49) {
            this->cur_bg = COL_DEFAULT;
        } else if (v >= 90 && v <= 97) {
            this->cur_fg = v - 90 + 8;
        } else if (v >= 100 && v <= 107) {
            this->cur_bg = v - 100 + 8;
        } else if (v == 38 || v == 48) {
            int32_t *target = v == 38 ? &this->cur_fg : &this->cur_bg;
            if (i + 1 < n && params[i + 1] == 5 && i + 2 < n) {
                *target = params[i + 2] & 0xFF;
                i += 2;
            } else if (i + 1 < n && params[i + 1] == 2 && i + 4 < n) {
                int r = params[i + 2] & 0xFF;
                int g = params[i + 3] & 0xFF;
                int b = params[i + 4] & 0xFF;
                *target = 0x1000000 | (r << 16) | (g << 8) | b;
                i += 4;
            }
        }
        i++;
    }
}

void Pane::csi_exec(char final, const int *params, int n, int priv) {
    int px = csi_param_at(params, n, 0, 1);
    int py = csi_param_at(params, n, 1, 1);
    int x;
    if (priv) {
        /* private modes (cursor visibility, alt screen, bracketed paste) are
         * accepted and ignored: the multiplexer owns the outer terminal. */
        return;
    }
    switch (final) {
    case 'A':
        this->wrap_pending = 0;
        this->cur_y -= px;
        if (this->cur_y < this->scroll_top)
            this->cur_y = this->scroll_top;
        break;
    case 'B':
        this->wrap_pending = 0;
        this->cur_y += px;
        if (this->cur_y > this->scroll_bottom)
            this->cur_y = this->scroll_bottom;
        break;
    case 'C':
        this->wrap_pending = 0;
        this->cur_x += px;
        if (this->cur_x > this->width - 1)
            this->cur_x = this->width - 1;
        break;
    case 'D':
        this->wrap_pending = 0;
        this->cur_x -= px;
        if (this->cur_x < 0)
            this->cur_x = 0;
        break;
    case 'E':
        this->cur_y += px;
        if (this->cur_y > this->scroll_bottom)
            this->cur_y = this->scroll_bottom;
        this->cur_x = 0;
        break;
    case 'F':
        this->cur_y -= px;
        if (this->cur_y < this->scroll_top)
            this->cur_y = this->scroll_top;
        this->cur_x = 0;
        break;
    case 'G':
        this->cur_x = px - 1;
        if (this->cur_x < 0)
            this->cur_x = 0;
        if (this->cur_x > this->width - 1)
            this->cur_x = this->width - 1;
        break;
    case 'd':
        this->cur_y = px - 1;
        if (this->cur_y < 0)
            this->cur_y = 0;
        if (this->cur_y > this->height - 1)
            this->cur_y = this->height - 1;
        break;
    case 'H':
    case 'f':
        this->cur_y = px - 1;
        this->cur_x = py - 1;
        if (this->cur_y < 0)
            this->cur_y = 0;
        if (this->cur_y > this->height - 1)
            this->cur_y = this->height - 1;
        if (this->cur_x < 0)
            this->cur_x = 0;
        if (this->cur_x > this->width - 1)
            this->cur_x = this->width - 1;
        this->wrap_pending = 0;
        break;
    case 'J': {
        int mode = params[0];
        int top = 0;
        int bot = this->height;
        if (mode == 0) {
            top = this->cur_y;
        } else if (mode == 1) {
            bot = this->cur_y + 1;
        }
        if (mode == 0) {
            for (x = this->cur_x; x < this->width; x++)
                this->cell_blank(x, this->cur_y);
            for (int y = this->cur_y + 1; y < this->height; y++)
                for (x = 0; x < this->width; x++)
                    this->cell_blank(x, y);
        } else if (mode == 1) {
            for (int y = 0; y < this->cur_y; y++)
                for (x = 0; x < this->width; x++)
                    this->cell_blank(x, y);
            for (x = 0; x <= this->cur_x && x < this->width; x++)
                this->cell_blank(x, this->cur_y);
        } else {
            (void)top;
            (void)bot;
            int y;
            for (y = 0; y < this->height; y++)
                for (x = 0; x < this->width; x++)
                    this->cell_blank(x, y);
        }
        break;
    }
    case 'K': {
        int mode = params[0];
        if (mode == 0) {
            for (x = this->cur_x; x < this->width; x++)
                this->cell_blank(x, this->cur_y);
        } else if (mode == 1) {
            for (x = 0; x <= this->cur_x && x < this->width; x++)
                this->cell_blank(x, this->cur_y);
        } else {
            for (x = 0; x < this->width; x++)
                this->cell_blank(x, this->cur_y);
        }
        break;
    }
    case 'L':
        if (this->cur_y >= this->scroll_top && this->cur_y <= this->scroll_bottom) {
            int save_top = this->scroll_top;
            this->scroll_top = this->cur_y;
            this->scroll_down(px);
            this->scroll_top = save_top;
        }
        break;
    case 'M':
        if (this->cur_y >= this->scroll_top && this->cur_y <= this->scroll_bottom) {
            int save_top = this->scroll_top;
            this->scroll_top = this->cur_y;
            this->scroll_up(px);
            this->scroll_top = save_top;
        }
        break;
    case 'P': {
        int y = this->cur_y;
        int k;
        if (px > this->width)
            px = this->width;
        for (k = this->cur_x; k < this->width; k++) {
            if (k + px < this->width)
                this->cells[y * this->width + k] = this->cells[y * this->width + k + px];
            else
                this->cell_blank(k, y);
        }
        break;
    }
    case '@': {
        int y = this->cur_y;
        int k;
        if (px > this->width)
            px = this->width;
        for (k = this->width - 1; k >= this->cur_x; k--) {
            if (k - px >= this->cur_x)
                this->cells[y * this->width + k] = this->cells[y * this->width + k - px];
            else
                this->cell_blank(k, y);
        }
        break;
    }
    case 'X': {
        int k;
        for (k = this->cur_x; k < this->cur_x + px && k < this->width; k++)
            this->cell_blank(k, this->cur_y);
        break;
    }
    case 'S':
        this->scroll_up(px);
        break;
    case 'T':
        this->scroll_down(px);
        break;
    case 'm':
        this->sgr(params, n);
        break;
    case 'r': {
        int top = csi_param_at(params, n, 0, 1) - 1;
        int bot = csi_param_at(params, n, 1, this->height) - 1;
        if (top < 0)
            top = 0;
        if (bot > this->height - 1)
            bot = this->height - 1;
        if (top < bot) {
            this->scroll_top = top;
            this->scroll_bottom = bot;
            this->cur_x = 0;
            this->cur_y = 0;
        }
        break;
    }
    case 's':
        this->saved_x = this->cur_x;
        this->saved_y = this->cur_y;
        break;
    case 'u':
        this->cur_x = this->saved_x;
        this->cur_y = this->saved_y;
        break;
    default:
        break;
    }
}

void Pane::feed(const unsigned char *data, int len) {
    int i;
    for (i = 0; i < len; i++) {
        unsigned char b = data[i];
        if (this->pstate == PS_GROUND) {
            if (this->u_need > 0) {
                if ((b & 0xC0u) == 0x80u) {
                    this->u_cp = (this->u_cp << 6) | (uint32_t)(b & 0x3Fu);
                    this->u_need--;
                    if (this->u_need == 0)
                        this->emit_char(this->u_cp);
                    continue;
                }
                this->u_need = 0;
            }
            if (b >= 0x20 && b < 0x7f) {
                int j = i + 1;
                while (j < len && data[j] >= 0x20 && data[j] < 0x7f)
                    j++;
                this->putc_run(data + i, j - i);
                i = j - 1;
                continue;
            }
            if (b == 0x1Bu) {
                this->pstate = PS_ESC;
            } else if (b == '\r') {
                this->cur_x = 0;
                this->wrap_pending = 0;
            } else if (b == '\n') {
                this->line_feed();
            } else if (b == '\b') {
                this->wrap_pending = 0;
                if (this->cur_x > 0)
                    this->cur_x--;
            } else if (b == '\t') {
                int next = ((this->cur_x / 8) + 1) * 8;
                this->wrap_pending = 0;
                if (next > this->width - 1)
                    next = this->width - 1;
                this->cur_x = next;
            } else if (b == 0x07) {
                /* BEL: nothing */
            } else if (b < 0x20) {
                /* other C0 controls ignored */
            } else if ((b & 0xE0u) == 0xC0u) {
                this->u_cp = (uint32_t)(b & 0x1Fu);
                this->u_need = 1;
            } else if ((b & 0xF0u) == 0xE0u) {
                this->u_cp = (uint32_t)(b & 0x0Fu);
                this->u_need = 2;
            } else if ((b & 0xF8u) == 0xF0u) {
                this->u_cp = (uint32_t)(b & 0x07u);
                this->u_need = 3;
            }
        } else if (this->pstate == PS_ESC) {
            if (b == '[') {
                this->pstate = PS_CSI;
                this->seq_len = 0;
                this->seq_overflow = 0;
            } else if (b == ']') {
                this->pstate = PS_OSC;
                this->seq_len = 0;
                this->seq_overflow = 0;
            } else if (b == '7') {
                this->saved_x = this->cur_x;
                this->saved_y = this->cur_y;
                this->pstate = PS_GROUND;
            } else if (b == '8') {
                this->cur_x = this->saved_x;
                this->cur_y = this->saved_y;
                this->pstate = PS_GROUND;
            } else if (b == 'M') {
                if (this->cur_y == this->scroll_top) {
                    this->scroll_down(1);
                } else if (this->cur_y > 0) {
                    this->cur_y--;
                }
                this->pstate = PS_GROUND;
            } else if (b == 'D') {
                this->line_feed();
                this->pstate = PS_GROUND;
            } else if (b == 'E') {
                this->cur_x = 0;
                this->line_feed();
                this->pstate = PS_GROUND;
            } else if (b == '(' || b == ')' || b == '*' || b == '+') {
                this->pstate = PS_SKIP1;
            } else if (b == 'c') {
                int k;
                this->cur_fg = COL_DEFAULT;
                this->cur_bg = COL_DEFAULT;
                this->cur_attrs = 0;
                this->cur_x = 0;
                this->cur_y = 0;
                this->scroll_top = 0;
                this->scroll_bottom = this->height - 1;
                for (k = 0; k < this->width * this->height; k++)
                    this->cells[k].reset();
                this->pstate = PS_GROUND;
            } else {
                this->pstate = PS_GROUND;
            }
        } else if (this->pstate == PS_SKIP1) {
            this->pstate = PS_GROUND;
        } else if (this->pstate == PS_CSI) {
            if (b >= 0x40 && b <= 0x7E) {
                char final = (char)b;
                int params[16];
                int np = 0;
                int cur = 0;
                int have_digit = 0;
                int priv = 0;
                int k;
                for (k = 0; k < this->seq_len; k++) {
                    char c = this->seq[k];
                    if (c == '?') {
                        priv = 1;
                    } else if (c >= '0' && c <= '9') {
                        cur = cur * 10 + (c - '0');
                        if (cur > 99999)
                            cur = 99999;
                        have_digit = 1;
                    } else if (c == ';' || c == ':') {
                        if (np < 16) {
                            params[np++] = have_digit ? cur : 0;
                        }
                        cur = 0;
                        have_digit = 0;
                    }
                }
                if (np < 16) {
                    params[np++] = have_digit ? cur : (this->seq_len == 0 ? 0 : 0);
                }
                if (!this->seq_overflow)
                    this->csi_exec(final, params, np, priv);
                this->pstate = PS_GROUND;
            } else if (this->seq_len < (int)sizeof(this->seq) - 1) {
                this->seq[this->seq_len++] = (char)b;
            } else {
                this->seq_overflow = 1;
            }
        } else if (this->pstate == PS_OSC) {
            if (b == 0x07) {
                this->seq[this->seq_len < (int)sizeof(this->seq) - 1 ? this->seq_len : (int)sizeof(this->seq) - 2] = '\0';
                if (this->seq_len > 2 && (this->seq[0] == '0' || this->seq[0] == '2') && this->seq[1] == ';') {
                    strncpy(this->title, this->seq + 2, sizeof(this->title) - 1);
                    this->title[sizeof(this->title) - 1] = '\0';
                }
                this->pstate = PS_GROUND;
            } else if (b == 0x1B) {
                this->pstate = PS_OSC_ESC;
            } else if (this->seq_len < (int)sizeof(this->seq) - 1) {
                this->seq[this->seq_len++] = (char)b;
            }
        } else if (this->pstate == PS_OSC_ESC) {
            if (b == '\\') {
                if (this->seq_len > 2 && (this->seq[0] == '0' || this->seq[0] == '2') && this->seq[1] == ';') {
                    this->seq[this->seq_len] = '\0';
                    strncpy(this->title, this->seq + 2, sizeof(this->title) - 1);
                    this->title[sizeof(this->title) - 1] = '\0';
                }
                this->pstate = PS_GROUND;
            } else if (b == 0x07) {
                this->pstate = PS_GROUND;
            } else {
                this->pstate = PS_OSC;
                if (this->seq_len < (int)sizeof(this->seq) - 1)
                    this->seq[this->seq_len++] = (char)b;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Layout tree                                                         */
/* ------------------------------------------------------------------ */

class Rect {
public:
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
};

class LayoutNode {
public:
    int leaf;
    int pane;
    int dir;
    double ratio;
    int a;
    int b;

    LayoutNode() {
        this->leaf = 0;
        this->pane = -1;
        this->dir = -2;
        this->ratio = 0.5;
        this->a = -1;
        this->b = -1;
    }

    void reset_empty(void) {
        this->leaf = 0;
        this->pane = -1;
        this->dir = -2;
        this->ratio = 0.5;
        this->a = -1;
        this->b = -1;
    }

    void reset_leaf(void) {
        this->leaf = 1;
        this->pane = -1;
        this->dir = -1;
        this->ratio = 0.5;
        this->a = -1;
        this->b = -1;
    }

    int is_free(void) {
        return this->leaf == 0 && this->pane == -1 && this->dir == -2;
    }
};

class Window {
public:
    int used;
    char name[64];
    Pane panes[MAX_PANES];
    LayoutNode nodes[MAX_LAYOUT_NODES];
    int node_count;
    int root;
    int active;
    int zoomed;

    Window() {
        this->used = 0;
        this->name[0] = '\0';
        this->node_count = 0;
        this->root = -1;
        this->active = 0;
        this->zoomed = 0;
    }

    Pane *active_pane(void);
    int pane_count(void);
    int layout_new_node(void);
    void layout_reset(void);
    int layout_leaf_for(int pane);
    int layout_parent_of(int target);
    int layout_split(int pane, int new_pane, int dir);
    void layout_remove(int pane);
    void compute_layout(int node, Rect r, Rect *out);
    void prepare(const char *name);
    void destroy(void);
};

#define PROMPT_NONE 0
#define PROMPT_RENAME_WINDOW 1
#define PROMPT_RENAME_SESSION 2
#define PROMPT_SEARCH 3

class SessionState {
public:
    char name[64];
    Window windows[MAX_WINDOWS];
    int cur;
    /* attached client */
    int client_fd;
    int client_w;
    int client_h;
    int cols;
    int rows;
    /* input modes */
    int prefix;
    int prefix_esc;
    int help;
    int prompt_kind;
    char prompt[PROMPT_MAX];
    int prompt_len;
    /* copy mode */
    int copy_mode;
    int copy_off;
    int copy_cy;
    char search[SEARCH_MAX];
    int search_on;
    int search_g;
    int search_dir;
    int copy_esc;
    int copy_param;
    int in_ctl;
    char ctl[64];
    int ctl_len;
    /* transient status message */
    char msg[MSG_MAX];
    uint32_t msg_until;
    int dirty;
    int quit;
    /* frame buffer */
    Cell *frame;
    int frame_w;
    int frame_h;
    int listen_fd;

    SessionState();
    void reset(void);

    Window *cur_window(void);
    Pane *active_pane(void);
    int next_free_window(void);
    int create_window(int slot, const char *name);
    void destroy_window(int slot);
    int split(int dir);
    int kill_pane(int pane_idx);
    int new_window(void);
    int window_gone(void);
    void select_window(int slot);
    void cycle_window(int dir);
    void apply_layout(void);
    void frame_ensure(int w, int h);
    void frame_blank(void);
    void frame_put(int x, int y, uint32_t ch, int fg, int bg, uint8_t attrs);
    void frame_text(int x, int y, int maxw, const char *text, int fg, int bg, uint8_t attrs);
    void copy_clamp(Pane *p);
    void copy_start(void);
    void copy_move(int dy);
    void copy_search_commit(void);
    void copy_search_next(int dir);
    void copy_yank(void);
    void draw_box(Rect r, int active);
    void render_help_overlay(void);
    void render_status_bar(void);
    int composite(int w, int h, int *out_cx, int *out_cy);
    void emit_ansi(OutBuf *o, int cx, int cy, int show_cursor);
    void emit_text(OutBuf *o);
    void render_to_client(void);
    void set_msg(const char *text);
    void prompt_begin(int kind);
    void prompt_cancel(void);
    void prompt_commit(void);
    void select_pane_dir(int dir);
    void cycle_pane(void);
    void detach(void);
    void command_char(unsigned char b);
    void handle_prefix_arrow(unsigned char letter);
    void set_size(int w, int h);
    void handle_ctl(const char *ctl);
    void handle_input(const unsigned char *buf, int n);
    int rename_socket(const char *new_name);
    void build_info(OutBuf *o);
    void build_capture(int include_history, OutBuf *o);
    void purge_dead(void);
    void read_pane(int wslot, int pslot);
    void handle_action(const char *action, char *resp, size_t respsz);
    void handle_connection(int fd);
    void run_server(void);
    void render_pane_into(Window *w, int pane_idx, Rect r, int active, int *cur_x, int *cur_y,
                          int *show_cursor);
};

CPLUS_NULLABLE Window * SessionState::cur_window() {
    if (this->cur < 0 || this->cur >= MAX_WINDOWS)
        return (Window *)0;
    if (!this->windows[this->cur].used)
        return (Window *)0;
    return &this->windows[this->cur];
}

CPLUS_NULLABLE Pane * Window::active_pane() {
    if (this->active < 0 || this->active >= MAX_PANES)
        return (Pane *)0;
    if (!this->panes[this->active].used)
        return (Pane *)0;
    return &this->panes[this->active];
}

Pane * SessionState::active_pane() {
    Window *w = this->cur_window();
    if (w == (Window *)0)
        return (Pane *)0;
    return w->active_pane();
}

int Window::pane_count() {
    int i;
    int n = 0;
    for (i = 0; i < MAX_PANES; i++) {
        if (this->panes[i].used)
            n++;
    }
    return n;
}

int Window::layout_new_node() {
    int i;
    for (i = 0; i < this->node_count; i++) {
        if (this->nodes[i].leaf == 0 && this->nodes[i].pane == -1 && this->nodes[i].dir == -2) {
            this->nodes[i].leaf = 1;
            this->nodes[i].dir = -1;
            this->nodes[i].ratio = 0.5;
            this->nodes[i].a = -1;
            this->nodes[i].b = -1;
            return i;
        }
    }
    if (this->node_count < MAX_LAYOUT_NODES) {
        int idx = this->node_count++;
        this->nodes[idx].leaf = 1;
        this->nodes[idx].pane = -1;
        this->nodes[idx].dir = -1;
        this->nodes[idx].ratio = 0.5;
        this->nodes[idx].a = -1;
        this->nodes[idx].b = -1;
        return idx;
    }
    return -1;
}

void Window::layout_reset() {
    int i;
    for (i = 0; i < MAX_LAYOUT_NODES; i++) {
        this->nodes[i].leaf = 0;
        this->nodes[i].pane = -1;
        this->nodes[i].dir = -2;
        this->nodes[i].ratio = 0.5;
        this->nodes[i].a = -1;
        this->nodes[i].b = -1;
    }
    this->node_count = 0;
    this->root = -1;
}

int Window::layout_leaf_for(int pane) {
    int i;
    for (i = 0; i < this->node_count; i++) {
        if (this->nodes[i].leaf && this->nodes[i].pane == pane)
            return i;
    }
    return -1;
}

int Window::layout_parent_of(int target) {
    int i;
    for (i = 0; i < this->node_count; i++) {
        if (this->nodes[i].leaf)
            continue;
        if (this->nodes[i].a == target || this->nodes[i].b == target)
            return i;
    }
    return -1;
}

/* Split the layout leaf holding `pane` with a new leaf for `new_pane`. */
int Window::layout_split(int pane, int new_pane, int dir) {
    int leaf = this->layout_leaf_for(pane);
    int na, nb;
    if (leaf < 0)
        return -1;
    na = this->layout_new_node();
    if (na < 0)
        return -1;
    this->nodes[na].leaf = 1;
    this->nodes[na].pane = pane;
    this->nodes[na].dir = -1;
    this->nodes[na].a = -1;
    this->nodes[na].b = -1;
    nb = this->layout_new_node();
    if (nb < 0)
        return -1;
    this->nodes[nb].leaf = 1;
    this->nodes[nb].pane = new_pane;
    this->nodes[nb].dir = -1;
    this->nodes[nb].a = -1;
    this->nodes[nb].b = -1;
    this->nodes[leaf].leaf = 0;
    this->nodes[leaf].pane = -1;
    this->nodes[leaf].dir = dir;
    this->nodes[leaf].ratio = 0.5;
    this->nodes[leaf].a = na;
    this->nodes[leaf].b = nb;
    return 0;
}

void Window::layout_remove(int pane) {
    int leaf = this->layout_leaf_for(pane);
    int parent;
    if (leaf < 0)
        return;
    if (leaf == this->root) {
        this->nodes[leaf].leaf = 0;
        this->nodes[leaf].pane = -1;
        this->nodes[leaf].dir = -2;
        this->root = -1;
        return;
    }
    parent = this->layout_parent_of(leaf);
    if (parent < 0)
        return;
    int sibling = this->nodes[parent].a == leaf ? this->nodes[parent].b : this->nodes[parent].a;
    this->nodes[parent] = this->nodes[sibling];
    this->nodes[leaf].leaf = 0;
    this->nodes[leaf].pane = -1;
    this->nodes[leaf].dir = -2;
    this->nodes[sibling].leaf = 0;
    this->nodes[sibling].pane = -1;
    this->nodes[sibling].dir = -2;
}

void Window::compute_layout(int node, Rect r, Rect *out) {
    LayoutNode *n;
    if (node < 0 || node >= this->node_count)
        return;
    n = &this->nodes[node];
    if (n->leaf) {
        if (n->pane >= 0 && n->pane < MAX_PANES)
            out[n->pane] = r;
        return;
    }
    if (n->dir == SPLIT_V) {
        int avail = r.w;
        int lw;
        if (avail >= 6) {
            lw = (int)((double)avail * n->ratio + 0.5);
            if (lw < 3)
                lw = 3;
            if (lw > avail - 3)
                lw = avail - 3;
        } else {
            lw = avail / 2;
        }
        Rect lr, rr;
        lr.x = r.x;
        lr.y = r.y;
        lr.w = lw;
        lr.h = r.h;
        rr.x = r.x + lw;
        rr.y = r.y;
        rr.w = avail - lw;
        rr.h = r.h;
        this->compute_layout(n->a, lr, out);
        this->compute_layout(n->b, rr, out);
    } else {
        int avail = r.h;
        int th;
        if (avail >= 6) {
            th = (int)((double)avail * n->ratio + 0.5);
            if (th < 3)
                th = 3;
            if (th > avail - 3)
                th = avail - 3;
        } else {
            th = avail / 2;
        }
        Rect tr, br;
        tr.x = r.x;
        tr.y = r.y;
        tr.w = r.w;
        tr.h = th;
        br.x = r.x;
        br.y = r.y + th;
        br.w = r.w;
        br.h = avail - th;
        this->compute_layout(n->a, tr, out);
        this->compute_layout(n->b, br, out);
    }
}

SessionState::SessionState() {
    this->reset();
}

void SessionState::reset(void) {
    int i;
    this->name[0] = '\0';
    this->cur = 0;
    this->client_fd = -1;
    this->client_w = 0;
    this->client_h = 0;
    this->cols = 0;
    this->rows = 0;
    this->prefix = 0;
    this->prefix_esc = 0;
    this->help = 0;
    this->prompt_kind = 0;
    this->prompt[0] = '\0';
    this->prompt_len = 0;
    this->copy_mode = 0;
    this->copy_off = 0;
    this->copy_cy = 0;
    this->search[0] = '\0';
    this->search_on = 0;
    this->search_g = -1;
    this->search_dir = 0;
    this->copy_esc = 0;
    this->copy_param = 0;
    this->in_ctl = 0;
    this->ctl[0] = '\0';
    this->ctl_len = 0;
    this->msg[0] = '\0';
    this->msg_until = 0;
    this->dirty = 0;
    this->quit = 0;
    this->frame = (Cell *)0;
    this->frame_w = 0;
    this->frame_h = 0;
    this->listen_fd = -1;
    for (i = 0; i < MAX_WINDOWS; i++)
        this->windows[i].used = 0;
}

void Window::prepare(const char *name) {
    int i;
    this->used = 1;
    strncpy(this->name, name, sizeof(this->name) - 1);
    this->name[sizeof(this->name) - 1] = '\0';
    this->layout_reset();
    for (i = 0; i < MAX_PANES; i++)
        this->panes[i].used = 0;
    this->active = 0;
    this->zoomed = 0;
}

void Window::destroy(void) {
    int i;
    if (!this->used)
        return;
    for (i = 0; i < MAX_PANES; i++) {
        if (this->panes[i].used) {
            this->panes[i].terminate();
            this->panes[i].release();
        }
    }
    this->used = 0;
}

/* ------------------------------------------------------------------ */
/* Pane spawning and window lifecycle                                  */
/* ------------------------------------------------------------------ */

static const char *session_shell(void) {
    const char *sh = getenv("CTMUX_SHELL");
    if (sh == (const char *)0 || sh[0] == '\0')
        sh = getenv("SHELL");
    if (sh == (const char *)0 || sh[0] == '\0')
        sh = "/bin/sh";
    return sh;
}

static CPLUS_NULLABLE const char *path_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash != (const char *)0 ? slash + 1 : path;
}

void Pane::init(int cols, int rows) {
    this->used = 1;
    this->master = -1;
    this->pid = -1;
    this->alive = 0;
    this->width = cols > 0 ? cols : 1;
    this->height = rows > 0 ? rows : 1;
    this->cells = (Cell *)stdlib_alloc((size_t)this->width * (size_t)this->height * sizeof(Cell));
    this->fill_blank();
    this->cur_x = 0;
    this->cur_y = 0;
    this->saved_x = 0;
    this->saved_y = 0;
    this->wrap_pending = 0;
    this->cur_fg = COL_DEFAULT;
    this->cur_bg = COL_DEFAULT;
    this->cur_attrs = 0;
    this->title[0] = '\0';
    this->pstate = PS_GROUND;
    this->seq_len = 0;
    this->seq_overflow = 0;
    this->u_cp = 0;
    this->u_need = 0;
    this->hist = (char **)0;
    this->hist_cap = 0;
    this->hist_count = 0;
    this->hist_head = 0;
    this->scroll_top = 0;
    this->scroll_bottom = this->height - 1;
    const char *hl = getenv("CTMUX_HISTORY");
    int lim = hl != (const char *)0 ? atoi(hl) : MAX_HIST_DEFAULT;
    if (lim < 16)
        lim = 16;
    if (lim > 20000)
        lim = 20000;
    this->hist_limit = lim;
}

/* Spawn the shell for a pane on a fresh pty. Returns 0 on success. */
int Pane::spawn_shell(int cols, int rows) {
    char slave_name[128];
    char *sn;
    this->init(cols, rows);
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0)
        return -1;
    if (grantpt(master) != 0 || unlockpt(master) != 0) {
        close(master);
        return -1;
    }
    sn = ptsname(master);
    if (sn == (char *)0) {
        close(master);
        return -1;
    }
    strncpy(slave_name, sn, sizeof(slave_name) - 1);
    slave_name[sizeof(slave_name) - 1] = '\0';
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_row = (unsigned short)this->height;
    ws.ws_col = (unsigned short)this->width;
    ioctl(master, TIOCSWINSZ, &ws);

    const char *shell = session_shell();
    pid_t pid = fork();
    if (pid < 0) {
        close(master);
        return -1;
    }
    if (pid == 0) {
        int fd;
        setsid();
        int slave = open(slave_name, O_RDWR);
        if (slave < 0)
            _exit(126);
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, 0);
        dup2(slave, 1);
        dup2(slave, 2);
        if (slave > 2)
            close(slave);
        for (fd = 3; fd < 1024; fd++)
            close(fd);
        setenv("TERM", "xterm-256color", 1);
        setenv("CTMUX", "1", 1);
        setenv("COLORTERM", "truecolor", 1);
        execl(shell, path_basename(shell), (char *)0);
        execl("/bin/sh", "sh", (char *)0);
        _exit(127);
    }
    int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0)
        fcntl(master, F_SETFL, flags | O_NONBLOCK);
    this->master = master;
    this->pid = pid;
    this->alive = 1;
    return 0;
}

void Pane::terminate(void) {
    if (this->master >= 0) {
        close(this->master);
        this->master = -1;
    }
    if (this->pid > 0) {
        int status = 0;
        int i;
        kill(this->pid, SIGHUP);
        kill(this->pid, SIGTERM);
        for (i = 0; i < 20; i++) {
            pid_t r = waitpid(this->pid, &status, WNOHANG);
            if (r == this->pid || r < 0)
                break;
            ct_sleep_ms(5);
        }
        if (i == 20) {
            kill(this->pid, SIGKILL);
            waitpid(this->pid, &status, 0);
        }
        this->pid = -1;
    }
    this->alive = 0;
}

void Pane::mark_dead(void) {
    if (this->master >= 0) {
        close(this->master);
        this->master = -1;
    }
    this->alive = 0;
}

/* Create a window with one pane in the free slot `slot`; returns index or -1. */
int SessionState::create_window(int slot, const char *name) {
    Window *w;
    if (slot < 0 || slot >= MAX_WINDOWS)
        return -1;
    w = &this->windows[slot];
    w->prepare(name);
    int cols = this->cols > 4 ? this->cols : 80;
    int rows = this->rows > 4 ? this->rows - 4 : 24;
    if (w->panes[0].spawn_shell(cols, rows) != 0) {
        w->used = 0;
        return -1;
    }
    int leaf = w->layout_new_node();
    if (leaf < 0) {
        w->panes[0].terminate();
        w->panes[0].release();
        w->used = 0;
        return -1;
    }
    w->nodes[leaf].leaf = 1;
    w->nodes[leaf].pane = 0;
    w->nodes[leaf].dir = -1;
    w->root = leaf;
    w->active = 0;
    w->zoomed = 0;
    return slot;
}

void SessionState::destroy_window(int slot) {
    this->windows[slot].destroy();
}

int SessionState::split(int dir) {
    Window *w = this->cur_window();
    int free_pane = -1;
    int i;
    if (w == (Window *)0)
        return -1;
    Pane *act = w->active_pane();
    if (act == (Pane *)0)
        return -1;
    for (i = 0; i < MAX_PANES; i++) {
        if (!w->panes[i].used) {
            free_pane = i;
            break;
        }
    }
    if (free_pane < 0) {
        snprintf(this->msg, sizeof this->msg, "pane limit reached (%d)", MAX_PANES);
        this->msg_until = ct_now_ms() + 2000;
        return -1;
    }
    int cols = act->width > 0 ? act->width : 80;
    int rows = act->height > 0 ? act->height : 24;
    if (cols > 60)
        cols = cols / 2 - 1;
    else
        cols = cols > 8 ? cols / 2 : cols;
    if (rows > 12)
        rows = rows / 2 - 1;
    else
        rows = rows > 4 ? rows / 2 : rows;
    if (w->panes[free_pane].spawn_shell(cols, rows) != 0) {
        snprintf(this->msg, sizeof this->msg, "failed to spawn pane: %s", strerror(errno));
        this->msg_until = ct_now_ms() + 2000;
        return -1;
    }
    if (w->layout_split(w->active, free_pane, dir) != 0) {
        w->panes[free_pane].terminate();
        w->panes[free_pane].release();
        snprintf(this->msg, sizeof this->msg, "layout full");
        this->msg_until = ct_now_ms() + 2000;
        return -1;
    }
    w->active = free_pane;
    w->zoomed = 0;
    this->dirty = 1;
    return free_pane;
}

/* Remove a pane from the current window (kills its process). */
int SessionState::kill_pane(int pane_idx) {
    Window *w = this->cur_window();
    int i;
    if (w == (Window *)0)
        return -1;
    if (pane_idx < 0 || pane_idx >= MAX_PANES || !w->panes[pane_idx].used)
        return -1;
    w->panes[pane_idx].terminate();
    w->panes[pane_idx].release();
    w->layout_remove(pane_idx);
    if (w->pane_count() == 0) {
        this->destroy_window(this->cur);
        return 1;
    }
    if (w->active == pane_idx) {
        for (i = 0; i < MAX_PANES; i++) {
            if (w->panes[i].used) {
                w->active = i;
                break;
            }
        }
    }
    this->dirty = 1;
    return 0;
}

int SessionState::next_free_window() {
    int i;
    for (i = 0; i < MAX_WINDOWS; i++) {
        if (!this->windows[i].used)
            return i;
    }
    return -1;
}

int SessionState::new_window() {
    int slot = this->next_free_window();
    if (slot < 0) {
        snprintf(this->msg, sizeof this->msg, "window limit reached (%d)", MAX_WINDOWS);
        this->msg_until = ct_now_ms() + 2000;
        return -1;
    }
    char name[64];
    strncpy(name, path_basename(session_shell()), sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    if (this->create_window(slot, name) < 0)
        return -1;
    this->cur = slot;
    this->dirty = 1;
    return slot;
}

/* After removing the current window, pick another or quit the session. */
int SessionState::window_gone() {
    int i;
    int alive = 0;
    for (i = 0; i < MAX_WINDOWS; i++) {
        if (this->windows[i].used) {
            alive++;
            this->cur = i;
            break;
        }
    }
    if (alive == 0) {
        this->quit = 1;
        return 0;
    }
    this->dirty = 1;
    return 1;
}

void SessionState::select_window(int slot) {
    if (slot < 0 || slot >= MAX_WINDOWS || !this->windows[slot].used)
        return;
    this->cur = slot;
    this->copy_mode = 0;
    this->dirty = 1;
}

void SessionState::cycle_window(int dir) {
    int i;
    int idx = this->cur;
    for (i = 0; i < MAX_WINDOWS; i++) {
        idx = (idx + dir + MAX_WINDOWS) % MAX_WINDOWS;
        if (this->windows[idx].used) {
            this->select_window(idx);
            return;
        }
    }
}

/* Resize every pane to its layout rect for the current client geometry. */
void SessionState::apply_layout() {
    Window *w = this->cur_window();
    Rect rects[MAX_PANES];
    int i;
    if (w == (Window *)0)
        return;
    int cols = this->cols > 0 ? this->cols : 80;
    int rows = this->rows > 0 ? this->rows : 24;
    for (i = 0; i < MAX_PANES; i++) {
        rects[i].x = 0;
        rects[i].y = 0;
        rects[i].w = 0;
        rects[i].h = 0;
    }
    if (w->root >= 0) {
        Rect root;
        root.x = 0;
        root.y = 0;
        root.w = cols;
        root.h = rows - 1;
        if (root.h < 1)
            root.h = 1;
        w->compute_layout(w->root, root, rects);
    }
    for (i = 0; i < MAX_PANES; i++) {
        if (!w->panes[i].used)
            continue;
        int iw = rects[i].w - 2;
        int ih = rects[i].h - 2;
        if (iw < 1)
            iw = 1;
        if (ih < 1)
            ih = 1;
        w->panes[i].resize(iw, ih);
    }
}

/* ------------------------------------------------------------------ */
/* Frame composition                                                   */
/* ------------------------------------------------------------------ */

void SessionState::frame_ensure(int w, int h) {
    if (w < 1)
        w = 1;
    if (h < 1)
        h = 1;
    if (this->frame_w == w && this->frame_h == h && this->frame != (Cell *)0)
        return;
    if (this->frame != (Cell *)0)
        stdlib_release(this->frame);
    this->frame_w = w;
    this->frame_h = h;
    this->frame = (Cell *)stdlib_alloc((size_t)w * (size_t)h * sizeof(Cell));
    int i;
    for (i = 0; i < w * h; i++)
        this->frame[i].reset();
}

void SessionState::frame_blank() {
    int i;
    int total = this->frame_w * this->frame_h;
    for (i = 0; i < total; i++)
        this->frame[i].reset();
}

void SessionState::frame_put(int x, int y, uint32_t ch, int fg, int bg, uint8_t attrs) {
    if (x < 0 || y < 0 || x >= this->frame_w || y >= this->frame_h)
        return;
    Cell *c = &this->frame[y * this->frame_w + x];
    c->ch = ch;
    c->fg = fg;
    c->bg = bg;
    c->attrs = attrs;
}

/* Decode one UTF-8 code point, advancing *pi. Returns '?' on bad input. */
static uint32_t utf8_decode_at(const char *str, int *pi) {
    const unsigned char *s = (const unsigned char *)str;
    int i = *pi;
    unsigned char b = s[i];
    if (b < 0x80) {
        *pi = i + 1;
        return b;
    }
    if ((b & 0xE0) == 0xC0 && s[i + 1]) {
        *pi = i + 2;
        return ((uint32_t)(b & 0x1F) << 6) | (uint32_t)(s[i + 1] & 0x3F);
    }
    if ((b & 0xF0) == 0xE0 && s[i + 1] && s[i + 2]) {
        *pi = i + 3;
        return ((uint32_t)(b & 0x0F) << 12) | ((uint32_t)(s[i + 1] & 0x3F) << 6) |
               (uint32_t)(s[i + 2] & 0x3F);
    }
    if ((b & 0xF8) == 0xF0 && s[i + 1] && s[i + 2] && s[i + 3]) {
        *pi = i + 4;
        return ((uint32_t)(b & 0x07) << 18) | ((uint32_t)(s[i + 1] & 0x3F) << 12) |
               ((uint32_t)(s[i + 2] & 0x3F) << 6) | (uint32_t)(s[i + 3] & 0x3F);
    }
    *pi = i + 1;
    return (uint32_t)'?';
}

void SessionState::frame_text(int x, int y, int maxw, const char *text, int fg, int bg, uint8_t attrs) {
    int i = 0;
    int col = 0;
    int len = (int)strlen(text);
    while (i < len && col < maxw) {
        uint32_t cp = utf8_decode_at(text, &i);
        this->frame_put(x + col, y, cp, fg, bg, attrs);
        col++;
    }
}

int Pane::total_lines(void) {
    return this->hist_count + this->height;
}

int Pane::line_global(int copy_off, int copy_cy) {
    return this->hist_count - copy_off + copy_cy;
}

void SessionState::copy_clamp(Pane *p) {
    int h = p->height;
    if (this->copy_off > p->hist_count)
        this->copy_off = p->hist_count;
    if (this->copy_off < 0)
        this->copy_off = 0;
    if (this->copy_cy < 0)
        this->copy_cy = 0;
    if (this->copy_cy > h - 1)
        this->copy_cy = h - 1;
    if (this->copy_off == 0 && this->copy_cy > p->hist_count + h - 1 - p->hist_count)
        this->copy_cy = h - 1;
}

/* Fetch the text of global line G of a pane (copy mode / capture). */
void Pane::line_global_text(int g, char *out, int outsz) {
    if (outsz <= 0)
        return;
    out[0] = '\0';
    if (g < 0 || g >= this->total_lines())
        return;
    if (g < this->hist_count) {
        const char *line = this->hist_line(g);
        strncpy(out, line, (size_t)outsz - 1);
        out[outsz - 1] = '\0';
    } else {
        this->row_text(g - this->hist_count, out, outsz);
    }
}

void SessionState::copy_start() {
    Pane *p = this->active_pane();
    if (p == (Pane *)0)
        return;
    this->copy_mode = 1;
    this->copy_off = 0;
    this->copy_cy = 0;
    this->search_on = 0;
    this->search_g = -1;
    this->dirty = 1;
}

void SessionState::copy_move(int dy) {
    Pane *p = this->active_pane();
    if (p == (Pane *)0)
        return;
    if (dy > 0) {
        int i;
        for (i = 0; i < dy; i++) {
            if (this->copy_cy < p->height - 1) {
                this->copy_cy++;
            } else if (this->copy_off > 0) {
                this->copy_off--;
            }
        }
    } else if (dy < 0) {
        int i;
        for (i = 0; i < -dy; i++) {
            if (this->copy_cy > 0) {
                this->copy_cy--;
            } else if (this->copy_off < p->hist_count) {
                this->copy_off++;
            }
        }
    }
    this->dirty = 1;
}

static int str_contains_ci(const char *hay, const char *needle) {
    size_t nl = strlen(needle);
    size_t hl = strlen(hay);
    size_t i;
    if (nl == 0)
        return 1;
    if (nl > hl)
        return 0;
    for (i = 0; i + nl <= hl; i++) {
        size_t k;
        int ok = 1;
        for (k = 0; k < nl; k++) {
            int a = tolower((unsigned char)hay[i + k]);
            int b = tolower((unsigned char)needle[k]);
            if (a != b) {
                ok = 0;
                break;
            }
        }
        if (ok)
            return 1;
    }
    return 0;
}

/* Search history + screen for `needle`, starting at G_from and walking in dir
 * (-1 = older, +1 = newer). Returns the global line index or -1. */
int Pane::search(const char *needle, int from, int dir) {
    int total = this->total_lines();
    char buf[MAX_LINE_CHARS + 64];
    int g = from;
    while (g >= 0 && g < total) {
        this->line_global_text(g, buf, sizeof buf);
        if (str_contains_ci(buf, needle))
            return g;
        g += dir;
    }
    return -1;
}

void SessionState::copy_search_commit() {
    Pane *p = this->active_pane();
    if (p == (Pane *)0)
        return;
    strncpy(this->search, this->prompt, SEARCH_MAX - 1);
    this->search[SEARCH_MAX - 1] = '\0';
    this->search_on = this->search[0] != '\0';
    if (!this->search_on) {
        snprintf(this->msg, sizeof this->msg, "empty search");
        this->msg_until = ct_now_ms() + 1500;
        return;
    }
    int from = p->line_global(this->copy_off, this->copy_cy) - 1;
    int hit = p->search(this->search, from, -1);
    if (hit < 0) {
        /* wrap around from the newest line */
        hit = p->search(this->search, p->total_lines() - 1, -1);
        this->search_dir = -1;
    }
    if (hit < 0) {
        snprintf(this->msg, sizeof this->msg, "pattern not found: %s", this->search);
        this->msg_until = ct_now_ms() + 2000;
    } else {
        this->search_g = hit;
        this->copy_off = 0;
        this->copy_cy = 0;
        if (hit < p->hist_count) {
            this->copy_off = p->hist_count - hit;
        } else {
            this->copy_cy = hit - p->hist_count;
        }
        this->copy_clamp(p);
        snprintf(this->msg, sizeof this->msg, "match: line %d", hit + 1);
        this->msg_until = ct_now_ms() + 2000;
    }
    this->dirty = 1;
}

void SessionState::copy_search_next(int dir) {
    Pane *p = this->active_pane();
    if (p == (Pane *)0 || !this->search_on || this->search[0] == '\0') {
        snprintf(this->msg, sizeof this->msg, "no active search");
        this->msg_until = ct_now_ms() + 1500;
        return;
    }
    int from = p->line_global(this->copy_off, this->copy_cy) + dir;
    int hit = p->search(this->search, from, dir);
    if (hit < 0)
        hit = p->search(this->search, dir < 0 ? p->total_lines() - 1 : 0, dir);
    if (hit < 0) {
        snprintf(this->msg, sizeof this->msg, "pattern not found: %s", this->search);
        this->msg_until = ct_now_ms() + 2000;
    } else {
        this->search_g = hit;
        this->copy_off = 0;
        this->copy_cy = 0;
        if (hit < p->hist_count) {
            this->copy_off = p->hist_count - hit;
        } else {
            this->copy_cy = hit - p->hist_count;
        }
        this->copy_clamp(p);
        snprintf(this->msg, sizeof this->msg, "match: line %d", hit + 1);
        this->msg_until = ct_now_ms() + 2000;
    }
    this->dirty = 1;
}

void SessionState::copy_yank() {
    Pane *p = this->active_pane();
    if (p == (Pane *)0)
        return;
    char buf[MAX_LINE_CHARS + 64];
    int g = p->line_global(this->copy_off, this->copy_cy);
    p->line_global_text(g, buf, sizeof buf);
    OutBuf b64 = OutBuf();
    b64.init();
    base64_encode((const unsigned char *)buf, strlen(buf), &b64);
    if (this->client_fd >= 0) {
        OutBuf osc = OutBuf();
        osc.init();
        osc.puts("\x1b]52;c;");
        osc.puts(b64.cstr());
        osc.puts("\x07");
        write_all(this->client_fd, osc.cstr(), osc.size());
        osc.release();
    }
    snprintf(this->msg, sizeof this->msg, "copied %d bytes (OSC 52)", (int)strlen(buf));
    this->msg_until = ct_now_ms() + 2000;
    b64.release();
    this->dirty = 1;
}

/* ------------------------------------------------------------------ */
/* Rendering: composited frame -> ANSI or plain text                   */
/* ------------------------------------------------------------------ */

#define CP_BOX_H 0x2500u
#define CP_BOX_V 0x2502u
#define CP_BOX_TL 0x250Cu
#define CP_BOX_TR 0x2510u
#define CP_BOX_BL 0x2514u
#define CP_BOX_BR 0x2518u

void SessionState::draw_box(Rect r, int active) {
    int fg = active ? 6 : 8;
    uint8_t attrs = active ? ATTR_BOLD : ATTR_DIM;
    int x, y;
    if (r.w < 3 || r.h < 3)
        return;
    for (x = r.x + 1; x < r.x + r.w - 1; x++) {
        this->frame_put(x, r.y, CP_BOX_H, fg, COL_DEFAULT, attrs);
        this->frame_put(x, r.y + r.h - 1, CP_BOX_H, fg, COL_DEFAULT, attrs);
    }
    for (y = r.y + 1; y < r.y + r.h - 1; y++) {
        this->frame_put(r.x, y, CP_BOX_V, fg, COL_DEFAULT, attrs);
        this->frame_put(r.x + r.w - 1, y, CP_BOX_V, fg, COL_DEFAULT, attrs);
    }
    this->frame_put(r.x, r.y, CP_BOX_TL, fg, COL_DEFAULT, attrs);
    this->frame_put(r.x + r.w - 1, r.y, CP_BOX_TR, fg, COL_DEFAULT, attrs);
    this->frame_put(r.x, r.y + r.h - 1, CP_BOX_BL, fg, COL_DEFAULT, attrs);
    this->frame_put(r.x + r.w - 1, r.y + r.h - 1, CP_BOX_BR, fg, COL_DEFAULT, attrs);
}

void SessionState::render_pane_into(Window *w, int pane_idx, Rect r, int active, int *cur_x, int *cur_y, int *show_cursor) {
    Pane *p = &w->panes[pane_idx];
    int iw = r.w - 2;
    int ih = r.h - 2;
    int x, y;
    if (iw < 1 || ih < 1) {
        /* tiny rect: draw content without a border */
        iw = r.w;
        ih = r.h;
    } else {
        this->draw_box(r, active);
        char label[32];
        snprintf(label, sizeof label, " %d ", pane_idx);
        int lx = r.x + 2;
        int li = 0;
        while (label[li] != '\0' && lx + li < r.x + r.w - 2) {
            this->frame_put(lx + li, r.y, (uint32_t)(unsigned char)label[li], active ? 6 : 8, COL_DEFAULT, active ? ATTR_BOLD : ATTR_DIM);
            li++;
        }
    }
    int ix = iw == r.w ? r.x : r.x + 1;
    int iy = ih == r.h ? r.y : r.y + 1;
    int copy_here = active && this->copy_mode;
    if (copy_here) {
        int sel_g = p->line_global(this->copy_off, this->copy_cy);
        for (y = 0; y < ih; y++) {
            int g = p->hist_count - this->copy_off + y;
            char line[MAX_LINE_CHARS + 64];
            p->line_global_text(g, line, sizeof line);
            int len = (int)strlen(line);
            int ci = 0;
            int col = 0;
            while (ci < len && col < iw) {
                uint32_t cp = utf8_decode_at(line, &ci);
                uint8_t attrs = 0;
                if (g == sel_g)
                    attrs = ATTR_REVERSE;
                if (this->search_on && g == this->search_g)
                    attrs |= ATTR_BOLD;
                this->frame_put(ix + col, iy + y, cp, COL_DEFAULT, COL_DEFAULT, attrs);
                col++;
            }
            if (g == sel_g) {
                while (col < iw) {
                    this->frame_put(ix + col, iy + y, (uint32_t)' ', COL_DEFAULT, COL_DEFAULT, ATTR_REVERSE);
                    col++;
                }
            }
        }
        return;
    }
    for (y = 0; y < ih; y++) {
        for (x = 0; x < iw; x++) {
            if (y >= p->height || x >= p->width)
                continue;
            Cell c = p->cells[y * p->width + x];
            this->frame_put(ix + x, iy + y, c.ch != 0u ? c.ch : (uint32_t)' ', c.fg, c.bg, c.attrs);
        }
    }
    if (active) {
        int cx = ix + p->cur_x;
        int cy = iy + p->cur_y;
        if (cx >= ix && cx < ix + iw && cy >= iy && cy < iy + ih) {
            *cur_x = cx;
            *cur_y = cy;
            *show_cursor = 1;
        }
    }
}

static const char *hlp_keys[] = {
    "\"  split pane top / bottom",
    "%  split pane left / right",
    "c  create a new window",
    "n / p  next / previous window",
    "0-9  select window by index",
    ",  rename window",
    "$  rename session",
    "&  kill window",
    "x  kill pane",
    "o  cycle panes,  h j k l / arrows  select pane",
    "z  zoom (toggle) the active pane",
    "d  detach from the session",
    "[  copy mode (scrollback, / search, n/N, y yank)",
    "r  force redraw",
    "?  toggle this help",
    "C-b C-b  send a literal prefix key to the pane",
    (const char *)0
};

void SessionState::render_help_overlay() {
    int w = this->frame_w;
    int h = this->frame_h;
    int bw = 64;
    if (bw > w - 4)
        bw = w - 4;
    int bh = 20;
    if (bh > h - 3)
        bh = h - 3;
    if (bw < 20 || bh < 6)
        return;
    int bx = (w - bw) / 2;
    int by = (h - 1 - bh) / 2;
    for (int y = by; y < by + bh; y++)
        for (int x = bx; x < bx + bw; x++)
            this->frame_put(x, y, (uint32_t)' ', COL_DEFAULT, COL_DEFAULT, 0);
    Rect r;
    r.x = bx;
    r.y = by;
    r.w = bw;
    r.h = bh;
    this->draw_box(r, 1);
    this->frame_text(bx + 2, by, bw - 4, " ctmux key bindings (prefix C-b) ", 6, COL_DEFAULT, ATTR_BOLD);
    int y = by + 2;
    int i;
    for (i = 0; hlp_keys[i] != (const char *)0 && y < by + bh - 1; i++) {
        this->frame_text(bx + 3, y, bw - 4, hlp_keys[i], COL_DEFAULT, COL_DEFAULT, 0);
        y++;
    }
}

static const char *prompt_label(int kind) {
    if (kind == PROMPT_RENAME_WINDOW)
        return "rename window: ";
    if (kind == PROMPT_RENAME_SESSION)
        return "rename session: ";
    if (kind == PROMPT_SEARCH)
        return "search (older) /: ";
    return "";
}

void SessionState::render_status_bar() {
    int w = this->frame_w;
    int y = this->frame_h - 1;
    int x;
    for (x = 0; x < w; x++)
        this->frame_put(x, y, (uint32_t)' ', COL_DEFAULT, COL_DEFAULT, ATTR_REVERSE);
    char left[512];
    left[0] = '\0';
    uint32_t now = ct_now_ms();
    int have_msg = this->msg[0] != '\0' && (int32_t)(this->msg_until - now) > 0;
    if (this->prompt_kind != PROMPT_NONE) {
        snprintf(left, sizeof left, " [ctmux] %s%s_", prompt_label(this->prompt_kind), this->prompt);
    } else if (have_msg) {
        if (this->copy_mode)
            snprintf(left, sizeof left, " [ctmux] [COPY] %s", this->msg);
        else
            snprintf(left, sizeof left, " [ctmux] %s", this->msg);
    } else {
        int off = snprintf(left, sizeof left, " [ctmux] \"%s\" ", this->name);
        int i;
        for (i = 0; i < MAX_WINDOWS && off < (int)sizeof(left) - 40; i++) {
            if (!this->windows[i].used)
                continue;
            off += snprintf(left + off, sizeof(left) - (size_t)off, "%d:%s%s ", i,
                            this->windows[i].name, i == this->cur ? "*" : "");
        }
        if (this->prefix) {
            snprintf(left + off, sizeof(left) - (size_t)off, "PREFIX");
        } else if (this->copy_mode) {
            Pane *p = this->active_pane();
            int g = p != (Pane *)0 ? p->line_global(this->copy_off, this->copy_cy) + 1 : 0;
            int t = p != (Pane *)0 ? p->total_lines() : 0;
            snprintf(left + off, sizeof(left) - (size_t)off, "[COPY] line %d/%d", g, t);
        }
    }
    time_t tnow = time((time_t *)0);
    struct tm *tmv = localtime(&tnow);
    char right[32];
    if (tmv != (struct tm *)0)
        snprintf(right, sizeof right, " %02d:%02d ", tmv->tm_hour, tmv->tm_min);
    else
        snprintf(right, sizeof right, " --:-- ");
    this->frame_text(0, y, w, left, COL_DEFAULT, COL_DEFAULT, ATTR_REVERSE);
    int rlen = (int)strlen(right);
    this->frame_text(w - rlen, y, rlen, right, COL_DEFAULT, COL_DEFAULT, ATTR_REVERSE);
}

/* Compose the whole client frame. Returns 1 if the cursor should be shown. */
int SessionState::composite(int w, int h, int *out_cx, int *out_cy) {
    this->frame_ensure(w, h);
    this->frame_blank();
    int show_cursor = 0;
    int cx = 0;
    int cy = 0;
    Window *wnd = this->cur_window();
    int area_h = h - 1;
    if (area_h < 1)
        area_h = 1;
    if (wnd != (Window *)0 && wnd->root >= 0) {
        Rect rects[MAX_PANES];
        int i;
        for (i = 0; i < MAX_PANES; i++) {
            rects[i].x = 0;
            rects[i].y = 0;
            rects[i].w = 0;
            rects[i].h = 0;
        }
        Pane *act = wnd->active_pane();
        if (wnd->zoomed && act != (Pane *)0 && wnd->active >= 0) {
            rects[wnd->active].x = 0;
            rects[wnd->active].y = 0;
            rects[wnd->active].w = w;
            rects[wnd->active].h = area_h;
        } else {
            Rect root;
            root.x = 0;
            root.y = 0;
            root.w = w;
            root.h = area_h;
            wnd->compute_layout(wnd->root, root, rects);
        }
        for (i = 0; i < MAX_PANES; i++) {
            if (!wnd->panes[i].used)
                continue;
            if (rects[i].w <= 0 || rects[i].h <= 0)
                continue;
            this->render_pane_into(wnd, i, rects[i], i == wnd->active, &cx, &cy, &show_cursor);
        }
    } else {
        this->frame_text(1, 0, w - 2, "ctmux: no windows", COL_DEFAULT, COL_DEFAULT, 0);
    }
    this->render_status_bar();
    if (this->help)
        this->render_help_overlay();
    if (this->copy_mode || this->prompt_kind != PROMPT_NONE)
        show_cursor = 0;
    *out_cx = cx;
    *out_cy = cy;
    return show_cursor;
}

static void emit_style(OutBuf *o, int fg, int bg, uint8_t attrs) {
    o->puts("\x1b[0");
    if (attrs & ATTR_BOLD)
        o->puts(";1");
    if (attrs & ATTR_DIM)
        o->puts(";2");
    if (attrs & ATTR_ITALIC)
        o->puts(";3");
    if (attrs & ATTR_UNDERLINE)
        o->puts(";4");
    if (attrs & ATTR_REVERSE)
        o->puts(";7");
    if (fg >= 0) {
        if (fg < 8)
            o->printf(";%d", 30 + fg);
        else if (fg < 16)
            o->printf(";%d", 90 + fg - 8);
        else if (fg < 256)
            o->printf(";38;5;%d", fg);
        else
            o->printf(";38;2;%d;%d;%d", (fg >> 16) & 0xFF, (fg >> 8) & 0xFF, fg & 0xFF);
    }
    if (bg >= 0) {
        if (bg < 8)
            o->printf(";%d", 40 + bg);
        else if (bg < 16)
            o->printf(";%d", 100 + bg - 8);
        else if (bg < 256)
            o->printf(";48;5;%d", bg);
        else
            o->printf(";48;2;%d;%d;%d", (bg >> 16) & 0xFF, (bg >> 8) & 0xFF, bg & 0xFF);
    }
    o->putc('m');
}

void SessionState::emit_ansi(OutBuf *o, int cx, int cy, int show_cursor) {
    int x, y;
    o->puts("\x1b[?25l");
    for (y = 0; y < this->frame_h; y++) {
        o->printf("\x1b[%d;1H", y + 1);
        int last_fg = -2;
        int last_bg = -2;
        int last_attrs = 0xFF;
        for (x = 0; x < this->frame_w; x++) {
            Cell *c = &this->frame[y * this->frame_w + x];
            if (c->fg != last_fg || c->bg != last_bg || (int)c->attrs != last_attrs) {
                emit_style(o, c->fg, c->bg, c->attrs);
                last_fg = c->fg;
                last_bg = c->bg;
                last_attrs = c->attrs;
            }
            char enc[8];
            int n = utf8_encode(c->ch != 0u ? c->ch : (uint32_t)' ', enc);
            o->putn(enc, (size_t)n);
        }
        o->puts("\x1b[0m\x1b[K");
    }
    if (show_cursor) {
        if (cx < 0)
            cx = 0;
        if (cx >= this->frame_w)
            cx = this->frame_w - 1;
        if (cy < 0)
            cy = 0;
        if (cy >= this->frame_h)
            cy = this->frame_h - 1;
        o->printf("\x1b[%d;%dH\x1b[?25h", cy + 1, cx + 1);
    } else {
        o->puts("\x1b[?25l");
    }
}

void SessionState::emit_text(OutBuf *o) {
    int x, y;
    for (y = 0; y < this->frame_h; y++) {
        char line[MAX_LINE_CHARS * 4];
        int n = 0;
        for (x = 0; x < this->frame_w && n < (int)sizeof(line) - 8; x++) {
            Cell *c = &this->frame[y * this->frame_w + x];
            n += utf8_encode(c->ch != 0u ? c->ch : (uint32_t)' ', &line[n]);
        }
        while (n > 0 && line[n - 1] == ' ')
            n--;
        line[n] = '\0';
        o->puts(line);
        o->putc('\n');
    }
}

void SessionState::render_to_client() {
    if (this->client_fd < 0)
        return;
    int w = this->client_w > 0 ? this->client_w : this->cols;
    int h = this->client_h > 0 ? this->client_h : this->rows;
    int cx = 0;
    int cy = 0;
    int show = this->composite(w, h, &cx, &cy);
    OutBuf o = OutBuf();
    o.init();
    this->emit_ansi(&o, cx, cy, show);
    write_all(this->client_fd, o.cstr(), o.size());
    o.release();
}

/* ------------------------------------------------------------------ */
/* Prompts, key bindings, input handling                               */
/* ------------------------------------------------------------------ */

void SessionState::set_msg(const char *text) {
    snprintf(this->msg, sizeof this->msg, "%s", text);
    this->msg_until = ct_now_ms() + 2000;
}

void SessionState::prompt_begin(int kind) {
    this->prompt_kind = kind;
    this->prompt_len = 0;
    this->prompt[0] = '\0';
    this->dirty = 1;
}

void SessionState::prompt_cancel() {
    this->prompt_kind = PROMPT_NONE;
    this->dirty = 1;
}


/* Try to rename the session's socket file. Returns 0 on success. */

void SessionState::prompt_commit() {
    int kind = this->prompt_kind;
    this->prompt_kind = PROMPT_NONE;
    if (this->prompt_len == 0) {
        this->dirty = 1;
        return;
    }
    if (kind == PROMPT_RENAME_WINDOW) {
        Window *w = this->cur_window();
        if (w != (Window *)0) {
            strncpy(w->name, this->prompt, sizeof(w->name) - 1);
            w->name[sizeof(w->name) - 1] = '\0';
            snprintf(this->msg, sizeof this->msg, "window renamed to %s", w->name);
            this->msg_until = ct_now_ms() + 2000;
        }
    } else if (kind == PROMPT_RENAME_SESSION) {
if (this->rename_socket(this->prompt) == 0) {
            strncpy(this->name, this->prompt, sizeof(this->name) - 1);
            this->name[sizeof(this->name) - 1] = '\0';
            snprintf(this->msg, sizeof this->msg, "session renamed to %s", this->name);
            this->msg_until = ct_now_ms() + 2000;
        } else {
            snprintf(this->msg, sizeof this->msg, "rename failed: %s", strerror(errno));
            this->msg_until = ct_now_ms() + 2000;
        }
    } else if (kind == PROMPT_SEARCH) {
        this->copy_search_commit();
    }
    this->dirty = 1;
}

void Pane::write_input(const unsigned char *data, int len) {
    if (!this->alive || this->master < 0)
        return;
    int off = 0;
    while (off < len) {
        ssize_t n = write(this->master, data + off, (size_t)(len - off));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                ct_sleep_ms(1);
                continue;
            }
            return;
        }
        off += (int)n;
    }
}

#define DIR_LEFT 0
#define DIR_RIGHT 1
#define DIR_UP 2
#define DIR_DOWN 3

void SessionState::select_pane_dir(int dir) {
    Window *w = this->cur_window();
    Pane *act;
    Rect rects[MAX_PANES];
    int i;
    if (w == (Window *)0 || w->zoomed)
        return;
    act = w->active_pane();
    if (act == (Pane *)0)
        return;
    for (i = 0; i < MAX_PANES; i++) {
        rects[i].x = 0;
        rects[i].y = 0;
        rects[i].w = 0;
        rects[i].h = 0;
    }
    Rect root;
    root.x = 0;
    root.y = 0;
    root.w = this->cols > 0 ? this->cols : 80;
    root.h = (this->rows > 0 ? this->rows : 24) - 1;
    if (root.h < 1)
        root.h = 1;
    w->compute_layout(w->root, root, rects);
    Rect ar = rects[w->active];
    int acx = ar.x * 2 + ar.w;
    int acy = ar.y * 2 + ar.h;
    int best = -1;
    int best_d = 0;
    for (i = 0; i < MAX_PANES; i++) {
        if (!w->panes[i].used || i == w->active || rects[i].w <= 0)
            continue;
        int cx = rects[i].x * 2 + rects[i].w;
        int cy = rects[i].y * 2 + rects[i].h;
        int ok = 0;
        int d = 0;
        if (dir == DIR_LEFT && cx < acx) {
            ok = 1;
            d = acx - cx;
        } else if (dir == DIR_RIGHT && cx > acx) {
            ok = 1;
            d = cx - acx;
        } else if (dir == DIR_UP && cy < acy) {
            ok = 1;
            d = acy - cy;
        } else if (dir == DIR_DOWN && cy > acy) {
            ok = 1;
            d = cy - acy;
        }
        if (ok && (best < 0 || d < best_d)) {
            best = i;
            best_d = d;
        }
    }
    if (best >= 0) {
        w->active = best;
        this->dirty = 1;
    }
}

void SessionState::cycle_pane() {
    Window *w = this->cur_window();
    int i;
    if (w == (Window *)0)
        return;
    for (i = 1; i <= MAX_PANES; i++) {
        int idx = (w->active + i) % MAX_PANES;
        if (w->panes[idx].used) {
            w->active = idx;
            this->dirty = 1;
            return;
        }
    }
}

void SessionState::detach() {
    if (this->client_fd >= 0) {
        close(this->client_fd);
        this->client_fd = -1;
    }
    this->prefix = 0;
    this->copy_mode = 0;
    this->prompt_kind = PROMPT_NONE;
    this->help = 0;
    this->dirty = 0;
}

void SessionState::command_char(unsigned char b) {
    Window *w = this->cur_window();
    switch (b) {
    case '%':
        this->split(SPLIT_V);
        break;
    case '"':
        this->split(SPLIT_H);
        break;
    case 'c':
        this->new_window();
        this->apply_layout();
        break;
    case 'n':
        this->cycle_window(1);
        this->apply_layout();
        break;
    case 'p':
        this->cycle_window(-1);
        this->apply_layout();
        break;
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case '8':
    case '9':
        this->select_window((int)(b - '0'));
        this->apply_layout();
        break;
    case ',':
        if (w != (Window *)0)
            this->prompt_begin(PROMPT_RENAME_WINDOW);
        break;
    case '$':
        this->prompt_begin(PROMPT_RENAME_SESSION);
        break;
    case '&':
        if (w != (Window *)0) {
            this->destroy_window(this->cur);
            this->window_gone();
        }
        break;
    case 'x': {
        Pane *p = this->active_pane();
        if (p != (Pane *)0) {
            Pane *act = p;
            int idx = w != (Window *)0 ? w->active : 0;
            (void)act;
            int r = this->kill_pane(idx);
            if (r == 1)
                this->window_gone();
        }
        break;
    }
    case 'd':
        this->detach();
        break;
    case '[':
        this->copy_start();
        break;
    case 'o':
        this->cycle_pane();
        break;
    case 'h':
        this->select_pane_dir(DIR_LEFT);
        break;
    case 'j':
        this->select_pane_dir(DIR_DOWN);
        break;
    case 'k':
        this->select_pane_dir(DIR_UP);
        break;
    case 'l':
        this->select_pane_dir(DIR_RIGHT);
        break;
    case 'z':
        if (w != (Window *)0) {
            w->zoomed = !w->zoomed;
            this->dirty = 1;
        }
        break;
    case '?':
        this->help = !this->help;
        this->dirty = 1;
        break;
    case 'r':
        this->dirty = 1;
        break;
    case 0x1b:
        break;
    default:
        snprintf(this->msg, sizeof this->msg, "unknown key: %c (press prefix ? for help)", b);
        this->msg_until = ct_now_ms() + 2000;
        this->dirty = 1;
        break;
    }
}

static unsigned char session_prefix_char(void) {
    const char *env = getenv("CTMUX_PREFIX");
    if (env != (const char *)0 && env[0] != '\0') {
        if ((env[0] == 'C' || env[0] == 'c') && env[1] == '-') {
            char c = env[2];
            if (c >= 'a' && c <= 'z')
                return (unsigned char)(c - 'a' + 1);
            if (c >= 'A' && c <= 'Z')
                return (unsigned char)(c - 'A' + 1);
        }
        return (unsigned char)env[0];
    }
    return (unsigned char)PREFIX_DEFAULT;
}

void SessionState::handle_prefix_arrow(unsigned char letter) {
    if (letter == 'A')
        this->select_pane_dir(DIR_UP);
    else if (letter == 'B')
        this->select_pane_dir(DIR_DOWN);
    else if (letter == 'C')
        this->select_pane_dir(DIR_RIGHT);
    else if (letter == 'D')
        this->select_pane_dir(DIR_LEFT);
}

void SessionState::set_size(int w, int h) {
    if (w < 10)
        w = 10;
    if (h < 3)
        h = 3;
    if (w > 500)
        w = 500;
    if (h > 300)
        h = 300;
    this->client_w = w;
    this->client_h = h;
    this->cols = w;
    this->rows = h;
    this->apply_layout();
    this->dirty = 1;
}

void SessionState::handle_ctl(const char *ctl) {
    int w = 0;
    int h = 0;
    if (strncmp(ctl, "RESIZE ", 7) == 0 && sscanf(ctl + 7, "%d %d", &w, &h) == 2) {
        this->set_size(w, h);
    }
}

void SessionState::handle_input(const unsigned char *buf, int n) {
    unsigned char prefix = session_prefix_char();
    int i;
    for (i = 0; i < n; i++) {
        unsigned char b = buf[i];

        if (this->in_ctl) {
            if (b == '\n') {
                this->ctl[this->ctl_len] = '\0';
                this->handle_ctl(this->ctl);
                this->in_ctl = 0;
                this->ctl_len = 0;
            } else if (this->ctl_len < (int)sizeof(this->ctl) - 1) {
                this->ctl[this->ctl_len++] = (char)b;
            }
            continue;
        }
        if (b == 0 && this->prompt_kind == PROMPT_NONE && !this->copy_mode) {
            this->in_ctl = 1;
            this->ctl_len = 0;
            continue;
        }

        if (this->prompt_kind != PROMPT_NONE) {
            if (b == '\r' || b == '\n') {
                this->prompt_commit();
            } else if (b == 0x1b) {
                this->prompt_cancel();
            } else if (b == 0x7f || b == 0x08) {
                if (this->prompt_len > 0) {
                    this->prompt_len--;
                    this->prompt[this->prompt_len] = '\0';
                }
                this->dirty = 1;
            } else if (b >= 0x20 && b < 0x7f && this->prompt_len < PROMPT_MAX - 1) {
                this->prompt[this->prompt_len++] = (char)b;
                this->prompt[this->prompt_len] = '\0';
                this->dirty = 1;
            }
            continue;
        }

        if (this->help) {
            if (b == prefix) {
                this->prefix = 1;
                this->help = 0;
            } else {
                this->help = 0;
            }
            this->dirty = 1;
            continue;
        }

        if (this->prefix) {
            if (b == 0x1b) {
                this->prefix = 0;
                this->prefix_esc = 1;
            } else if (b == prefix) {
                /* prefix twice sends the literal prefix key */
                this->prefix = 0;
                Pane *p = this->active_pane();
                unsigned char lit = prefix;
                p->write_input(&lit, 1);
            } else {
                this->prefix = 0;
                this->command_char(b);
            }
            continue;
        }
        if (this->prefix_esc) {
            if (this->prefix_esc == 1 && b == '[') {
                this->prefix_esc = 2;
            } else if (this->prefix_esc == 1 && b == 'O') {
                this->prefix_esc = 3;
            } else if (this->prefix_esc >= 2) {
                this->prefix_esc = 0;
                this->handle_prefix_arrow(b);
            } else {
                this->prefix_esc = 0;
            }
            continue;
        }

        if (this->copy_mode) {
            Pane *p = this->active_pane();
            if (p == (Pane *)0) {
                this->copy_mode = 0;
                continue;
            }
            if (this->copy_esc > 0) {
                if (this->copy_esc == 1) {
                    if (b == '[') {
                        this->copy_esc = 2;
                    } else if (b == 'O') {
                        this->copy_esc = 3;
                    } else {
                        this->copy_esc = 0;
                    }
                    continue;
                }
                if (this->copy_esc == 2) {
                    if (b >= '0' && b <= '9') {
                        this->copy_param = (int)(b - '0');
                        this->copy_esc = 4;
                    } else {
                        this->copy_esc = 0;
                        if (b == 'A')
                            this->copy_move(-1);
                        else if (b == 'B')
                            this->copy_move(1);
                        else if (b == 'H')
                            this->copy_move(-10000);
                        else if (b == 'F')
                            this->copy_move(10000);
                        else if (b == 'C' || b == 'D') {
                            this->copy_mode = 0;
                            this->dirty = 1;
                        }
                    }
                    continue;
                }
                if (this->copy_esc == 4) {
                    if (b == '~') {
                        int param = this->copy_param;
                        if (param == 5)
                            this->copy_move(-(p->height > 2 ? p->height - 2 : 1));
                        else if (param == 6)
                            this->copy_move(p->height > 2 ? p->height - 2 : 1);
                        else if (param == 1 || param == 7)
                            this->copy_move(-10000);
                        else if (param == 4 || param == 8)
                            this->copy_move(10000);
                    }
                    this->copy_esc = 0;
                    continue;
                }
                this->copy_esc = 0;
                continue;
            }
            if (b == 0x1b) {
                this->copy_esc = 1;
                continue;
            }
            if (b == 'q' || b == 'Q') {
                this->copy_mode = 0;
                this->dirty = 1;
            } else if (b == 'j') {
                this->copy_move(1);
            } else if (b == 'k') {
                this->copy_move(-1);
            } else if (b == 'g') {
                this->copy_off = p->hist_count;
                this->copy_cy = 0;
                this->dirty = 1;
            } else if (b == 'G') {
                this->copy_off = 0;
                this->copy_cy = 0;
                this->dirty = 1;
            } else if (b == '/') {
                this->prompt_begin(PROMPT_SEARCH);
            } else if (b == 'n') {
                this->copy_search_next(this->search_dir != 0 ? this->search_dir : -1);
            } else if (b == 'N') {
                this->copy_search_next(this->search_dir != 0 ? -this->search_dir : 1);
            } else if (b == 'y' || b == '\r' || b == '\n') {
                this->copy_yank();
            } else if (b == ' ') {
                this->copy_move(p->height > 2 ? p->height - 2 : 1);
            } else if (b == 'b') {
                this->copy_move(-(p->height > 2 ? p->height - 2 : 1));
            }
            continue;
        }

        if (b == prefix) {
            this->prefix = 1;
            this->dirty = 1;
            continue;
        }
        Pane *p = this->active_pane();
        p->write_input(&b, 1);
    }
}

/* ------------------------------------------------------------------ */
/* Runtime directory and sockets                                       */
/* ------------------------------------------------------------------ */

static void runtime_dir(char *out, size_t n) {
    const char *env = getenv("CTMUX_TMPDIR");
    if (env != (const char *)0 && env[0] != '\0') {
        snprintf(out, n, "%s", env);
        return;
    }
    snprintf(out, n, "/tmp/ctmux-%d", (int)getuid());
}

static int valid_session_name(const char *name) {
    size_t i;
    size_t len = strlen(name);
    if (len == 0 || len > 48)
        return 0;
    for (i = 0; i < len; i++) {
        char c = name[i];
        if (!(isalnum((unsigned char)c) || c == '-' || c == '_'))
            return 0;
    }
    return 1;
}

static void session_path(const char *name, char *out, size_t n) {
    char dir[512];
    runtime_dir(dir, sizeof dir);
    snprintf(out, n, "%s/%s.sock", dir, name);
}

static int ensure_runtime_dir(void) {
    char dir[512];
    runtime_dir(dir, sizeof dir);
    if (mkdir(dir, 0700) == 0 || errno == EEXIST)
        return 0;
    return -1;
}

static int connect_session(const char *name) {
    struct sockaddr_un sa;
    int fd;
    if (!valid_session_name(name))
        return -1;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    session_path(name, sa.sun_path, sizeof sa.sun_path);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int SessionState::rename_socket(const char *new_name) {
    char old_path[600];
    char new_path[600];
    if (!valid_session_name(new_name)) {
        errno = EINVAL;
        return -1;
    }
    if (strcmp(new_name, this->name) == 0)
        return 0;
    session_path(this->name, old_path, sizeof old_path);
    session_path(new_name, new_path, sizeof new_path);
    struct stat st;
    if (stat(new_path, &st) == 0) {
        errno = EEXIST;
        return -1;
    }
    if (rename(old_path, new_path) != 0)
        return -1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Server                                                              */
/* ------------------------------------------------------------------ */

void SessionState::build_info(OutBuf *o) {
    int i;
    int nwin = 0;
    int npane = 0;
    for (i = 0; i < MAX_WINDOWS; i++) {
        if (!this->windows[i].used)
            continue;
        nwin++;
        npane += this->windows[i].pane_count();
    }
    o->printf("session %s windows=%d panes=%d attached=%d size=%dx%d\n", this->name, nwin, npane,
              this->client_fd >= 0 ? 1 : 0, this->cols, this->rows);
    for (i = 0; i < MAX_WINDOWS; i++) {
        Window *w = &this->windows[i];
        if (!w->used)
            continue;
        o->printf("window %d %s name=%s panes=%d zoomed=%d\n", i, i == this->cur ? "active" : "-",
                  w->name, w->pane_count(), w->zoomed);
    }
    for (i = 0; i < MAX_WINDOWS; i++) {
        Window *w = &this->windows[i];
        if (!w->used)
            continue;
        int k;
        for (k = 0; k < MAX_PANES; k++) {
            Pane *p = &w->panes[k];
            if (!p->used)
                continue;
            o->printf("pane %d window=%d %s cols=%d rows=%d pid=%d alive=%d\n", k, i,
                      k == w->active ? "active" : "-", p->width, p->height, (int)p->pid, p->alive);
        }
    }
}

void SessionState::build_capture(int include_history, OutBuf *o) {
    Pane *p = this->active_pane();
    if (p == (Pane *)0)
        return;
    char line[MAX_LINE_CHARS + 64];
    if (include_history) {
        int total = p->total_lines();
        int g;
        for (g = 0; g < total; g++) {
            p->line_global_text(g, line, sizeof line);
            o->puts(line);
            o->putc('\n');
        }
    } else {
        int y;
        for (y = 0; y < p->height; y++) {
            p->row_text(y, line, sizeof line);
            o->puts(line);
            o->putc('\n');
        }
    }
}

void SessionState::purge_dead() {
    int changed = 0;
    int i;
    for (i = 0; i < MAX_WINDOWS; i++) {
        Window *w = &this->windows[i];
        int k;
        if (!w->used)
            continue;
        for (k = 0; k < MAX_PANES; k++) {
            if (w->panes[k].used && !w->panes[k].alive) {
                w->panes[k].release();
                w->layout_remove(k);
                changed = 1;
            }
        }
        if (w->pane_count() == 0) {
            this->destroy_window(i);
            changed = 1;
        } else if (!w->panes[w->active].used) {
            for (k = 0; k < MAX_PANES; k++) {
                if (w->panes[k].used) {
                    w->active = k;
                    break;
                }
            }
        }
    }
    if (changed) {
        Window *cw = this->cur_window();
        if (cw == (Window *)0) {
            this->window_gone();
        } else {
            this->apply_layout();
        }
        this->dirty = 1;
    }
}

void SessionState::read_pane(int wslot, int pslot) {
    Pane *p = &this->windows[wslot].panes[pslot];
    unsigned char buf[8192];
    int guard = 0;
    while (p->alive && guard < 64) {
        ssize_t n = read(p->master, buf, sizeof buf);
        if (n > 0) {
            p->feed(buf, (int)n);
            this->dirty = 1;
            guard++;
            if (n < (ssize_t)sizeof buf)
                break;
        } else if (n == 0) {
            p->mark_dead();
            this->dirty = 1;
            break;
        } else {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            p->mark_dead();
            this->dirty = 1;
            break;
        }
    }
}

/* Read a NUL-terminated request line from fd. Returns length or -1. */
static int read_line_fd(int fd, char *line, int max) {
    int len = 0;
    while (len < max - 1) {
        char c = 0;
        ssize_t n = read(fd, &c, 1);
        if (n <= 0)
            return -1;
        if (c == '\n')
            break;
        if (c == '\r')
            continue;
        line[len++] = c;
    }
    line[len] = '\0';
    return len;
}

void SessionState::handle_action(const char *action, char *resp, size_t respsz) {
    if (strcmp(action, "split-v") == 0) {
        if (this->split(SPLIT_V) < 0) {
            snprintf(resp, respsz, "ERR %s\n", this->msg[0] ? this->msg : "split failed");
            return;
        }
        this->apply_layout();
    } else if (strcmp(action, "split-h") == 0) {
        if (this->split(SPLIT_H) < 0) {
            snprintf(resp, respsz, "ERR %s\n", this->msg[0] ? this->msg : "split failed");
            return;
        }
        this->apply_layout();
    } else if (strcmp(action, "new-window") == 0) {
        if (this->new_window() < 0) {
            snprintf(resp, respsz, "ERR %s\n", this->msg[0] ? this->msg : "new window failed");
            return;
        }
        this->apply_layout();
    } else if (strcmp(action, "next-window") == 0) {
        this->cycle_window(1);
        this->apply_layout();
    } else if (strcmp(action, "prev-window") == 0) {
        this->cycle_window(-1);
        this->apply_layout();
    } else if (strncmp(action, "select-window ", 14) == 0) {
        this->select_window(atoi(action + 14));
        this->apply_layout();
    } else if (strcmp(action, "kill-pane") == 0) {
        Window *w = this->cur_window();
        if (w == (Window *)0) {
            snprintf(resp, respsz, "ERR no window\n");
            return;
        }
        int r = this->kill_pane(w->active);
        if (r == 1)
            this->window_gone();
        else
            this->apply_layout();
    } else if (strcmp(action, "kill-window") == 0) {
        Window *w = this->cur_window();
        if (w == (Window *)0) {
            snprintf(resp, respsz, "ERR no window\n");
            return;
        }
        this->destroy_window(this->cur);
        this->window_gone();
    } else if (strcmp(action, "next-pane") == 0) {
        this->cycle_pane();
    } else if (strcmp(action, "zoom") == 0) {
        Window *w = this->cur_window();
        if (w != (Window *)0)
            w->zoomed = !w->zoomed;
    } else if (strncmp(action, "rename-window ", 14) == 0) {
        Window *w = this->cur_window();
        if (w == (Window *)0) {
            snprintf(resp, respsz, "ERR no window\n");
            return;
        }
        strncpy(w->name, action + 14, sizeof(w->name) - 1);
        w->name[sizeof(w->name) - 1] = '\0';
    } else if (strncmp(action, "rename-session ", 15) == 0) {
        if (this->rename_socket(action + 15) != 0) {
            snprintf(resp, respsz, "ERR %s\n", strerror(errno));
            return;
        }
        strncpy(this->name, action + 15, sizeof(this->name) - 1);
        this->name[sizeof(this->name) - 1] = '\0';
    } else {
        snprintf(resp, respsz, "ERR unknown action\n");
        return;
    }
    snprintf(resp, respsz, "ok\n");
}

void SessionState::handle_connection(int fd) {
    char line[1024];
    struct timeval tv;
    tv.tv_sec = 3;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    int len = read_line_fd(fd, line, sizeof line);
    if (len < 0) {
        close(fd);
        return;
    }
    OutBuf resp = OutBuf();
    resp.init();
    if (strncmp(line, "ATTACH", 6) == 0) {
        int w = 80;
        int h = 24;
        if (sscanf(line, "ATTACH %d %d", &w, &h) != 2) {
            w = 80;
            h = 24;
        }
        if (w < 10)
            w = 10;
        if (h < 3)
            h = 3;
        if (this->client_fd >= 0) {
            resp.puts("ERR session already attached (detach it first)\n");
            write_all(fd, resp.cstr(), resp.size());
            resp.release();
            close(fd);
            return;
        }
        resp.puts("OK\n");
        write_all(fd, resp.cstr(), resp.size());
        resp.release();
        this->client_fd = fd;
        this->client_w = w;
        this->client_h = h;
        this->cols = w;
        this->rows = h;
        this->apply_layout();
        this->dirty = 1;
        this->render_to_client();
        return;
    } else if (strncmp(line, "KEYS ", 5) == 0) {
        int n = atoi(line + 5);
        if (n < 0)
            n = 0;
        if (n > 65536)
            n = 65536;
        char *data = (char *)stdlib_alloc((size_t)n + 1u);
        int got = 0;
        while (got < n) {
            ssize_t r = read(fd, data + got, (size_t)(n - got));
            if (r <= 0)
                break;
            got += (int)r;
        }
        data[got] = '\0';
        Pane *p = this->active_pane();
        p->write_input((unsigned char *)data, got);
        stdlib_release(data);
        resp.puts("ok\n");
        write_all(fd, resp.cstr(), resp.size());
        resp.release();
        close(fd);
        return;
    } else if (strncmp(line, "CAPTURE", 7) == 0) {
        int hist = strstr(line, " 1") != (char *)0;
        this->build_capture(hist, &resp);
    } else if (strncmp(line, "SCREEN", 6) == 0) {
        int w = this->cols > 0 ? this->cols : 80;
        int h = this->rows > 0 ? this->rows : 24;
        sscanf(line, "SCREEN %d %d", &w, &h);
        if (w < 10)
            w = 10;
        if (h < 3)
            h = 3;
        if (w > 400)
            w = 400;
        if (h > 200)
            h = 200;
        int cx = 0;
        int cy = 0;
        this->composite(w, h, &cx, &cy);
        this->emit_text(&resp);
    } else if (strncmp(line, "INFO", 4) == 0) {
        this->build_info(&resp);
    } else if (strncmp(line, "ACTION ", 7) == 0) {
        char respbuf[256];
        respbuf[0] = '\0';
        this->handle_action(line + 7, respbuf, sizeof respbuf);
        resp.puts(respbuf);
    } else if (strncmp(line, "KILL", 4) == 0) {
        resp.puts("ok\n");
        write_all(fd, resp.cstr(), resp.size());
        resp.release();
        close(fd);
        this->quit = 1;
        return;
    } else {
        resp.puts("ERR unknown request\n");
    }
    if (resp.size() > 0)
        write_all(fd, resp.cstr(), resp.size());
    resp.release();
    close(fd);
}

void SessionState::run_server() {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    while (!this->quit) {
        struct pollfd pfds[MAX_POLLFD];
        int kind[MAX_POLLFD];
        int wslot[MAX_POLLFD];
        int pslot[MAX_POLLFD];
        int nfds = 0;
        int i, k;
        pfds[nfds].fd = this->listen_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        kind[nfds] = 0;
        wslot[nfds] = -1;
        pslot[nfds] = -1;
        nfds++;
        int client_idx = -1;
        if (this->client_fd >= 0) {
            pfds[nfds].fd = this->client_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            kind[nfds] = 1;
            client_idx = nfds;
            wslot[nfds] = -1;
            pslot[nfds] = -1;
            nfds++;
        }
        for (i = 0; i < MAX_WINDOWS; i++) {
            Window *w = &this->windows[i];
            if (!w->used)
                continue;
            for (k = 0; k < MAX_PANES; k++) {
                if (w->panes[k].used && w->panes[k].master >= 0) {
                    pfds[nfds].fd = w->panes[k].master;
                    pfds[nfds].events = POLLIN;
                    pfds[nfds].revents = 0;
                    kind[nfds] = 2;
                    wslot[nfds] = i;
                    pslot[nfds] = k;
                    nfds++;
                }
            }
        }
        int r = poll(pfds, (nfds_t)nfds, 100);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (r > 0) {
            for (i = 0; i < nfds; i++) {
                if (pfds[i].revents == 0)
                    continue;
                if (kind[i] == 0) {
                    int c = accept(this->listen_fd, (struct sockaddr *)0, (socklen_t *)0);
                    if (c >= 0)
                        this->handle_connection(c);
                } else if (kind[i] == 1) {
                    unsigned char buf[4096];
                    ssize_t n = read(this->client_fd, buf, sizeof buf);
                    if (n <= 0) {
                        close(this->client_fd);
                        this->client_fd = -1;
                        this->prefix = 0;
                        this->copy_mode = 0;
                        this->dirty = 0;
                    } else {
                        this->handle_input(buf, (int)n);
                    }
                } else if (kind[i] == 2) {
                    if (wslot[i] >= 0 && this->windows[wslot[i]].used &&
                        this->windows[wslot[i]].panes[pslot[i]].used) {
                        this->read_pane(wslot[i], pslot[i]);
                    }
                }
            }
        }
        /* reap exited children */
        int status = 0;
        pid_t wp;
        while ((wp = waitpid(-1, &status, WNOHANG)) > 0) {
            for (i = 0; i < MAX_WINDOWS; i++) {
                if (!this->windows[i].used)
                    continue;
                for (k = 0; k < MAX_PANES; k++) {
                    if (this->windows[i].panes[k].used && this->windows[i].panes[k].pid == wp) {
                        this->windows[i].panes[k].mark_dead();
                        this->dirty = 1;
                    }
                }
            }
        }
        this->purge_dead();
        if (this->msg[0] != '\0' && (int32_t)(this->msg_until - ct_now_ms()) <= 0) {
            this->msg[0] = '\0';
            this->dirty = 1;
        }
        if (this->dirty && !this->quit) {
            this->dirty = 0;
            this->render_to_client();
        }
    }
}

static int server_main(const char *name, int cols, int rows) {
    SessionState *s = (SessionState *)stdlib_alloc(sizeof(SessionState));
    memset(s, 0, sizeof(*s));
    strncpy(s->name, name, sizeof(s->name) - 1);
    s->client_fd = -1;
    s->cols = cols > 9 ? cols : 80;
    s->rows = rows > 2 ? rows : 24;
    s->listen_fd = -1;
    s->cur = 0;
    if (ensure_runtime_dir() != 0) {
        stdlib_release(s);
        return 1;
    }
    struct sockaddr_un sa;
    char path[600];
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    session_path(name, path, sizeof path);
    strncpy(sa.sun_path, path, sizeof(sa.sun_path) - 1);
    /* if another listener already answers, refuse to start a duplicate */
    int probe = connect_session(name);
    if (probe >= 0) {
        close(probe);
        stdlib_release(s);
        return 1;
    }
    unlink(path);
    int lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (lfd < 0) {
        stdlib_release(s);
        return 1;
    }
    if (bind(lfd, (struct sockaddr *)&sa, sizeof sa) != 0) {
        close(lfd);
        stdlib_release(s);
        return 1;
    }
    if (listen(lfd, 16) != 0) {
        close(lfd);
        unlink(path);
        stdlib_release(s);
        return 1;
    }
    s->listen_fd = lfd;

    char wname[64];
    strncpy(wname, path_basename(session_shell()), sizeof(wname) - 1);
    wname[sizeof(wname) - 1] = '\0';
    if (s->create_window(0, wname) < 0) {
        close(lfd);
        unlink(path);
        stdlib_release(s);
        return 1;
    }
    s->cur = 0;
    s->apply_layout();
    s->run_server();

    /* cleanup */
    int i;
    for (i = 0; i < MAX_WINDOWS; i++) {
        if (s->windows[i].used)
            s->destroy_window(i);
    }
    if (s->client_fd >= 0)
        close(s->client_fd);
    if (s->listen_fd >= 0)
        close(s->listen_fd);
    if (s->frame != (Cell *)0)
        stdlib_release(s->frame);
    unlink(path);
    stdlib_release(s);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Client                                                              */
/* ------------------------------------------------------------------ */

static void self_exe(char *out, size_t n) {
#ifdef __APPLE__
    uint32_t sz = (uint32_t)n;
    if (_NSGetExecutablePath(out, &sz) == 0)
        return;
#else
    ssize_t r = readlink("/proc/self/exe", out, n - 1);
    if (r > 0) {
        out[r] = '\0';
        return;
    }
#endif
    snprintf(out, n, "ctmux");
}

static int start_server(const char *name, int cols, int rows) {
    char exe[1024];
    char cbuf[16];
    char rbuf[16];
    self_exe(exe, sizeof exe);
    snprintf(cbuf, sizeof cbuf, "%d", cols);
    snprintf(rbuf, sizeof rbuf, "%d", rows);
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, 0);
            dup2(devnull, 1);
            dup2(devnull, 2);
            if (devnull > 2)
                close(devnull);
        }
        execl(exe, "ctmux", "--server", name, cbuf, rbuf, (char *)0);
        _exit(127);
    }
    int i;
    for (i = 0; i < 400; i++) {
        int fd = connect_session(name);
        if (fd >= 0) {
            close(fd);
            return 0;
        }
        int st = 0;
        pid_t wp = waitpid(pid, &st, WNOHANG);
        if (wp == pid)
            return -1;
        ct_sleep_ms(10);
    }
    return -1;
}

static volatile sig_atomic_t g_winch = 0;

static void on_winch(int sig) {
    (void)sig;
    g_winch = 1;
}

class TermGuard {
    struct termios saved;
    int active;

    TermGuard() {
        this->active = 0;
        memset(&this->saved, 0, sizeof(this->saved));
    }

    void drop(void) {
        if (this->active) {
            tcsetattr(STDIN_FILENO, TCSAFLUSH, &this->saved);
            const char *bye = "\x1b[0m\x1b[?25h\x1b[?1049l";
            ssize_t ignored = write(STDOUT_FILENO, bye, strlen(bye));
            (void)ignored;
            this->active = 0;
        }
    }

    int enter(void) {
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
            return -1;
        if (tcgetattr(STDIN_FILENO, &this->saved) != 0)
            return -1;
        struct termios raw = this->saved;
        raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        raw.c_oflag &= (tcflag_t)~(OPOST);
        raw.c_cflag |= (CS8);
        raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0)
            return -1;
        const char *hi = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
        ssize_t ignored = write(STDOUT_FILENO, hi, strlen(hi));
        (void)ignored;
        this->active = 1;
        return 0;
    }
};

static void term_size(int *w, int *h) {
    *w = 80;
    *h = 24;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *w = ws.ws_col;
        *h = ws.ws_row;
    }
}

static int client_attach(const char *name) {
    int fd = connect_session(name);
    if (fd < 0) {
        fprintf(stderr, "ctmux: no session named %s\n", name);
        return 1;
    }
    int w = 80;
    int h = 24;
    term_size(&w, &h);
    char req[64];
    snprintf(req, sizeof req, "ATTACH %d %d\n", w, h);
    if (write_all(fd, req, strlen(req)) != 0) {
        close(fd);
        fprintf(stderr, "ctmux: cannot talk to session %s\n", name);
        return 1;
    }
    char line[256];
    int li = 0;
    while (li < 255) {
        char c = 0;
        ssize_t n = read(fd, &c, 1);
        if (n <= 0)
            break;
        if (c == '\n')
            break;
        line[li++] = c;
    }
    line[li] = '\0';
    if (strncmp(line, "OK", 2) != 0) {
        const char *msg = strncmp(line, "ERR ", 4) == 0 ? line + 4 : "attach failed";
        fprintf(stderr, "ctmux: %s\n", msg);
        close(fd);
        return 1;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_winch;
    sigaction(SIGWINCH, &sa, (struct sigaction *)0);
    TermGuard tg;
    if (tg.enter() != 0) {
        fprintf(stderr, "ctmux: attach needs a terminal (stdin/stdout)\n");
        close(fd);
        return 1;
    }
    int exit_code = 0;
    for (;;) {
        if (g_winch) {
            g_winch = 0;
            int nw = 80;
            int nh = 24;
            term_size(&nw, &nh);
            int rlen = snprintf(req + 1, sizeof req - 1, "RESIZE %d %d\n", nw, nh);
            req[0] = '\0';
            write_all(fd, req, (size_t)rlen + 1u);
        }
        struct pollfd pfds[2];
        pfds[0].fd = STDIN_FILENO;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        pfds[1].fd = fd;
        pfds[1].events = POLLIN;
        pfds[1].revents = 0;
        int r = poll(pfds, 2, 200);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pfds[0].revents & (POLLIN | POLLHUP)) {
            char b[4096];
            ssize_t n = read(STDIN_FILENO, b, sizeof b);
            if (n <= 0) {
                /* input closed: detach cleanly */
                break;
            }
            write_all(fd, b, (size_t)n);
        }
        if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            char b[65536];
            ssize_t n = read(fd, b, sizeof b);
            if (n <= 0)
                break;
            if (write_all(STDOUT_FILENO, b, (size_t)n) != 0) {
                exit_code = 0;
                break;
            }
        }
    }
    tg.drop();
    close(fd);
    printf("[detached (from session %s)]\n", name);
    (void)exit_code;
    return 0;
}

/* One-shot request: returns response text or -1 when the session is gone. */
static int request_session(const char *name, const char *req, size_t reqlen, OutBuf *resp) {
    int fd = connect_session(name);
    if (fd < 0)
        return -1;
    if (write_all(fd, req, reqlen) != 0) {
        close(fd);
        return -1;
    }
    char buf[8192];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n <= 0)
            break;
        resp->putn(buf, (size_t)n);
    }
    close(fd);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Clipboard helper: test and bench hooks                              */
/* ------------------------------------------------------------------ */

static Pane test_pane;
static void test_pane_make(int w, int h, int hist_limit) {
    test_pane.init(w, h);
    test_pane.hist_limit = hist_limit;
}

static void test_pane_feed(const char *s) {
    test_pane.feed((const unsigned char *)s, (int)strlen(s));
}

static void test_pane_done(void) {
    test_pane.release();
}

static int run_selftest(void) {
    int total = 0;
    int fails = 0;
#define CT_CHECK(cond, label)                                                                     \
    do {                                                                                          \
        total++;                                                                                  \
        if (cond) {                                                                               \
            printf("ok   %s\n", label);                                                           \
        } else {                                                                                  \
            printf("FAIL %s\n", label);                                                           \
            fails++;                                                                              \
        }                                                                                         \
    } while (0)

    char line[256];
    /* plain text + cursor */
    test_pane_make(20, 3, 100);
    test_pane_feed("hello");
    test_pane.row_text(0, line, sizeof line);
    CT_CHECK(strcmp(line, "hello") == 0, "screen: plain text write");
    CT_CHECK(test_pane.cur_x == 5 && test_pane.cur_y == 0, "screen: cursor advances");
    /* CR/LF */
    test_pane_feed("\r\nworld");
    test_pane.row_text(1, line, sizeof line);
    CT_CHECK(strcmp(line, "world") == 0, "screen: CR/LF moves to next line");
    /* SGR 16-color */
    test_pane_feed("\x1b[1;1H\x1b[31mR\x1b[0mN");
    Cell c0 = test_pane.cell_at(0, 0);
    Cell c1 = test_pane.cell_at(1, 0);
    CT_CHECK(c0.ch == 'R' && c0.fg == 1,
             "screen: SGR 31 sets red foreground");
    CT_CHECK(c1.ch == 'N' && c1.fg == COL_DEFAULT,
             "screen: SGR 0 resets color");
    /* 256-color + truecolor */
    test_pane_feed("\x1b[38;5;196mA\x1b[38;2;10;20;30mB");
    Cell c2 = test_pane.cell_at(2, 0);
    Cell c3 = test_pane.cell_at(3, 0);
    CT_CHECK(c2.fg == 196, "screen: SGR 38;5;N sets palette index");
    CT_CHECK(c3.fg == (0x1000000 | (10 << 16) | (20 << 8) | 30),
             "screen: SGR 38;2;r;g;b sets truecolor");
    /* cursor positioning + erase line */
    test_pane_feed("\x1b[2J\x1b[2;3Hxy\x1b[K");
    test_pane.row_text(1, line, sizeof line);
    CT_CHECK(strcmp(line, "  xy") == 0, "screen: CUP + erase-to-end-of-line");
    /* erase display */
    test_pane_feed("\x1b[2J");
    test_pane.row_text(1, line, sizeof line);
    CT_CHECK(strlen(line) == 0, "screen: erase display clears the screen");
    /* tab stops + wrap */
    test_pane_feed("\x1b[1;1H\ta");
    Cell c8 = test_pane.cell_at(8, 0);
    CT_CHECK(c8.ch == 'a', "screen: tab advances to column 8");
    test_pane_done();

    /* scrollback */
    test_pane_make(10, 3, 100);
    test_pane_feed("l0\r\nl1\r\nl2\r\nl3\r\nl4\r\nl5");
    CT_CHECK(test_pane.hist_count == 3, "scrollback: three lines pushed off a 3-row screen");
    CT_CHECK(strcmp(test_pane.hist_line(0), "l0") == 0, "scrollback: oldest line is l0");
    CT_CHECK(strcmp(test_pane.hist_line(2), "l2") == 0, "scrollback: newest history is l2");
    test_pane.row_text(2, line, sizeof line);
    CT_CHECK(strcmp(line, "l5") == 0, "scrollback: live screen has the last line");
    int hit = test_pane.search("nomatch", 0, 1);
    CT_CHECK(hit < 0, "scrollback: search returns -1 when nothing matches");
    hit = test_pane.search("L4", 0, 1);
    CT_CHECK(hit == test_pane.hist_count + 1, "scrollback: case-insensitive search finds l4");
    hit = test_pane.search("l1", 0, 1);
    CT_CHECK(hit == 1, "scrollback: search returns the global line index");
    /* ring eviction */
    test_pane_done();
    test_pane_make(10, 2, 20);
    char big[1024];
    big[0] = '\0';
    int i;
    for (i = 0; i < 40; i++) {
        snprintf(line, sizeof line, "L%02d\r\n", i);
        test_pane_feed(line);
    }
    CT_CHECK(test_pane.hist_count == 20, "scrollback: ring keeps the configured 20 lines");
    CT_CHECK(strcmp(test_pane.hist_line(0), "L19") == 0,
             "scrollback: ring evicts the oldest lines first");
    CT_CHECK(strcmp(test_pane.hist_line(19), "L38") == 0,
             "scrollback: ring ends with the newest line");
    /* resize keeps content */
    test_pane_done();
    test_pane_make(10, 3, 100);
    test_pane_feed("abcdef");
    test_pane.resize(6, 2);
    test_pane.row_text(0, line, sizeof line);
    CT_CHECK(strcmp(line, "abcdef") == 0 && test_pane.width == 6 && test_pane.height == 2,
             "screen: resize keeps existing content");
    test_pane_done();
    (void)big;

    /* layout */
    Window w;
    memset(&w, 0, sizeof(Window));
    for (i = 0; i < MAX_PANES; i++)
        w.panes[i].used = (i < 3);
    w.layout_reset();
    int n0 = w.layout_new_node();
    w.nodes[n0].leaf = 1;
    w.nodes[n0].pane = 0;
    w.root = n0;
    CT_CHECK(w.layout_split(0, 1, SPLIT_V) == 0, "layout: vertical split");
    CT_CHECK(w.layout_split(1, 2, SPLIT_H) == 0, "layout: horizontal split");
    Rect rects[MAX_PANES];
    for (i = 0; i < MAX_PANES; i++)
        rects[i].w = 0;
    Rect root;
    root.x = 0;
    root.y = 0;
    root.w = 80;
    root.h = 24;
    w.compute_layout(w.root, root, rects);
    CT_CHECK(rects[0].w == 40 && rects[0].h == 24, "layout: left pane takes half the width");
    CT_CHECK(rects[1].x == 40 && rects[1].w == 40 && rects[1].h == 12,
             "layout: right-top pane shares the right half");
    CT_CHECK(rects[2].x == 40 && rects[2].y == 12 && rects[2].h == 12,
             "layout: right-bottom pane stacks below");
    CT_CHECK(rects[0].w + (rects[1].w) == 80 && rects[1].h + rects[2].h == 24,
             "layout: panes tile the window without gaps");
    w.layout_remove(0);
    for (i = 0; i < MAX_PANES; i++)
        rects[i].w = 0;
    w.compute_layout(w.root, root, rects);
    CT_CHECK(rects[1].x == 0 && rects[1].w == 80 && rects[1].h == 12,
             "layout: removing a pane collapses its sibling to the full area");
    w.layout_remove(1);
    w.layout_remove(2);
    CT_CHECK(w.root < 0, "layout: removing every pane empties the tree");

    /* bindings / command dispatch */
    SessionState *ss = (SessionState *)stdlib_alloc(sizeof(SessionState));
    memset(ss, 0, sizeof(*ss));
    ss->client_fd = -1;
    ss->copy_mode = 0;
    ss->command_char('?');
    CT_CHECK(ss->help == 1, "keys: prefix ? toggles the help overlay");
    ss->command_char('?');
    CT_CHECK(ss->help == 0, "keys: prefix ? closes the help overlay");
    ss->command_char('r');
    CT_CHECK(ss->dirty == 1, "keys: prefix r marks the frame dirty");
    ss->command_char('q');
    CT_CHECK(strstr(ss->msg, "unknown key") != (char *)0, "keys: unbound prefix key shows a message");
    stdlib_release(ss);

    /* utf8 + base64 */
    char enc[8];
    int n = utf8_encode(0x00E9, enc);
    int pi = 0;
    CT_CHECK(n == 2 && utf8_decode_at(enc, &pi) == 0x00E9, "utf8: encode/decode round trip");
    n = utf8_encode(0x1F600, enc);
    pi = 0;
    CT_CHECK(n == 4 && utf8_decode_at(enc, &pi) == 0x1F600, "utf8: 4-byte emoji round trip");
    OutBuf b64 = OutBuf();
    b64.init();
    base64_encode((const unsigned char *)"hello", 5, &b64);
    CT_CHECK(strcmp(b64.cstr(), "aGVsbG8=") == 0, "base64: hello -> aGVsbG8=");
    b64.release();

#undef CT_CHECK
    printf("selftest: %d/%d passed\n", total - fails, total);
    return fails == 0 ? 0 : 1;
}

static void bench_fill(OutBuf *b, int ansi_heavy) {
    int i;
    for (i = 0; i < 200; i++) {
        if (ansi_heavy)
            b->puts("\x1b[32m0123456789abcdef\x1b[0m\x1b[1;34m[ctmux bench] line of terminal output\x1b[0m\r\n");
        else
            b->puts("the quick brown fox jumps over the lazy dog 0123456789 0123456789\r\n");
        b->puts("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\r\n");
    }
}

static int run_bench(void) {
    /* 1. emulator throughput */
    test_pane_make(120, 40, 2000);
    OutBuf blob = OutBuf();
    blob.init();
    bench_fill(&blob, 0);
    int iters = 20;
    uint32_t t0 = ct_now_ms();
    int i;
    for (i = 0; i < iters; i++)
        test_pane.feed((const unsigned char *)blob.cstr(), (int)blob.size());
    uint32_t dt = ct_now_ms() - t0;
    if (dt == 0)
        dt = 1;
    double mbytes = (double)blob.size() * (double)iters / (1024.0 * 1024.0);
    printf("bench emulator_plain_mb_s %.2f\n", mbytes / ((double)dt / 1000.0));
    test_pane_done();

    test_pane_make(120, 40, 2000);
    blob.init();
    bench_fill(&blob, 1);
    t0 = ct_now_ms();
    for (i = 0; i < iters; i++)
        test_pane.feed((const unsigned char *)blob.cstr(), (int)blob.size());
    dt = ct_now_ms() - t0;
    if (dt == 0)
        dt = 1;
    mbytes = (double)blob.size() * (double)iters / (1024.0 * 1024.0);
    printf("bench emulator_ansi_mb_s %.2f\n", mbytes / ((double)dt / 1000.0));
    blob.release();
    test_pane_done();

    /* 2. composite + ANSI emit frame rate at two geometries */
    int sizes[2][2] = {{80, 24}, {160, 48}};
    for (i = 0; i < 2; i++) {
        int w = sizes[i][0];
        int h = sizes[i][1];
        SessionState *s = (SessionState *)stdlib_alloc(sizeof(SessionState));
        memset(s, 0, sizeof(*s));
        s->client_fd = -1;
        s->cols = w;
        s->rows = h;
        strcpy(s->name, "bench");
        s->windows[0].used = 1;
        strcpy(s->windows[0].name, "sh");
        s->windows[0].layout_reset();
        s->windows[0].panes[0].init(w - 2, h - 3);
        s->windows[0].panes[1].init((w - 2) / 2, h - 3);
        s->windows[0].panes[0].used = 1;
        s->windows[0].panes[1].used = 1;
        int n0 = s->windows[0].layout_new_node();
        s->windows[0].nodes[n0].leaf = 1;
        s->windows[0].nodes[n0].pane = 0;
        s->windows[0].root = n0;
        s->windows[0].layout_split(0, 1, SPLIT_V);
        s->windows[0].active = 0;
        char line[128];
        for (int k = 0; k < 30; k++) {
            snprintf(line, sizeof line, "\x1b[3%dmline %d of benchmark output\x1b[0m\r\n", k % 8, k);
            s->windows[0].panes[0].feed((const unsigned char *)line, (int)strlen(line));
            s->windows[0].panes[1].feed((const unsigned char *)line, (int)strlen(line));
        }
        int nframes = 200;
        size_t bytes = 0;
        OutBuf o = OutBuf();
        o.init();
        t0 = ct_now_ms();
        for (int k = 0; k < nframes; k++) {
            int cx = 0;
            int cy = 0;
            s->composite(w, h, &cx, &cy);
            o.init();
            s->emit_ansi(&o, cx, cy, 1);
            bytes += o.size();
        }
        dt = ct_now_ms() - t0;
        if (dt == 0)
            dt = 1;
        printf("bench render_%dx%d_fps %.1f\n", w, h, (double)nframes * 1000.0 / (double)dt);
        printf("bench render_%dx%d_bytes_per_frame %.0f\n", w, h,
               (double)bytes / (double)nframes);
        o.release();
        s->windows[0].panes[0].release();
        s->windows[0].panes[1].release();
        if (s->frame != (Cell *)0)
            stdlib_release(s->frame);
        stdlib_release(s);
    }

    /* 3. scrollback search */
    test_pane_make(80, 24, 2000);
    char line[256];
    for (i = 0; i < 2200; i++) {
        snprintf(line, sizeof line, "row %04d payload %s\r\n", i, (i % 97 == 0) ? "needle-here" : "common text");
        test_pane_feed(line);
    }
    int nsearch = 500;
    int found = 0;
    t0 = ct_now_ms();
    for (i = 0; i < nsearch; i++)
        found += test_pane.search("needle-here", test_pane.hist_count - 1, -1) >= 0 ? 1 : 0;
    dt = ct_now_ms() - t0;
    if (dt == 0)
        dt = 1;
    printf("bench search_us_per_query %.1f\n", (double)dt * 1000.0 / (double)nsearch);
    printf("bench search_hits %d\n", found);
    test_pane_done();
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void print_help(void) {
    printf("ctmux %s — terminal multiplexer in Modern C+\n\n", CTMUX_VERSION);
    printf("usage:\n");
    printf("  ctmux [new-session] [-d] [-s name] [shell]   create (and attach to) a session\n");
    printf("  ctmux attach [-t name]                       attach to a running session\n");
    printf("  ctmux ls                                     list sessions\n");
    printf("  ctmux kill-session [-t name]                 kill one session\n");
    printf("  ctmux kill-server                            kill every session\n");
    printf("  ctmux rename-session [-t name] <new-name>\n");
    printf("  ctmux rename-window  [-t name] <new-name>\n");
    printf("  ctmux new-window     [-t name]\n");
    printf("  ctmux split-window   [-t name] [-v|-h]     -v left/right (default), -h top/bottom\n");
    printf("  ctmux kill-pane      [-t name]\n");
    printf("  ctmux kill-window    [-t name]\n");
    printf("  ctmux select-window  [-t name] <index> | next-window | prev-window\n");
    printf("  ctmux next-pane      [-t name] | zoom [-t name]\n");
    printf("  ctmux send-keys      [-t name] <text>...\n");
    printf("  ctmux capture-pane   [-t name] [-p]        -p prepends the scrollback\n");
    printf("  ctmux capture-screen [-t name] [--width W] [--height H]\n");
    printf("  ctmux list-windows   [-t name] | list-panes [-t name]\n");
    printf("  ctmux keybindings                            print the prefix key table\n");
    printf("  ctmux --selftest | --bench | --version | --help\n\n");
    printf("environment:\n");
    printf("  CTMUX_TMPDIR   socket directory (default /tmp/ctmux-<uid>)\n");
    printf("  CTMUX_SHELL    shell to run in new panes (default $SHELL, then /bin/sh)\n");
    printf("  CTMUX_PREFIX   prefix key: C-a .. C-z or a single character (default C-b)\n");
    printf("  CTMUX_HISTORY  scrollback lines per pane (default 2000)\n\n");
    printf("prefix key bindings (C-b then):\n");
    int i;
    for (i = 0; hlp_keys[i] != (const char *)0; i++)
        printf("  %s\n", hlp_keys[i]);
    printf("\n");
}

static void print_keybindings(void) {
    int i;
    printf("ctmux %s — key bindings (prefix %s)\n", CTMUX_VERSION,
           session_prefix_char() == 0x02 ? "Ctrl-b" : "configured");
    for (i = 0; hlp_keys[i] != (const char *)0; i++)
        printf("  %s\n", hlp_keys[i]);
}

static int cmd_ls(void) {
    char dir[512];
    runtime_dir(dir, sizeof dir);
    DIR *d = opendir(dir);
    if (d == (DIR *)0) {
        printf("no sessions\n");
        return 0;
    }
    struct dirent *de;
    int count = 0;
    while ((de = readdir(d)) != (struct dirent *)0) {
        int len = (int)strlen(de->d_name);
        if (len < 6 || strcmp(de->d_name + len - 5, ".sock") != 0)
            continue;
        char name[64];
        int nlen = len - 5;
        if (nlen >= (int)sizeof name)
            continue;
        snprintf(name, sizeof name, "%.*s", nlen, de->d_name);
        OutBuf resp = OutBuf();
        resp.init();
        if (request_session(name, "INFO\n", 5, &resp) == 0 && resp.size() > 0) {
            const char *data = resp.cstr();
            const char *nl = strchr(data, '\n');
            if (nl != (const char *)0)
                printf("%.*s\n", (int)(nl - data), data);
            else
                printf("%s\n", data);
            count++;
        }
        resp.release();
    }
    closedir(d);
    if (count == 0)
        printf("no sessions\n");
    return 0;
}

static int cmd_kill_server(void) {
    char dir[512];
    runtime_dir(dir, sizeof dir);
    DIR *d = opendir(dir);
    if (d == (DIR *)0)
        return 0;
    struct dirent *de;
    while ((de = readdir(d)) != (struct dirent *)0) {
        int len = (int)strlen(de->d_name);
        if (len < 6 || strcmp(de->d_name + len - 5, ".sock") != 0)
            continue;
        char name[64];
        int nlen = len - 5;
        if (nlen >= (int)sizeof name)
            continue;
        snprintf(name, sizeof name, "%.*s", nlen, de->d_name);
        OutBuf resp = OutBuf();
        resp.init();
        request_session(name, "KILL\n", 5, &resp);
        resp.release();
    }
    closedir(d);
    printf("killed all sessions\n");
    return 0;
}

static const char *g_target = "main";

static int send_action(const char *action, int print_errors) {
    OutBuf resp = OutBuf();
    resp.init();
    char req[512];
    int n = snprintf(req, sizeof req, "ACTION %s\n", action);
    int rc = request_session(g_target, req, (size_t)n, &resp);
    if (rc != 0) {
        if (print_errors)
            fprintf(stderr, "ctmux: no session named %s\n", g_target);
        resp.release();
        return 1;
    }
    const char *resp_data = resp.cstr();
    if (strncmp(resp_data, "ERR ", 4) == 0) {
        if (print_errors)
            fprintf(stderr, "ctmux: %s", resp_data + 4);
        resp.release();
        return 1;
    }
    if (resp.size() > 0)
        fputs(resp_data, stdout);
    resp.release();
    return 0;
}

static int cmd_capture(const char *target, int hist) {
    OutBuf resp = OutBuf();
    resp.init();
    char req[64];
    int n = snprintf(req, sizeof req, "CAPTURE %d\n", hist ? 1 : 0);
    if (request_session(target, req, (size_t)n, &resp) != 0) {
        fprintf(stderr, "ctmux: no session named %s\n", target);
        resp.release();
        return 1;
    }
    if (resp.size() > 0)
        fputs(resp.cstr(), stdout);
    resp.release();
    return 0;
}

static int cmd_capture_screen(const char *target, int w, int h) {
    OutBuf resp = OutBuf();
    resp.init();
    char req[64];
    int n = snprintf(req, sizeof req, "SCREEN %d %d\n", w, h);
    if (request_session(target, req, (size_t)n, &resp) != 0) {
        fprintf(stderr, "ctmux: no session named %s\n", target);
        resp.release();
        return 1;
    }
    if (resp.size() > 0)
        fputs(resp.cstr(), stdout);
    resp.release();
    return 0;
}

static int cmd_info(const char *target, int want) {
    OutBuf resp = OutBuf();
    resp.init();
    if (request_session(target, "INFO\n", 5, &resp) != 0) {
        fprintf(stderr, "ctmux: no session named %s\n", target);
        resp.release();
        return 1;
    }
    if (resp.size() > 0) {
        const char *p = resp.cstr();
        while (*p) {
            const char *nl = strchr(p, '\n');
            int plen = nl != (const char *)0 ? (int)(nl - p) : (int)strlen(p);
            int show = 0;
            if (want == 0)
                show = 1;
            else if (want == 1 && plen >= 7 && strncmp(p, "window ", 7) == 0)
                show = 1;
            else if (want == 2 && plen >= 5 && strncmp(p, "pane ", 5) == 0)
                show = 1;
            if (show)
                printf("%.*s\n", plen, p);
            if (nl == (const char *)0)
                break;
            p = nl + 1;
        }
    }
    resp.release();
    return 0;
}

static int cmd_new_session(const char *name, int detached, int attach_target_check) {
    (void)attach_target_check;
    if (!valid_session_name(name)) {
        fprintf(stderr, "ctmux: invalid session name '%s' (use letters, digits, - and _)\n", name);
        return 2;
    }
    if (connect_session(name) >= 0) {
        fprintf(stderr, "ctmux: duplicate session: %s\n", name);
        return 1;
    }
    int w = 80;
    int h = 24;
    if (isatty(STDOUT_FILENO))
        term_size(&w, &h);
    if (ensure_runtime_dir() != 0) {
        fprintf(stderr, "ctmux: cannot create runtime directory: %s\n", strerror(errno));
        return 1;
    }
    if (start_server(name, w, h) != 0) {
        fprintf(stderr, "ctmux: failed to start session %s\n", name);
        return 1;
    }
    if (detached || !isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        printf("%s\n", name);
        return 0;
    }
    return client_attach(name);
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc >= 2 && strcmp(argv[1], "--server") == 0) {
        if (argc < 5)
            return 2;
        return server_main(argv[2], atoi(argv[3]), atoi(argv[4]));
    }
    if (argc >= 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0)) {
        printf("ctmux %s (Modern C+, C+ 0.4.0-alpha)\n", CTMUX_VERSION);
        return 0;
    }
    if (argc >= 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print_help();
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "--selftest") == 0)
        return run_selftest();
    if (argc >= 2 && strcmp(argv[1], "--bench") == 0)
        return run_bench();
    if (argc >= 2 && strcmp(argv[1], "keybindings") == 0) {
        print_keybindings();
        return 0;
    }

    char cmd[64];
    cmd[0] = '\0';
    static char target[64];
    strncpy(target, "main", sizeof target - 1);
    target[sizeof target - 1] = '\0';
    int detached = 0;
    int hist = 0;
    int dir_v = 1;
    int width = 100;
    int height = 30;
    int target_given = 0;
    int argi = 1;
    if (argc >= 2 && argv[1][0] != '-') {
        strncpy(cmd, argv[1], sizeof cmd - 1);
        cmd[sizeof cmd - 1] = '\0';
        argi = 2;
    } else {
        strcpy(cmd, "new-session");
    }
    /* collect non-option args for trailing positional use */
    char *pos[64];
    int npos = 0;
    for (; argi < argc; argi++) {
        const char *a = argv[argi];
        if (strcmp(a, "-d") == 0 || strcmp(a, "--detach") == 0) {
            detached = 1;
        } else if ((strcmp(a, "-t") == 0 || strcmp(a, "--target") == 0) && argi + 1 < argc) {
            strncpy(target, argv[++argi], sizeof target - 1);
            target[sizeof target - 1] = '\0';
            target_given = 1;
        } else if ((strcmp(a, "-s") == 0 || strcmp(a, "--session") == 0) && argi + 1 < argc) {
            strncpy(target, argv[++argi], sizeof target - 1);
            target[sizeof target - 1] = '\0';
        } else if (strcmp(a, "-p") == 0 || strcmp(a, "--history") == 0) {
            hist = 1;
        } else if (strcmp(a, "-h") == 0 && strcmp(cmd, "split-window") == 0) {
            dir_v = 0;
        } else if (strcmp(a, "-v") == 0 && strcmp(cmd, "split-window") == 0) {
            dir_v = 1;
        } else if (strcmp(a, "--width") == 0 && argi + 1 < argc) {
            width = atoi(argv[++argi]);
        } else if (strcmp(a, "--height") == 0 && argi + 1 < argc) {
            height = atoi(argv[++argi]);
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "ctmux: unknown option %s\n", a);
            return 2;
        } else if (npos < 64) {
            pos[npos++] = argv[argi];
        }
    }
    g_target = target;

    if (strcmp(cmd, "new-session") == 0 || strcmp(cmd, "new") == 0 || strcmp(cmd, "new-window") == 0) {
        if (strcmp(cmd, "new-window") == 0)
            return send_action("new-window", 1);
        return cmd_new_session(target, detached, 0);
    }
    if (strcmp(cmd, "attach") == 0 || strcmp(cmd, "a") == 0) {
        if (connect_session(target) < 0 && !target_given) {
            /* attach to the only existing session when no -t target was given */
            char dir[512];
            runtime_dir(dir, sizeof dir);
            DIR *d = opendir(dir);
            int found = 0;
            char only[64];
            only[0] = '\0';
            if (d != (DIR *)0) {
                struct dirent *de;
                while ((de = readdir(d)) != (struct dirent *)0) {
                    size_t l = strlen(de->d_name);
                    if (l < 6 || strcmp(de->d_name + l - 5, ".sock") != 0)
                        continue;
                    size_t nl = l - 5;
                    if (nl >= sizeof only)
                        continue;
                    memcpy(only, de->d_name, nl);
                    only[nl] = '\0';
                    found++;
                }
                closedir(d);
            }
            if (found == 1)
                strncpy(target, only, sizeof target - 1);
        }
        return client_attach(target);
    }
    if (strcmp(cmd, "ls") == 0 || strcmp(cmd, "list-sessions") == 0)
        return cmd_ls();
    if (strcmp(cmd, "kill-server") == 0)
        return cmd_kill_server();
    if (strcmp(cmd, "kill-session") == 0) {
        OutBuf resp = OutBuf();
        resp.init();
        if (request_session(target, "KILL\n", 5, &resp) != 0) {
            fprintf(stderr, "ctmux: no session named %s\n", target);
            resp.release();
            return 1;
        }
        resp.release();
        return 0;
    }
    if (strcmp(cmd, "capture-pane") == 0)
        return cmd_capture(target, hist);
    if (strcmp(cmd, "capture-screen") == 0)
        return cmd_capture_screen(target, width, height);
    if (strcmp(cmd, "list-windows") == 0)
        return cmd_info(target, 1);
    if (strcmp(cmd, "list-panes") == 0)
        return cmd_info(target, 2);
    if (strcmp(cmd, "split-window") == 0)
        return send_action(dir_v ? "split-v" : "split-h", 1);
    if (strcmp(cmd, "kill-pane") == 0)
        return send_action("kill-pane", 1);
    if (strcmp(cmd, "kill-window") == 0)
        return send_action("kill-window", 1);
    if (strcmp(cmd, "next-pane") == 0)
        return send_action("next-pane", 1);
    if (strcmp(cmd, "zoom") == 0)
        return send_action("zoom", 1);
    if (strcmp(cmd, "next-window") == 0)
        return send_action("next-window", 1);
    if (strcmp(cmd, "prev-window") == 0)
        return send_action("prev-window", 1);
    if (strcmp(cmd, "select-window") == 0) {
        if (npos < 1) {
            fprintf(stderr, "ctmux: select-window needs an index\n");
            return 2;
        }
        char a[64];
        snprintf(a, sizeof a, "select-window %d", atoi(pos[0]));
        return send_action(a, 1);
    }
    if (strcmp(cmd, "rename-window") == 0 || strcmp(cmd, "rename-session") == 0) {
        if (npos < 1) {
            fprintf(stderr, "ctmux: %s needs a new name\n", cmd);
            return 2;
        }
        char a[128];
        snprintf(a, sizeof a, "%s %s", cmd, pos[0]);
        return send_action(a, 1);
    }
    if (strcmp(cmd, "send-keys") == 0) {
        OutBuf payload = OutBuf();
        payload.init();
        int i;
        for (i = 0; i < npos; i++) {
            const char *a = pos[i];
            CPLUS_NULLABLE const char *mapped = (const char *)0;
            char ctrl[2];
            if (strcmp(a, "Enter") == 0 || strcmp(a, "C-m") == 0)
                mapped = "\r";
            else if (strcmp(a, "Tab") == 0)
                mapped = "\t";
            else if (strcmp(a, "Space") == 0)
                mapped = " ";
            else if (strcmp(a, "Escape") == 0 || strcmp(a, "Esc") == 0)
                mapped = "\x1b";
            else if (strcmp(a, "Backspace") == 0)
                mapped = "\x7f";
            else if (strcmp(a, "Up") == 0)
                mapped = "\x1b[A";
            else if (strcmp(a, "Down") == 0)
                mapped = "\x1b[B";
            else if (strcmp(a, "Right") == 0)
                mapped = "\x1b[C";
            else if (strcmp(a, "Left") == 0)
                mapped = "\x1b[D";
            else if (strcmp(a, "Home") == 0)
                mapped = "\x1b[H";
            else if (strcmp(a, "End") == 0)
                mapped = "\x1b[F";
            else if (strcmp(a, "PgUp") == 0)
                mapped = "\x1b[5~";
            else if (strcmp(a, "PgDn") == 0)
                mapped = "\x1b[6~";
            else if (a[0] == 'C' && a[1] == '-' && a[2] >= 'a' && a[2] <= 'z' && a[3] == '\0') {
                ctrl[0] = (char)(a[2] - 'a' + 1);
                ctrl[1] = '\0';
                mapped = ctrl;
            }
            if (mapped != (const char *)0) {
                payload.puts(mapped);
            } else {
                if (i > 0 && payload.size() > 0 && pos[i - 1][0] != 'C' && strcmp(pos[i - 1], "Enter") != 0)
                    payload.putc(' ');
                payload.puts(a);
            }
        }
        OutBuf req = OutBuf();
        req.init();
        req.printf("KEYS %d\n", (int)payload.size());
        req.putn(payload.cstr(), payload.size());
        OutBuf resp = OutBuf();
        resp.init();
        int rc = request_session(target, req.cstr(), req.size(), &resp);
        payload.release();
        req.release();
        if (rc != 0) {
            fprintf(stderr, "ctmux: no session named %s\n", target);
            resp.release();
            return 1;
        }
        resp.release();
        return 0;
    }
    fprintf(stderr, "ctmux: unknown command '%s' (try --help)\n", cmd);
    return 2;
}
