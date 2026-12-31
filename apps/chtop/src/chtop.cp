/* chtop — an interactive process monitor written in Modern C+.
 *
 * Live process table (CPU%, RSS, threads, state, user), sortable columns,
 * search/filter, process tree view, thread view, signal menu and an
 * adaptive delay.  The macOS backend reads libproc (proc_listallpids /
 * proc_pidinfo) and Mach host statistics; the Linux backend reads /proc.
 *
 * Runs interactively on a terminal, or non-interactively with --snapshot,
 * --json, --threads and --send-signal.  --selftest covers the parsers,
 * formatters, sorting, filtering and tree building.
 *
 * Modern C+ structure:
 *   - Proc / ThreadInfo / PrevThreadCpu / SysStats carry state + behaviour.
 *   - Screen owns a `vector<Cell, arena>` grid and emits ANSI/text frames.
 *   - UserCache resolves uids through a `vector<UserEntry, arena>`.
 *   - Chtop owns the whole monitor state: `vector<Proc, arena>`,
 *     `vector<int, arena>`, `vector<ThreadInfo, arena>` and `string<arena>`
 *     for the filter, user filter and status message.
 *   - TermGuard is the RAII terminal guard with drop().
 */
#include <ctype.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif
#include <cplus/cplus.h>
#include "stdlib/error.hp"

#define CHTOP_VERSION "1.0.0"
#define MAX_PROCS 4096
#define STACK_MAX 8192
#define MAX_THREADS 1024
#define MAX_COLS 300
#define MAX_ROWS 120

/* ------------------------------------------------------------------ */
/* Clock and small helpers                                             */
/* ------------------------------------------------------------------ */

static uint64_t chtop_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint32_t chtop_now_ms(void) {
    return (uint32_t)(chtop_now_ns() / 1000000ull);
}

static void chtop_sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, (struct timespec *)0);
}

static uint32_t utf8_decode_at(const char *str, int *pi) {
    int i = *pi;
    unsigned int b = (unsigned int)(unsigned char)str[i];
    uint32_t cp = (uint32_t)'?';
    int adv = 1;
    if (b < 0x80u) {
        cp = b;
    } else if ((b & 0xE0u) == 0xC0u && (unsigned char)str[i + 1] != 0) {
        cp = ((uint32_t)(b & 0x1Fu) << 6) | (uint32_t)((unsigned char)str[i + 1] & 0x3Fu);
        adv = 2;
    } else if ((b & 0xF0u) == 0xE0u && (unsigned char)str[i + 1] != 0 &&
               (unsigned char)str[i + 2] != 0) {
        cp = ((uint32_t)(b & 0x0Fu) << 12) |
             ((uint32_t)((unsigned char)str[i + 1] & 0x3Fu) << 6) |
             (uint32_t)((unsigned char)str[i + 2] & 0x3Fu);
        adv = 3;
    } else if ((b & 0xF8u) == 0xF0u && (unsigned char)str[i + 1] != 0 &&
               (unsigned char)str[i + 2] != 0 && (unsigned char)str[i + 3] != 0) {
        cp = ((uint32_t)(b & 0x07u) << 18) |
             ((uint32_t)((unsigned char)str[i + 1] & 0x3Fu) << 12) |
             ((uint32_t)((unsigned char)str[i + 2] & 0x3Fu) << 6) |
             (uint32_t)((unsigned char)str[i + 3] & 0x3Fu);
        adv = 4;
    }
    *pi = i + adv;
    return cp;
}

static void utf8_put(char *out, unsigned int v) {
    unsigned char b = (unsigned char)(v & 0xFFu);
    out[0] = (char)b;
}

static int utf8_encode(uint32_t cp, char *out) {
    if (cp < 0x80u) {
        utf8_put(out, (unsigned int)cp);
        return 1;
    }
    if (cp < 0x800u) {
        utf8_put(out, 0xC0u | (cp >> 6));
        utf8_put(out + 1, 0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        utf8_put(out, 0xE0u | (cp >> 12));
        utf8_put(out + 1, 0x80u | ((cp >> 6) & 0x3Fu));
        utf8_put(out + 2, 0x80u | (cp & 0x3Fu));
        return 3;
    }
    utf8_put(out, 0xF0u | (cp >> 18));
    utf8_put(out + 1, 0x80u | ((cp >> 12) & 0x3Fu));
    utf8_put(out + 2, 0x80u | ((cp >> 6) & 0x3Fu));
    utf8_put(out + 3, 0x80u | (cp & 0x3Fu));
    return 4;
}

/* ------------------------------------------------------------------ */
/* Pure formatters and parsers (unit-tested by --selftest)             */
/* ------------------------------------------------------------------ */

static void fmt_bytes(uint64_t kb, char *out, size_t n) {
    /* input is KiB */
    if (kb < 1024ull) {
        snprintf(out, n, "%lluK", (unsigned long long)kb);
        return;
    }
    double mb = (double)kb / 1024.0;
    if (mb < 1024.0) {
        snprintf(out, n, "%.1fM", mb);
        return;
    }
    snprintf(out, n, "%.1fG", mb / 1024.0);
}

static void fmt_uptime(uint64_t secs, char *out, size_t n) {
    uint64_t d = secs / 86400ull;
    uint64_t h = (secs % 86400ull) / 3600ull;
    uint64_t m = (secs % 3600ull) / 60ull;
    if (d > 0)
        snprintf(out, n, "%llud %lluh%02llum", (unsigned long long)d, (unsigned long long)h,
                 (unsigned long long)m);
    else if (h > 0)
        snprintf(out, n, "%lluh%02llum", (unsigned long long)h, (unsigned long long)m);
    else
        snprintf(out, n, "%llum", (unsigned long long)m);
}

static void fmt_cpu(uint64_t ns, char *out, size_t n) {
    uint64_t secs = ns / 1000000000ull;
    uint64_t centis = (ns % 1000000000ull) / 10000000ull;
    uint64_t hours = secs / 3600ull;
    uint64_t mins = (secs % 3600ull) / 60ull;
    uint64_t s = secs % 60ull;
    if (hours > 0)
        snprintf(out, n, "%lluh%02llu:%02llu", (unsigned long long)hours, (unsigned long long)mins,
                 (unsigned long long)s);
    else
        snprintf(out, n, "%llu:%02llu.%02llu", (unsigned long long)mins, (unsigned long long)s,
                 (unsigned long long)centis);
}

static const char *state_label(char s) {
    switch (s) {
    case 'R':
        return "running";
    case 'S':
        return "sleeping";
    case 'T':
        return "stopped";
    case 'Z':
        return "zombie";
    case 'I':
        return "idle";
    case 'D':
        return "uninterruptible";
    default:
        return "other";
    }
}

#define SORT_CPU 0
#define SORT_MEM 1
#define SORT_PID 2
#define SORT_THREADS 3
#define SORT_NAME 4
#define SORT_USER 5
#define SORT_STATE 6
#define SORT_TIME 7

static const char *sort_key_name(int key) {
    switch (key) {
    case SORT_CPU:
        return "cpu";
    case SORT_MEM:
        return "mem";
    case SORT_PID:
        return "pid";
    case SORT_THREADS:
        return "threads";
    case SORT_NAME:
        return "name";
    case SORT_USER:
        return "user";
    case SORT_STATE:
        return "state";
    case SORT_TIME:
        return "time";
    default:
        return "cpu";
    }
}

static int sort_key_from_name(const char *name) {
    if (strcmp(name, "cpu") == 0)
        return SORT_CPU;
    if (strcmp(name, "mem") == 0 || strcmp(name, "rss") == 0)
        return SORT_MEM;
    if (strcmp(name, "pid") == 0)
        return SORT_PID;
    if (strcmp(name, "threads") == 0)
        return SORT_THREADS;
    if (strcmp(name, "name") == 0 || strcmp(name, "command") == 0)
        return SORT_NAME;
    if (strcmp(name, "user") == 0)
        return SORT_USER;
    if (strcmp(name, "state") == 0)
        return SORT_STATE;
    if (strcmp(name, "time") == 0)
        return SORT_TIME;
    return -1;
}

static int contains_ci(const char *hay, const char *needle) {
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
            if (tolower((unsigned char)hay[i + k]) != tolower((unsigned char)needle[k])) {
                ok = 0;
                break;
            }
        }
        if (ok)
            return 1;
    }
    return 0;
}

static int signal_number_from_name(const char *name) {
    char buf[32];
    size_t i;
    if (name == (const char *)0 || name[0] == '\0')
        return -1;
    if (isdigit((unsigned char)name[0]))
        return atoi(name);
    strncpy(buf, name, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    for (i = 0; buf[i] != '\0'; i++)
        buf[i] = (char)toupper((unsigned char)buf[i]);
    const char *nm = buf;
    if (strncmp(nm, "SIG", 3) == 0)
        nm += 3;
    if (strcmp(nm, "TERM") == 0)
        return SIGTERM;
    if (strcmp(nm, "KILL") == 0)
        return SIGKILL;
    if (strcmp(nm, "HUP") == 0)
        return SIGHUP;
    if (strcmp(nm, "INT") == 0)
        return SIGINT;
    if (strcmp(nm, "STOP") == 0)
        return SIGSTOP;
    if (strcmp(nm, "CONT") == 0)
        return SIGCONT;
    if (strcmp(nm, "QUIT") == 0)
        return SIGQUIT;
    if (strcmp(nm, "USR1") == 0)
        return SIGUSR1;
    if (strcmp(nm, "USR2") == 0)
        return SIGUSR2;
    if (strcmp(nm, "ALRM") == 0)
        return SIGALRM;
    if (strcmp(nm, "TSTP") == 0)
        return SIGTSTP;
    return -1;
}

static void signal_name_from_number(int sig, char *out, size_t n) {
    switch (sig) {
    case SIGTERM:
        snprintf(out, n, "SIGTERM");
        break;
    case SIGKILL:
        snprintf(out, n, "SIGKILL");
        break;
    case SIGHUP:
        snprintf(out, n, "SIGHUP");
        break;
    case SIGINT:
        snprintf(out, n, "SIGINT");
        break;
    case SIGSTOP:
        snprintf(out, n, "SIGSTOP");
        break;
    case SIGCONT:
        snprintf(out, n, "SIGCONT");
        break;
    default:
        snprintf(out, n, "%d", sig);
        break;
    }
}

static void json_escape_to(const char *in, char *out, size_t n) {
    size_t o = 0;
    size_t i;
    for (i = 0; in[i] != '\0' && o + 8 < n; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '"') {
            out[o++] = '\\';
            out[o++] = '"';
        } else if (c == '\\') {
            out[o++] = '\\';
            out[o++] = '\\';
        } else if (c == '\n') {
            out[o++] = '\\';
            out[o++] = 'n';
        } else if (c == '\t') {
            out[o++] = '\\';
            out[o++] = 't';
        } else if (c < 0x20) {
            o += (size_t)snprintf(out + o, n - o, "\\u%04x", (int)c);
        } else {
            out[o++] = (char)c;
        }
    }
    out[o] = '\0';
}

static void json_str(FILE *f, const char *s) {
    char buf[512];
    json_escape_to(s, buf, sizeof buf);
    fputc('"', f);
    fputs(buf, f);
    fputc('"', f);
}

/* Linux-style parsers are shared by the Linux backend and --selftest. */
static int parse_proc_stat_line(const char *line, int *ppid, char *state, uint64_t *utime,
                                uint64_t *stime, int *nthreads, uint64_t *rss_pages) {
    const char *rp = strrchr(line, ')');
    if (rp == (const char *)0)
        return -1;
    rp++;
    while (*rp == ' ')
        rp++;
    char st = *rp;
    if (st == '\0')
        return -1;
    const char *p = rp + 1;
    int field;
    long vals[32];
    for (field = 0; field < 32; field++)
        vals[field] = 0;
    field = 0;
    while (*p && field < 32) {
        while (*p == ' ')
            p++;
        if (*p == '\0')
            break;
        vals[field++] = strtol(p, (char **)&p, 10);
    }
    /* fields after state: 1=ppid, 11=utime, 12=stime, 17=num_threads, 21=rss */
    if (ppid != (int *)0)
        *ppid = (int)vals[0];
    if (state != (char *)0)
        *state = st;
    if (utime != (uint64_t *)0)
        *utime = (uint64_t)vals[10];
    if (stime != (uint64_t *)0)
        *stime = (uint64_t)vals[11];
    if (nthreads != (int *)0)
        *nthreads = (int)vals[16];
    if (rss_pages != (uint64_t *)0)
        *rss_pages = (uint64_t)vals[20];
    return 0;
}

static int parse_meminfo_line(const char *line, uint64_t *value_kb) {
    if (strncmp(line, "MemTotal:", 9) == 0 || strncmp(line, "MemAvailable:", 13) == 0) {
        const char *p = strchr(line, ':');
        if (p == (const char *)0)
            return -1;
        *value_kb = (uint64_t)strtoull(p + 1, (char **)0, 10);
        return 0;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Data model classes                                                  */
/* ------------------------------------------------------------------ */

class Proc {
    int pid;
    int ppid;
    int uid;
    char user[24];
    char comm[64];
    char state;
    int threads;
    double cpu_pct;
    double mem_pct;
    uint64_t rss_kb;
    uint64_t vsz_kb;
    uint64_t cpu_ns;
    uint64_t start_time;

    Proc() { this->clear(); }

    void clear(void) {
        this->pid = 0;
        this->ppid = 0;
        this->uid = 0;
        this->user[0] = '\0';
        this->comm[0] = '\0';
        this->state = '\0';
        this->threads = 0;
        this->cpu_pct = 0.0;
        this->mem_pct = 0.0;
        this->rss_kb = 0;
        this->vsz_kb = 0;
        this->cpu_ns = 0;
        this->start_time = 0;
    }

    int matches(const char *filter, const char *user_filter) {
        if (user_filter != (const char *)0 && user_filter[0] != '\0') {
            if (strcmp(this->user, user_filter) != 0)
                return 0;
        }
        if (filter != (const char *)0 && filter[0] != '\0') {
            if (!contains_ci(this->comm, filter) && !contains_ci(this->user, filter)) {
                char pids[24];
                snprintf(pids, sizeof pids, "%d", this->pid);
                if (strcmp(pids, filter) != 0)
                    return 0;
            }
        }
        return 1;
    }

    int compare(Proc b, int key) {
        switch (key) {
        case SORT_CPU: {
            if (this->cpu_pct < b.cpu_pct)
                return -1;
            if (this->cpu_pct > b.cpu_pct)
                return 1;
            return this->pid - b.pid;
        }
        case SORT_MEM:
            if (this->rss_kb < b.rss_kb)
                return -1;
            if (this->rss_kb > b.rss_kb)
                return 1;
            return this->pid - b.pid;
        case SORT_PID:
            return this->pid - b.pid;
        case SORT_THREADS:
            if (this->threads != b.threads)
                return this->threads - b.threads;
            return this->pid - b.pid;
        case SORT_NAME: {
            int c = strcasecmp(this->comm, b.comm);
            if (c != 0)
                return c;
            return this->pid - b.pid;
        }
        case SORT_USER: {
            int c = strcasecmp(this->user, b.user);
            if (c != 0)
                return c;
            return this->pid - b.pid;
        }
        case SORT_STATE: {
            int c = (int)this->state - (int)b.state;
            if (c != 0)
                return c;
            return this->pid - b.pid;
        }
        case SORT_TIME:
            if (this->cpu_ns < b.cpu_ns)
                return -1;
            if (this->cpu_ns > b.cpu_ns)
                return 1;
            return this->pid - b.pid;
        }
        return 0;
    }
};

class ThreadInfo {
    uint64_t tid;
    int pid;
    char name[32];
    char state;
    double cpu_pct;
    uint64_t cpu_ns;

    ThreadInfo() { this->clear(); }

    void clear(void) {
        this->tid = 0;
        this->pid = 0;
        this->name[0] = '\0';
        this->state = '\0';
        this->cpu_pct = 0.0;
        this->cpu_ns = 0;
    }
};

class PrevThreadCpu {
    uint64_t tid;
    uint64_t cpu_ns;

    PrevThreadCpu() {
        this->tid = 0;
        this->cpu_ns = 0;
    }
};

class SysStats {
    double load[3];
    double cpu_pct;
    uint64_t mem_total_kb;
    uint64_t mem_used_kb;
    uint64_t mem_avail_kb;
    int ncores;
    uint64_t uptime_s;
    int nproc;
    int nrunning;
    int nzombie;
    int nthreads;

    SysStats() { this->reset(); }

    void reset(void) {
        this->load[0] = 0.0;
        this->load[1] = 0.0;
        this->load[2] = 0.0;
        this->cpu_pct = 0.0;
        this->mem_total_kb = 0;
        this->mem_used_kb = 0;
        this->mem_avail_kb = 0;
        this->ncores = 0;
        this->uptime_s = 0;
        this->nproc = 0;
        this->nrunning = 0;
        this->nzombie = 0;
        this->nthreads = 0;
    }

    void add_proc(Proc p) {
        if (p.state == 'R')
            this->nrunning++;
        if (p.state == 'Z')
            this->nzombie++;
        this->nthreads += p.threads;
    }
};

/* ------------------------------------------------------------------ */
/* Screen buffer and rendering primitives                              */
/* ------------------------------------------------------------------ */

#define ATTR_BOLD 1u
#define ATTR_DIM 2u
#define ATTR_UNDERLINE 4u
#define ATTR_REVERSE 8u

class Cell {
    uint32_t ch;
    int16_t fg;
    int16_t bg;
    uint8_t attrs;

    Cell() {
        this->ch = (uint32_t)' ';
        this->fg = -1;
        this->bg = -1;
        this->attrs = 0;
    }

    void set(uint32_t c, int f, int b, uint8_t a) {
        this->ch = c;
        this->fg = (int16_t)f;
        this->bg = (int16_t)b;
        this->attrs = a;
    }
};

static int cpu_color(double pct) {
    if (pct >= 50.0)
        return 9;
    if (pct >= 10.0)
        return 3;
    return 6;
}

/* Vector element types are declared before the CTL include: the compiler
 * emits the vector<...> specialisations right after it. */
class UserEntry {
    int uid;
    char name[24];

    UserEntry() {
        this->uid = 0;
        this->name[0] = '\0';
    }

    void set(int u, const char *n) {
        this->uid = u;
        snprintf(this->name, sizeof(this->name), "%s", n);
    }
};

#include "stdlib/arena.hp"
#include "stdlib/string.hp"
#include "stdlib/ctl/vector.hp"
#include "stdlib/ctl/string.hp"

class Screen {
    vector<Cell, arena> cells;
    int w;
    int h;

    Screen() {
        this->w = 100;
        this->h = 30;
    }

    void drop(void) {
        this->cells.drop();
    }

    void begin(int ww, int hh) {
        int i;
        if (ww > MAX_COLS)
            ww = MAX_COLS;
        if (hh > MAX_ROWS)
            hh = MAX_ROWS;
        if (ww < 20)
            ww = 20;
        if (hh < 8)
            hh = 8;
        this->w = ww;
        this->h = hh;
        this->cells.clear();
        for (i = 0; i < ww * hh; i++) {
            Cell c;
            this->cells.push(c);
        }
    }

    void put(int x, int y, uint32_t ch, int fg, int bg, uint8_t attrs) {
        if (x < 0 || y < 0 || x >= this->w || y >= this->h)
            return;
        Cell c = this->cells.at((size_t)(y * this->w + x));
        c.set(ch, fg, bg, attrs);
        this->cells.set((size_t)(y * this->w + x), c);
    }

    void fill(int x, int y, int fw, int fh, uint32_t ch, int fg, int bg, uint8_t attrs) {
        int i, j;
        for (j = 0; j < fh; j++)
            for (i = 0; i < fw; i++)
                this->put(x + i, y + j, ch, fg, bg, attrs);
    }

    int text(int x, int y, int maxw, const char *text, int fg, int bg, uint8_t attrs) {
        int i = 0;
        int col = 0;
        int len = (int)strlen(text);
        while (i < len && col < maxw) {
            uint32_t cp = utf8_decode_at(text, &i);
            this->put(x + col, y, cp, fg, bg, attrs);
            col++;
        }
        return col;
    }

    /* Write text clipped/padded to a fixed column width; right_align pads left. */
    void col(int x, int y, int width, const char *text, int right_align, int fg, int bg,
             uint8_t attrs) {
        int tlen = (int)strlen(text);
        if (right_align) {
            int pad = width - tlen;
            if (pad > 0) {
                this->fill(x, y, pad, 1, (uint32_t)' ', fg, bg, attrs);
                this->text(x + pad, y, width - pad, text, fg, bg, attrs);
            } else {
                this->text(x, y, width, text, fg, bg, attrs);
            }
        } else {
            int wrote = this->text(x, y, width, text, fg, bg, attrs);
            if (wrote < width)
                this->fill(x + wrote, y, width - wrote, 1, (uint32_t)' ', fg, bg, attrs);
        }
    }

    void box(int x, int y, int bw, int bh, int fg, int bg) {
        int i;
        if (bw < 2 || bh < 2)
            return;
        this->fill(x, y, bw, bh, (uint32_t)' ', fg, bg, 0);
        for (i = x + 1; i < x + bw - 1; i++) {
            this->put(i, y, 0x2500u, fg, bg, 0);
            this->put(i, y + bh - 1, 0x2500u, fg, bg, 0);
        }
        for (i = y + 1; i < y + bh - 1; i++) {
            this->put(x, i, 0x2502u, fg, bg, 0);
            this->put(x + bw - 1, i, 0x2502u, fg, bg, 0);
        }
        this->put(x, y, 0x250Cu, fg, bg, 0);
        this->put(x + bw - 1, y, 0x2510u, fg, bg, 0);
        this->put(x, y + bh - 1, 0x2514u, fg, bg, 0);
        this->put(x + bw - 1, y + bh - 1, 0x2518u, fg, bg, 0);
    }

    void emit_style(FILE *out, int fg, int bg, uint8_t attrs) {
        fputs("\x1b[0", out);
        if (attrs & ATTR_BOLD)
            fputs(";1", out);
        if (attrs & ATTR_DIM)
            fputs(";2", out);
        if (attrs & ATTR_UNDERLINE)
            fputs(";4", out);
        if (attrs & ATTR_REVERSE)
            fputs(";7", out);
        if (fg >= 0) {
            if (fg < 8)
                fprintf(out, ";%d", 30 + fg);
            else if (fg < 16)
                fprintf(out, ";%d", 90 + fg - 8);
            else
                fprintf(out, ";38;5;%d", fg);
        }
        if (bg >= 0) {
            if (bg < 8)
                fprintf(out, ";%d", 40 + bg);
            else if (bg < 16)
                fprintf(out, ";%d", 100 + bg - 8);
            else
                fprintf(out, ";48;5;%d", bg);
        }
        fputc('m', out);
    }

    /* Emit the screen as one ANSI frame to stdout (interactive). */
    void emit_ansi(void) {
        int x, y;
        fputs("\x1b[?25l", stdout);
        for (y = 0; y < this->h; y++) {
            fprintf(stdout, "\x1b[%d;1H", y + 1);
            int lfg = -2;
            int lbg = -2;
            int lat = 0xFF;
            for (x = 0; x < this->w; x++) {
                Cell c = this->cells.at((size_t)(y * this->w + x));
                if (c.fg != lfg || c.bg != lbg || (int)c.attrs != lat) {
                    this->emit_style(stdout, c.fg, c.bg, c.attrs);
                    lfg = c.fg;
                    lbg = c.bg;
                    lat = c.attrs;
                }
                char enc[8];
                int n = utf8_encode(c.ch != 0u ? c.ch : (uint32_t)' ', enc);
                size_t wrote = fwrite(enc, 1, (size_t)n, stdout);
                (void)wrote;
            }
            fputs("\x1b[0m\x1b[K", stdout);
        }
        fputs("\x1b[0m", stdout);
        fflush(stdout);
    }

    void emit_text(FILE *out) {
        int x, y;
        for (y = 0; y < this->h; y++) {
            string<arena> line;
            for (x = 0; x < this->w; x++) {
                Cell c = this->cells.at((size_t)(y * this->w + x));
                char enc[8];
                int n = utf8_encode(c.ch != 0u ? c.ch : (uint32_t)' ', enc);
                for (int k = 0; k < n; k++)
                    line.push(enc[k]);
            }
            size_t len = line.length();
            while (len > 0 && line.get(len - 1) == ' ')
                len--;
            if (len < line.length())
                line.set(len, '\0');
            fprintf(out, "%s\n", line.c_str());
            line.drop();
        }
    }
};

/* ------------------------------------------------------------------ */
/* User-name cache                                                     */
/* ------------------------------------------------------------------ */


class UserCache {
    vector<UserEntry, arena> entries;

    UserCache() {}

    void drop(void) {
        this->entries.drop();
    }

    void name_for(int uid, char *out, size_t n) {
        const char *name = "?";
        char buf[64];
        struct passwd *pw;
        size_t i;
        for (i = 0; i < this->entries.length(); i++) {
            UserEntry e = this->entries.at(i);
            if (e.uid == uid) {
                snprintf(out, n, "%s", e.name);
                return;
            }
        }
        pw = getpwuid((uid_t)uid);
        if (pw != (struct passwd *)0) {
            name = pw->pw_name;
        } else {
            struct passwd pwd;
            if (getpwuid_r((uid_t)uid, &pwd, buf, sizeof buf, &pw) == 0 && pw != (struct passwd *)0)
                name = pw->pw_name;
        }
        snprintf(out, n, "%s", name);
        if (this->entries.length() < 64) {
            UserEntry e;
            e.set(uid, name);
            this->entries.push(e);
        }
    }
};

/* ------------------------------------------------------------------ */
/* Platform backend (macOS libproc/Mach or Linux /proc)                */
/* ------------------------------------------------------------------ */

class Platform {
    unsigned int prev_ticks[4];
    int have_prev_ci;
    unsigned long long prev_cpu_u;
    unsigned long long prev_cpu_n;
    unsigned long long prev_cpu_s;
    unsigned long long prev_cpu_id;
    unsigned long long prev_cpu_iow;
    unsigned long long prev_cpu_irq;
    unsigned long long prev_cpu_sirq;
    int have_prev_cpu;

    Platform() {
        this->prev_ticks[0] = 0;
        this->prev_ticks[1] = 0;
        this->prev_ticks[2] = 0;
        this->prev_ticks[3] = 0;
        this->have_prev_ci = 0;
        this->prev_cpu_u = 0;
        this->prev_cpu_n = 0;
        this->prev_cpu_s = 0;
        this->prev_cpu_id = 0;
        this->prev_cpu_iow = 0;
        this->prev_cpu_irq = 0;
        this->prev_cpu_sirq = 0;
        this->have_prev_cpu = 0;
    }

    void drop(void) {}
};

static void platform_scan_system(Platform *pf, SysStats *scan);
static void platform_scan_procs(Platform *pf, vector<Proc, arena> *procs, int *nprocs,
                                vector<Proc, arena> *prev_procs, UserCache *users,
                                uint64_t prev_scan_ns, SysStats *scan);
static void platform_scan_threads(Platform *pf, vector<ThreadInfo, arena> *threads, int *nthr,
                                  vector<PrevThreadCpu, arena> *prev_threads,
                                  int *nprev_threads, uint64_t prev_scan_ns, int pid);

#ifdef __APPLE__
static char mac_state_char(uint32_t status) {
    switch (status) {
    case 1:
        return 'I'; /* SIDL */
    case 2:
        return 'R'; /* SRUN */
    case 3:
        return 'S'; /* SSLEEP */
    case 4:
        return 'T'; /* SSTOP */
    case 5:
        return 'Z'; /* SZOMB */
    default:
        return '?';
    }
}

static void platform_scan_procs(Platform *pf, vector<Proc, arena> *procs, int *nprocs,
                                vector<Proc, arena> *prev_procs, UserCache *users,
                                uint64_t prev_scan_ns, SysStats *scan) {
    (void)pf;
    int pids[MAX_PROCS];
    int bytes = proc_listallpids(pids, (int)sizeof(pids));
    int n = bytes > 0 ? bytes / (int)sizeof(int) : 0;
    int i;
    uint64_t now = chtop_now_ns();
    uint64_t elapsed = prev_scan_ns > 0 && now > prev_scan_ns ? now - prev_scan_ns : 0;
    procs->clear();
    *nprocs = 0;
    for (i = 0; i < n && procs->length() < MAX_PROCS; i++) {
        int pid = pids[i];
        struct proc_taskinfo ti;
        struct proc_bsdinfo bi;
        if (proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &ti, sizeof ti) <= 0)
            continue;
        memset(&bi, 0, sizeof bi);
        proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bi, sizeof bi);
        Proc p;
        p.pid = pid;
        p.ppid = (int)bi.pbi_ppid;
        p.uid = (int)bi.pbi_uid;
        users->name_for(p.uid, p.user, sizeof(p.user));
        p.state = mac_state_char(bi.pbi_status);
        p.threads = ti.pti_threadnum;
        p.rss_kb = (uint64_t)(ti.pti_resident_size / 1024ull);
        p.vsz_kb = (uint64_t)(ti.pti_virtual_size / 1024ull);
        p.cpu_ns = ti.pti_total_user + ti.pti_total_system;
        p.start_time = (uint64_t)bi.pbi_start_tvsec;
        p.cpu_pct = 0.0;
        if (pid == 0) {
            snprintf(p.comm, sizeof(p.comm), "%s", "kernel_task");
        } else {
            char path[PROC_PIDPATHINFO_MAXSIZE];
            int r = proc_pidpath(pid, path, sizeof(path));
            if (r > 0) {
                const char *slash = strrchr(path, '/');
                snprintf(p.comm, sizeof(p.comm), "%s", slash != (const char *)0 ? slash + 1 : path);
            } else if (bi.pbi_name[0] != '\0') {
                snprintf(p.comm, sizeof(p.comm), "%s", bi.pbi_name);
            } else {
                snprintf(p.comm, sizeof(p.comm), "%s", bi.pbi_comm);
            }
        }
        uint64_t prev_ns = 0;
        int found = 0;
        for (size_t k = 0; k < prev_procs->length(); k++) {
            Proc q = prev_procs->at(k);
            if (q.pid == pid) {
                prev_ns = q.cpu_ns;
                found = 1;
                break;
            }
        }
        if (found && elapsed > 0 && p.cpu_ns > prev_ns) {
            p.cpu_pct = (double)(p.cpu_ns - prev_ns) * 100.0 / (double)elapsed;
        }
        procs->push(p);
    }
    *nprocs = (int)procs->length();
    if (scan != (SysStats *)0) {
        scan->nproc = *nprocs;
        for (i = 0; i < *nprocs; i++) {
            Proc p = procs->at((size_t)i);
            scan->add_proc(p);
        }
    }
}

static void platform_scan_system(Platform *pf, SysStats *scan) {
    int mib[2];
    size_t len;
    uint64_t memsize = 0;
    double load[3] = {0.0, 0.0, 0.0};
    getloadavg(load, 3);
    scan->load[0] = load[0];
    scan->load[1] = load[1];
    scan->load[2] = load[2];
    scan->ncores = (int)sysconf(_SC_NPROCESSORS_ONLN);

    mib[0] = CTL_HW;
    mib[1] = HW_MEMSIZE;
    len = sizeof memsize;
    if (sysctl(mib, 2, &memsize, &len, (void *)0, 0) == 0)
        scan->mem_total_kb = memsize / 1024ull;

    {
        vm_statistics64_data_t vm;
        mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
        if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vm, &count) ==
            KERN_SUCCESS) {
            int64_t page = (int64_t)sysconf(_SC_PAGESIZE);
            uint64_t free_kb = (uint64_t)vm.free_count * (uint64_t)page / 1024ull;
            uint64_t inactive_kb = (uint64_t)vm.inactive_count * (uint64_t)page / 1024ull;
            uint64_t spec_kb = (uint64_t)vm.speculative_count * (uint64_t)page / 1024ull;
            scan->mem_avail_kb = free_kb + inactive_kb + spec_kb;
            if (scan->mem_avail_kb > scan->mem_total_kb)
                scan->mem_avail_kb = scan->mem_total_kb;
            scan->mem_used_kb = scan->mem_total_kb - scan->mem_avail_kb;
        }
    }
    {
        host_cpu_load_info_data_t ci;
        mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
        if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, (host_info_t)&ci, &count) ==
            KERN_SUCCESS) {
            if (pf->have_prev_ci) {
                uint64_t u = (uint64_t)(ci.cpu_ticks[CPU_STATE_USER] - pf->prev_ticks[0]);
                uint64_t s = (uint64_t)(ci.cpu_ticks[CPU_STATE_SYSTEM] - pf->prev_ticks[1]);
                uint64_t nn = (uint64_t)(ci.cpu_ticks[CPU_STATE_NICE] - pf->prev_ticks[2]);
                uint64_t id = (uint64_t)(ci.cpu_ticks[CPU_STATE_IDLE] - pf->prev_ticks[3]);
                uint64_t tot = u + s + nn + id;
                scan->cpu_pct = tot > 0 ? (double)(u + s + nn) * 100.0 / (double)tot : 0.0;
            }
            pf->prev_ticks[0] = ci.cpu_ticks[CPU_STATE_USER];
            pf->prev_ticks[1] = ci.cpu_ticks[CPU_STATE_SYSTEM];
            pf->prev_ticks[2] = ci.cpu_ticks[CPU_STATE_NICE];
            pf->prev_ticks[3] = ci.cpu_ticks[CPU_STATE_IDLE];
            pf->have_prev_ci = 1;
        }
    }
    {
        struct timeval boot;
        len = sizeof boot;
        mib[0] = CTL_KERN;
        mib[1] = KERN_BOOTTIME;
        if (sysctl(mib, 2, &boot, &len, (void *)0, 0) == 0) {
            time_t now = time((time_t *)0);
            if (now > boot.tv_sec)
                scan->uptime_s = (uint64_t)(now - boot.tv_sec);
        }
    }
}

static void platform_scan_threads(Platform *pf, vector<ThreadInfo, arena> *threads, int *nthr,
                                  vector<PrevThreadCpu, arena> *prev_threads,
                                  int *nprev_threads, uint64_t prev_scan_ns, int pid) {
    (void)pf;
    int i;
    uint64_t now = chtop_now_ns();
    uint64_t elapsed = prev_scan_ns > 0 && now > prev_scan_ns ? now - prev_scan_ns : 0;
    *nthr = 0;
    threads->clear();
    uint64_t tids[MAX_THREADS];
    int bytes = proc_pidinfo(pid, PROC_PIDLISTTHREADS, 0, tids, sizeof(tids));
    int n = bytes > 0 ? bytes / (int)sizeof(uint64_t) : 0;
    if (n > MAX_THREADS)
        n = MAX_THREADS;
    for (i = 0; i < n; i++) {
        struct proc_threadinfo ti;
        memset(&ti, 0, sizeof ti);
        if (proc_pidinfo(pid, PROC_PIDTHREADINFO, tids[i], &ti, sizeof ti) <= 0)
            continue;
        ThreadInfo t;
        t.tid = tids[i];
        t.pid = pid;
        t.cpu_ns = ti.pth_user_time + ti.pth_system_time;
        switch (ti.pth_run_state) {
        case 1:
            t.state = 'R';
            break;
        case 2:
            t.state = 'T';
            break;
        case 3:
            t.state = 'S';
            break;
        case 4:
            t.state = 'U';
            break;
        default:
            t.state = '?';
            break;
        }
        if (ti.pth_name[0] != '\0') {
            snprintf(t.name, sizeof(t.name), "%s", ti.pth_name);
        } else {
            snprintf(t.name, sizeof t.name, "thread-%llu", (unsigned long long)t.tid);
        }
        uint64_t prev_ns = 0;
        int found = 0;
        for (int k = 0; k < (int)prev_threads->length(); k++) {
            PrevThreadCpu pc = prev_threads->at((size_t)k);
            if (pc.tid == t.tid) {
                prev_ns = pc.cpu_ns;
                found = 1;
                break;
            }
        }
        if (found && elapsed > 0 && t.cpu_ns > prev_ns)
            t.cpu_pct = (double)(t.cpu_ns - prev_ns) * 100.0 / (double)elapsed;
        threads->push(t);
    }
    *nthr = (int)threads->length();
    prev_threads->clear();
    for (i = 0; i < *nthr && i < MAX_THREADS; i++) {
        ThreadInfo t = threads->at((size_t)i);
        PrevThreadCpu pc;
        pc.tid = t.tid;
        pc.cpu_ns = t.cpu_ns;
        prev_threads->push(pc);
    }
    *nprev_threads = (int)prev_threads->length();
}
#else
static uint64_t platform_read_uptime_s(void) {
    FILE *f = fopen("/proc/uptime", "r");
    if (f == (FILE *)0)
        return 0;
    double up = 0.0;
    if (fscanf(f, "%lf", &up) != 1)
        up = 0.0;
    fclose(f);
    return (uint64_t)up;
}

static int platform_read_first_line(const char *path, char *out, int outsz) {
    FILE *f = fopen(path, "r");
    if (f == (FILE *)0)
        return -1;
    int ok = fgets(out, outsz, f) != (char *)0 ? 0 : -1;
    fclose(f);
    return ok;
}

static int platform_read_uid_from_status(const char *path, int *uid) {
    FILE *f = fopen(path, "r");
    if (f == (FILE *)0)
        return -1;
    char line[512];
    int rc = -1;
    while (fgets(line, 512, f) != (char *)0) {
        if (strncmp(line, "Uid:", 4) == 0) {
            *uid = atoi(line + 4);
            rc = 0;
            break;
        }
    }
    fclose(f);
    return rc;
}

static void platform_scan_procs(Platform *pf, vector<Proc, arena> *procs, int *nprocs,
                                vector<Proc, arena> *prev_procs, UserCache *users,
                                uint64_t prev_scan_ns, SysStats *scan) {
    (void)pf;
    uint64_t now = chtop_now_ns();
    uint64_t elapsed = prev_scan_ns > 0 && now > prev_scan_ns ? now - prev_scan_ns : 0;
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0)
        hz = 100;
    procs->clear();
    *nprocs = 0;
    DIR *d = opendir("/proc");
    if (d != (DIR *)0) {
        struct dirent *de;
        while ((de = readdir(d)) != (struct dirent *)0 && procs->length() < MAX_PROCS) {
            if (!isdigit((unsigned char)de->d_name[0]))
                continue;
            int pid = atoi(de->d_name);
            char path[128];
            char line[1024];
            snprintf(path, sizeof path, "/proc/%d/stat", pid);
            if (platform_read_first_line(path, line, 1024) != 0)
                continue;
            int ppid = 0;
            char state = '?';
            uint64_t utime = 0;
            uint64_t stime = 0;
            int nthreads = 0;
            uint64_t rss_pages = 0;
            if (parse_proc_stat_line(line, &ppid, &state, &utime, &stime, &nthreads,
                                     &rss_pages) != 0)
                continue;
            Proc p;
            p.pid = pid;
            p.ppid = ppid;
            p.state = state;
            p.threads = nthreads;
            p.cpu_ns = (utime + stime) * (1000000000ull / (uint64_t)hz);
            p.rss_kb = rss_pages * 4ull;
            snprintf(path, sizeof path, "/proc/%d/comm", pid);
            if (platform_read_first_line(path, line, 1024) == 0) {
                size_t l = strlen(line);
                while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
                    line[--l] = '\0';
                snprintf(p.comm, sizeof(p.comm), "%s", line);
            }
            snprintf(path, sizeof path, "/proc/%d/status", pid);
            p.uid = 0;
            int uid = 0;
            if (platform_read_uid_from_status(path, &uid) == 0)
                p.uid = uid;
            users->name_for(p.uid, p.user, sizeof(p.user));
            uint64_t prev_ns = 0;
            int found = 0;
            for (size_t k = 0; k < prev_procs->length(); k++) {
                Proc q = prev_procs->at(k);
                if (q.pid == pid) {
                    prev_ns = q.cpu_ns;
                    found = 1;
                    break;
                }
            }
            if (found && elapsed > 0 && p.cpu_ns > prev_ns)
                p.cpu_pct = (double)(p.cpu_ns - prev_ns) * 100.0 / (double)elapsed;
            procs->push(p);
        }
        closedir(d);
    }
    *nprocs = (int)procs->length();
    if (scan != (SysStats *)0) {
        int i;
        scan->nproc = *nprocs;
        for (i = 0; i < *nprocs; i++) {
            Proc p = procs->at((size_t)i);
            scan->add_proc(p);
        }
    }
}

static void platform_scan_system(Platform *pf, SysStats *scan) {
    double load[3] = {0.0, 0.0, 0.0};
    getloadavg(load, 3);
    scan->load[0] = load[0];
    scan->load[1] = load[1];
    scan->load[2] = load[2];
    scan->ncores = (int)sysconf(_SC_NPROCESSORS_ONLN);
    scan->uptime_s = platform_read_uptime_s();
    FILE *fm = fopen("/proc/meminfo", "r");
    if (fm != (FILE *)0) {
        char mline[256];
        while (fgets(mline, 256, fm) != (char *)0) {
            uint64_t v = 0;
            if (parse_meminfo_line(mline, &v) == 0) {
                if (strncmp(mline, "MemTotal:", 9) == 0)
                    scan->mem_total_kb = v;
                else
                    scan->mem_avail_kb = v;
            }
        }
        fclose(fm);
        scan->mem_used_kb =
            scan->mem_total_kb > scan->mem_avail_kb ? scan->mem_total_kb - scan->mem_avail_kb : 0;
    }
    char statline[512];
    if (platform_read_first_line("/proc/stat", statline, 512) == 0) {
        unsigned long long u = 0, n = 0, s = 0, id = 0, iow = 0, irq = 0, sirq = 0;
        sscanf(statline, "cpu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &id, &iow, &irq,
               &sirq);
        if (pf->have_prev_cpu) {
            unsigned long long du = u - pf->prev_cpu_u;
            unsigned long long dn = n - pf->prev_cpu_n;
            unsigned long long ds = s - pf->prev_cpu_s;
            unsigned long long did = id - pf->prev_cpu_id;
            unsigned long long dio = iow - pf->prev_cpu_iow;
            unsigned long long dirq = irq - pf->prev_cpu_irq;
            unsigned long long dsirq = sirq - pf->prev_cpu_sirq;
            unsigned long long tot = du + dn + ds + did + dio + dirq + dsirq;
            scan->cpu_pct = tot > 0 ? (double)(tot - did) * 100.0 / (double)tot : 0.0;
        }
        pf->prev_cpu_u = u;
        pf->prev_cpu_n = n;
        pf->prev_cpu_s = s;
        pf->prev_cpu_id = id;
        pf->prev_cpu_iow = iow;
        pf->prev_cpu_irq = irq;
        pf->prev_cpu_sirq = sirq;
        pf->have_prev_cpu = 1;
    }
}

static void platform_scan_threads(Platform *pf, vector<ThreadInfo, arena> *threads, int *nthr,
                                  vector<PrevThreadCpu, arena> *prev_threads,
                                  int *nprev_threads, uint64_t prev_scan_ns, int pid) {
    (void)pf;
    int i;
    uint64_t now = chtop_now_ns();
    uint64_t elapsed = prev_scan_ns > 0 && now > prev_scan_ns ? now - prev_scan_ns : 0;
    *nthr = 0;
    threads->clear();
    char dirpath[128];
    snprintf(dirpath, sizeof dirpath, "/proc/%d/task", pid);
    DIR *d = opendir(dirpath);
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0)
        hz = 100;
    if (d != (DIR *)0) {
        struct dirent *de;
        while ((de = readdir(d)) != (struct dirent *)0 && threads->length() < MAX_THREADS) {
            if (!isdigit((unsigned char)de->d_name[0]))
                continue;
            int tid = atoi(de->d_name);
            char path[160];
            char line[1024];
            snprintf(path, sizeof path, "%s/%d/stat", dirpath, tid);
            if (platform_read_first_line(path, line, 1024) != 0)
                continue;
            int ppid = 0;
            char state = '?';
            uint64_t ut = 0;
            uint64_t stt = 0;
            int nth = 0;
            uint64_t rss = 0;
            if (parse_proc_stat_line(line, &ppid, &state, &ut, &stt, &nth, &rss) != 0)
                continue;
            ThreadInfo t;
            t.tid = (uint64_t)tid;
            t.pid = pid;
            t.state = state;
            t.cpu_ns = (ut + stt) * (1000000000ull / (uint64_t)hz);
            snprintf(path, sizeof path, "%s/%d/comm", dirpath, tid);
            if (platform_read_first_line(path, line, 1024) == 0) {
                size_t l = strlen(line);
                while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
                    line[--l] = '\0';
                snprintf(t.name, sizeof(t.name), "%s", line);
            }
            uint64_t prev_ns = 0;
            int found = 0;
            for (int k = 0; k < (int)prev_threads->length(); k++) {
                PrevThreadCpu pc = prev_threads->at((size_t)k);
                if (pc.tid == (uint64_t)tid) {
                    prev_ns = pc.cpu_ns;
                    found = 1;
                    break;
                }
            }
            if (found && elapsed > 0 && t.cpu_ns > prev_ns)
                t.cpu_pct = (double)(t.cpu_ns - prev_ns) * 100.0 / (double)elapsed;
            threads->push(t);
        }
        closedir(d);
    }
    *nthr = (int)threads->length();
    prev_threads->clear();
    for (i = 0; i < *nthr && i < MAX_THREADS; i++) {
        ThreadInfo t = threads->at((size_t)i);
        PrevThreadCpu pc;
        pc.tid = t.tid;
        pc.cpu_ns = t.cpu_ns;
        prev_threads->push(pc);
    }
    *nprev_threads = (int)prev_threads->length();
}
#endif

/* ------------------------------------------------------------------ */
/* Main monitor state and behaviour                                    */
/* ------------------------------------------------------------------ */

#define COL_PID 8
#define COL_USER 12
#define COL_STATE 8
#define COL_CPU 6
#define COL_MEM 6
#define COL_RSS 7
#define COL_THR 5
#define COL_TIME 10

/* ------------------------------------------------------------------ */
/* Interactive terminal platform glue                                  */
/* ------------------------------------------------------------------ */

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
    *w = 100;
    *h = 30;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *w = ws.ws_col;
        *h = ws.ws_row;
    }
}

class Chtop {
    int delay_ms;
    int sort_key;
    int sort_desc;
    int tree;
    int filter_on;
    string<arena> filter;
    string<arena> user_filter;
    int limit;
    int selected;
    int scroll;
    int pause;
    int view; /* 0 = processes, 1 = threads */
    int thread_pid;
    int overlay; /* 0 none, 1 help, 2 sort, 3 signal, 4 confirm */
    int signal_choice;
    int kill_pid;
    int prompt_mode; /* 0 none, 1 filter */
    char prompt[64];
    int prompt_len;
    string<arena> msg;
    uint32_t msg_until;
    int nprocs;
    vector<Proc, arena> procs;
    vector<Proc, arena> prev_procs;
    int nprev;
    SysStats sys;
    SysStats prev_sys;
    int have_prev_sys;
    vector<int, arena> vis;
    vector<int, arena> vdepth;
    int nvis;
    vector<ThreadInfo, arena> threads;
    vector<PrevThreadCpu, arena> prev_threads;
    int nprev_threads;
    int nthr;
    int thr_sel;
    uint64_t last_scan_ns;
    uint64_t prev_scan_ns;
    int interactive;
    int quit;
    Screen screen;
    UserCache users;
    int key_state;
    int key_param;
    Platform platform;

    Chtop() {
        this->delay_ms = 0;
        this->sort_key = 0;
        this->sort_desc = 0;
        this->tree = 0;
        this->filter_on = 0;
        this->limit = 0;
        this->selected = 0;
        this->scroll = 0;
        this->pause = 0;
        this->view = 0;
        this->thread_pid = 0;
        this->overlay = 0;
        this->signal_choice = 0;
        this->kill_pid = 0;
        this->prompt_mode = 0;
        this->prompt[0] = '\0';
        this->prompt_len = 0;
        this->msg_until = 0;
        this->nprocs = 0;
        this->nprev = 0;
        this->have_prev_sys = 0;
        this->nvis = 0;
        this->nprev_threads = 0;
        this->nthr = 0;
        this->thr_sel = 0;
        this->last_scan_ns = 0;
        this->prev_scan_ns = 0;
        this->interactive = 0;
        this->quit = 0;
        this->key_state = 0;
        this->key_param = 0;
        this->sys = SysStats();
        this->prev_sys = SysStats();
        this->screen = Screen();
        this->users = UserCache();
        this->platform = Platform();
    }

    void drop(void) {
        this->procs.drop();
        this->prev_procs.drop();
        this->vis.drop();
        this->vdepth.drop();
        this->threads.drop();
        this->prev_threads.drop();
        this->filter.drop();
        this->user_filter.drop();
        this->msg.drop();
        this->screen.drop();
        this->users.drop();
        this->platform.drop();
    }

    void set_filter_text(const char *text) {
        size_t n = strlen(text);
        if (n > 63)
            n = 63;
        this->filter.clear();
        for (size_t i = 0; i < n; i++)
            this->filter.push(text[i]);
    }

    void set_user_filter_text(const char *text) {
        size_t n = strlen(text);
        if (n > 31)
            n = 31;
        this->user_filter.clear();
        for (size_t i = 0; i < n; i++)
            this->user_filter.push(text[i]);
    }

    void message(const char *fmt, ...) {
        char tmp[160];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(tmp, sizeof tmp, fmt, ap);
        va_end(ap);
        this->msg.clear();
        size_t n = strlen(tmp);
        if (n > 159)
            n = 159;
        for (size_t i = 0; i < n; i++)
            this->msg.push(tmp[i]);
        this->msg_until = chtop_now_ms() + 2500;
    }

    int prev_cpu_ns(int pid, uint64_t *prev_ns) {
        for (size_t i = 0; i < this->prev_procs.length(); i++) {
            Proc q = this->prev_procs.at(i);
            if (q.pid == pid) {
                *prev_ns = q.cpu_ns;
                return 1;
            }
        }
        return 0;
    }

    int vis_pid(int index) {
        Proc p = this->procs.at((size_t)this->vis.at((size_t)index));
        return p.pid;
    }

    int vis_depth_at(int index) {
        return this->vdepth.at((size_t)index);
    }

    /* Build the visible list: filter, sort, then (optionally) tree order. */
    void build_visible(void) {
        int i;
        int n = 0;
        vector<int, arena> idx;
        vector<int, arena> emitted;
        vector<int, arena> stack_pos;
        vector<int, arena> stack_depth;
        vector<int, arena> order;
        vector<int, arena> depth;
        for (i = 0; i < this->nprocs; i++) {
            Proc p = this->procs.at((size_t)i);
            if (p.matches(this->filter_on ? this->filter.c_str() : "", this->user_filter.c_str())) {
                idx.push(i);
                n++;
            }
        }
        if (!this->tree) {
            int k;
            for (k = 1; k < n; k++) {
                int cur = idx.at((size_t)k);
                int j = k - 1;
                while (j >= 0) {
                    Proc a = this->procs.at((size_t)idx.at((size_t)j));
                    Proc b = this->procs.at((size_t)cur);
                    int c = a.compare(b, this->sort_key);
                    if (this->sort_desc)
                        c = -c;
                    if (c > 0) {
                        idx.set((size_t)(j + 1), idx.at((size_t)j));
                        j--;
                    } else {
                        break;
                    }
                }
                idx.set((size_t)(j + 1), cur);
            }
            this->nvis = n;
            this->vis.clear();
            this->vdepth.clear();
            for (i = 0; i < n; i++) {
                this->vis.push(idx.at((size_t)i));
                this->vdepth.push(0);
            }
        } else {
        /* tree order: sort by pid, then DFS from roots with children in pid order */
        {
            int k;
            for (k = 1; k < n; k++) {
                int cur = idx.at((size_t)k);
                int j = k - 1;
                Proc cp = this->procs.at((size_t)cur);
                while (j >= 0) {
                    Proc jp = this->procs.at((size_t)idx.at((size_t)j));
                    if (jp.pid > cp.pid) {
                        idx.set((size_t)(j + 1), idx.at((size_t)j));
                        j--;
                    } else {
                        break;
                    }
                }
                idx.set((size_t)(j + 1), cur);
            }
            int sp = 0;
            int out = 0;
            int base_depth = 0;
            for (i = 0; i < n; i++)
                emitted.push(0);
            for (k = n - 1; k >= 0; k--) {
                int pidx = idx.at((size_t)k);
                Proc pp = this->procs.at((size_t)pidx);
                int ppid = pp.ppid;
                int has_parent = 0;
                if (ppid != pp.pid) {
                    for (int q = 0; q < n; q++) {
                        int qi = idx.at((size_t)q);
                        Proc qp = this->procs.at((size_t)qi);
                        if (qi != pidx && qp.pid == ppid) {
                            has_parent = 1;
                            break;
                        }
                    }
                }
                if (!has_parent && sp < STACK_MAX) {
                    if (sp < (int)stack_pos.length()) {
                        stack_pos.set((size_t)sp, k);
                        stack_depth.set((size_t)sp, base_depth);
                    } else {
                        stack_pos.push(k);
                        stack_depth.push(base_depth);
                    }
                    sp++;
                }
            }
            while (sp > 0 && out < MAX_PROCS) {
                sp--;
                int pos = stack_pos.at((size_t)sp);
                int d = stack_depth.at((size_t)sp);
                if (emitted.at((size_t)pos) != 0)
                    continue;
                emitted.set((size_t)pos, 1);
                order.push(idx.at((size_t)pos));
                depth.push(d);
                out++;
                Proc my = this->procs.at((size_t)idx.at((size_t)pos));
                int mypid = my.pid;
                for (k = n - 1; k >= 0; k--) {
                    int kpidx = idx.at((size_t)k);
                    Proc kp = this->procs.at((size_t)kpidx);
                    if (emitted.at((size_t)k) == 0 && k != pos && kp.ppid == mypid &&
                        sp < STACK_MAX) {
                        if (sp < (int)stack_pos.length()) {
                            stack_pos.set((size_t)sp, k);
                            stack_depth.set((size_t)sp, d + 1);
                        } else {
                            stack_pos.push(k);
                            stack_depth.push(d + 1);
                        }
                        sp++;
                    }
                }
            }
            for (k = 0; k < n && out < MAX_PROCS; k++) {
                if (emitted.at((size_t)k) == 0) {
                    order.push(idx.at((size_t)k));
                    depth.push(0);
                    out++;
                }
            }
            this->nvis = out;
            this->vis.clear();
            this->vdepth.clear();
            for (i = 0; i < out; i++) {
                this->vis.push(order.at((size_t)i));
                this->vdepth.push(depth.at((size_t)i));
            }
        }
        }
        idx.drop();
        emitted.drop();
        stack_pos.drop();
        stack_depth.drop();
        order.drop();
        depth.drop();
    }

    void scan_threads(int pid) {
        platform_scan_threads(&this->platform, &this->threads, &this->nthr, &this->prev_threads,
                              &this->nprev_threads, this->prev_scan_ns, pid);
    }

    void scan_full(void) {
        SysStats scan;
        platform_scan_system(&this->platform, &scan);
        platform_scan_procs(&this->platform, &this->procs, &this->nprocs, &this->prev_procs,
                            &this->users, this->prev_scan_ns, &scan);
        this->sys = scan;
        int i;
        for (i = 0; i < this->nprocs; i++) {
            Proc p = this->procs.at((size_t)i);
            p.mem_pct = this->sys.mem_total_kb > 0
                            ? (double)p.rss_kb * 100.0 / (double)this->sys.mem_total_kb
                            : 0.0;
            this->procs.set((size_t)i, p);
        }
        int sel_pid = -1;
        if (this->selected >= 0 && this->selected < this->nvis)
            sel_pid = this->vis_pid(this->selected);
        this->prev_procs.clear();
        for (i = 0; i < this->nprocs && i < MAX_PROCS; i++)
            this->prev_procs.push(this->procs.at((size_t)i));
        this->nprev = this->nprocs;
        this->prev_scan_ns = chtop_now_ns();
        this->build_visible();
        int found = -1;
        if (sel_pid >= 0) {
            for (i = 0; i < this->nvis; i++) {
                if (this->vis_pid(i) == sel_pid) {
                    found = i;
                    break;
                }
            }
        }
        if (found >= 0) {
            this->selected = found;
        } else if (this->selected >= this->nvis) {
            this->selected = this->nvis > 0 ? this->nvis - 1 : 0;
        }
        if (this->selected < 0)
            this->selected = 0;
        if (this->view == 1) {
            if (this->selected < this->nvis)
                this->thread_pid = this->vis_pid(this->selected);
            this->scan_threads(this->thread_pid);
            if (this->thr_sel >= this->nthr)
                this->thr_sel = this->nthr > 0 ? this->nthr - 1 : 0;
        }
        this->last_scan_ns = chtop_now_ns();
    }

/* ------------------------------------------------------------------ */
/* Rendering                                                           */
/* ------------------------------------------------------------------ */

    void render_header_bars(void) {
        int w = this->screen.w;
        char line[512];
        char up[32];
        fmt_uptime(this->sys.uptime_s, up, sizeof up);
        snprintf(line, sizeof line,
                 " chtop %s  load %.2f %.2f %.2f  cpu %.1f%% (%d cores)  mem %.1fG/%.1fG  up %s ",
                 CHTOP_VERSION, this->sys.load[0], this->sys.load[1], this->sys.load[2],
                 this->sys.cpu_pct, this->sys.ncores,
                 (double)this->sys.mem_used_kb / (1024.0 * 1024.0),
                 (double)this->sys.mem_total_kb / (1024.0 * 1024.0), up);
        this->screen.fill(0, 0, w, 1, (uint32_t)' ', 0, 4, ATTR_BOLD);
        this->screen.text(0, 0, w, line, 0, 4, ATTR_BOLD);

        const char *sort_arrow = this->sort_desc ? "\xE2\x96\xBC" : "\xE2\x96\xB2";
        if (this->tree)
            sort_arrow = "tree";
        snprintf(line, sizeof line,
                 " tasks: %d, %d threads, %d running, %d zombie  |  sort: %s %s  |  delay: "
                 "%.1fs%s%s%s",
                 this->sys.nproc, this->sys.nthreads, this->sys.nrunning, this->sys.nzombie,
                 this->tree ? "pid" : sort_key_name(this->sort_key), sort_arrow,
                 (double)this->delay_ms / 1000.0, this->pause ? "  [PAUSED]" : "",
                 this->filter_on ? "  filter: " : "",
                 this->filter_on ? this->filter.c_str() : "");
        this->screen.fill(0, 1, w, 1, (uint32_t)' ', 15, 2, 0);
        this->screen.text(0, 1, w, line, 15, 2, 0);
    }

    void render_proc_header(void) {
        int w = this->screen.w;
        int x = 1;
        int fg = 7;
        uint8_t at = ATTR_BOLD;
        const char *arrow = this->sort_desc ? "\xE2\x96\xBC" : "\xE2\x96\xB2";
        this->screen.fill(0, 2, w, 1, (uint32_t)' ', fg, 8, ATTR_BOLD);
        if (this->tree) {
            this->screen.col(x, 2, COL_PID, "PID", 1, fg, 8, at);
            x += COL_PID;
            this->screen.col(x, 2, COL_USER, " USER", 0, fg, 8, at);
            x += COL_USER;
            this->screen.col(x, 2, COL_STATE, "STATE", 0, fg, 8, at);
            x += COL_STATE;
            this->screen.col(x, 2, COL_CPU, "CPU%", 1, fg, 8, at);
            x += COL_CPU;
            this->screen.col(x, 2, COL_MEM, "MEM%", 1, fg, 8, at);
            x += COL_MEM;
            this->screen.col(x, 2, COL_RSS, "RSS", 1, fg, 8, at);
            x += COL_RSS;
            this->screen.col(x, 2, COL_THR, "THR", 1, fg, 8, at);
            x += COL_THR;
            this->screen.col(x, 2, COL_TIME, "TIME+", 1, fg, 8, at);
            x += COL_TIME;
            this->screen.col(x, 2, w - x, "COMMAND (tree, by pid)", 0, fg, 8, at);
            return;
        }
        if (this->sort_key == SORT_PID)
            this->screen.col(x, 2, COL_PID, this->sort_desc ? "PID\xE2\x96\xBC" : "PID\xE2\x96\xB2",
                             1, fg, 8, at);
        else
            this->screen.col(x, 2, COL_PID, "PID", 1, fg, 8, at);
        x += COL_PID;
        if (this->sort_key == SORT_USER)
            this->screen.col(x, 2, COL_USER,
                             this->sort_desc ? " USER\xE2\x96\xBC" : " USER\xE2\x96\xB2", 0, fg, 8,
                             at);
        else
            this->screen.col(x, 2, COL_USER, " USER", 0, fg, 8, at);
        x += COL_USER;
        if (this->sort_key == SORT_STATE)
            this->screen.col(x, 2, COL_STATE,
                             this->sort_desc ? "STATE\xE2\x96\xBC" : "STATE\xE2\x96\xB2", 0, fg, 8,
                             at);
        else
            this->screen.col(x, 2, COL_STATE, "STATE", 0, fg, 8, at);
        x += COL_STATE;
        if (this->sort_key == SORT_CPU)
            this->screen.col(x, 2, COL_CPU, this->sort_desc ? "CPU%\xE2\x96\xBC" : "CPU%\xE2\x96\xB2",
                             1, fg, 8, at);
        else
            this->screen.col(x, 2, COL_CPU, "CPU%", 1, fg, 8, at);
        x += COL_CPU;
        if (this->sort_key == SORT_MEM)
            this->screen.col(x, 2, COL_MEM, this->sort_desc ? "MEM%\xE2\x96\xBC" : "MEM%\xE2\x96\xB2",
                             1, fg, 8, at);
        else
            this->screen.col(x, 2, COL_MEM, "MEM%", 1, fg, 8, at);
        x += COL_MEM;
        this->screen.col(x, 2, COL_RSS, "RSS", 1, fg, 8, at);
        x += COL_RSS;
        if (this->sort_key == SORT_THREADS)
            this->screen.col(x, 2, COL_THR, this->sort_desc ? "THR\xE2\x96\xBC" : "THR\xE2\x96\xB2", 1,
                             fg, 8, at);
        else
            this->screen.col(x, 2, COL_THR, "THR", 1, fg, 8, at);
        x += COL_THR;
        if (this->sort_key == SORT_TIME)
            this->screen.col(x, 2, COL_TIME,
                             this->sort_desc ? "TIME+\xE2\x96\xBC" : "TIME+\xE2\x96\xB2", 1, fg, 8,
                             at);
        else
            this->screen.col(x, 2, COL_TIME, "TIME+", 1, fg, 8, at);
        x += COL_TIME;
        if (this->sort_key == SORT_NAME)
            this->screen.col(x, 2, w - x,
                             this->sort_desc ? "COMMAND\xE2\x96\xBC" : "COMMAND\xE2\x96\xB2", 0, fg,
                             8, at);
        else
            this->screen.col(x, 2, w - x, "COMMAND", 0, fg, 8, at);
        (void)arrow;
    }

    void render_proc_rows(int top, int bottom) {
        int rows = bottom - top + 1;
        int i;
        if (this->selected < this->scroll)
            this->scroll = this->selected;
        if (this->selected >= this->scroll + rows)
            this->scroll = this->selected - rows + 1;
        if (this->scroll < 0)
            this->scroll = 0;
        for (i = 0; i < rows; i++) {
            int v = this->scroll + i;
            int y = top + i;
            if (v >= this->nvis)
                break;
            if (this->limit > 0 && v >= this->limit)
                break;
            Proc p = this->procs.at((size_t)this->vis.at((size_t)v));
            int sel = v == this->selected;
            int bg = sel ? 4 : -1;
            int fg = sel ? 15 : -1;
            uint8_t at = sel ? ATTR_BOLD : 0;
            char num[32];
            int x = 1;
            this->screen.fill(0, y, this->screen.w, 1, (uint32_t)' ', fg, bg, at);
            snprintf(num, sizeof num, "%d", p.pid);
            this->screen.col(x, y, COL_PID, num, 1, fg, bg, at);
            x += COL_PID;
            {
                char ubuf[40];
                snprintf(ubuf, sizeof ubuf, " %s", p.user);
                this->screen.col(x, y, COL_USER, ubuf, 0, fg, bg, at);
            }
            x += COL_USER;
            this->screen.col(x, y, COL_STATE, state_label(p.state), 0, fg, bg, at);
            x += COL_STATE;
            snprintf(num, sizeof num, "%.1f", p.cpu_pct);
            this->screen.col(x, y, COL_CPU, num, 1, sel ? fg : cpu_color(p.cpu_pct), bg, at);
            x += COL_CPU;
            snprintf(num, sizeof num, "%.1f", p.mem_pct);
            this->screen.col(x, y, COL_MEM, num, 1, fg, bg, at);
            x += COL_MEM;
            fmt_bytes(p.rss_kb, num, sizeof num);
            this->screen.col(x, y, COL_RSS, num, 1, fg, bg, at);
            x += COL_RSS;
            snprintf(num, sizeof num, "%d", p.threads);
            this->screen.col(x, y, COL_THR, num, 1, fg, bg, at);
            x += COL_THR;
            fmt_cpu(p.cpu_ns, num, sizeof num);
            this->screen.col(x, y, COL_TIME, num, 1, fg, bg, at);
            x += COL_TIME;
            char cmd[160];
            if (this->tree) {
                int d = this->vdepth.at((size_t)v);
                int k;
                int pos = 0;
                if (d > 16)
                    d = 16;
                for (k = 0; k < d && pos < 60; k++) {
                    cmd[pos++] = ' ';
                    cmd[pos++] = ' ';
                }
                if (d > 0 && pos < 60) {
                    cmd[pos++] = '|';
                    cmd[pos++] = '-';
                    cmd[pos++] = ' ';
                }
                cmd[pos] = '\0';
                snprintf(cmd + pos, sizeof cmd - (size_t)pos, "%s", p.comm);
            } else {
                snprintf(cmd, sizeof cmd, "%s", p.comm);
            }
            this->screen.col(x, y, this->screen.w - x, cmd, 0, fg, bg, at);
        }
        if (this->nvis == 0)
            this->screen.text(2, top, this->screen.w - 4, "(no processes match the filter)", 3, -1,
                              0);
    }

    void render_thread_rows(int top, int bottom) {
        int rows = bottom - top + 1;
        int i;
        char num[32];
        for (i = 0; i < this->nthr && i < rows; i++) {
            ThreadInfo t = this->threads.at((size_t)i);
            int sel = i == this->thr_sel;
            int bg = sel ? 4 : -1;
            int fg = sel ? 15 : -1;
            uint8_t at = sel ? ATTR_BOLD : 0;
            this->screen.fill(0, top + i, this->screen.w, 1, (uint32_t)' ', fg, bg, at);
            snprintf(num, sizeof num, "%llu", (unsigned long long)t.tid);
            this->screen.col(0, top + i, 10, num, 1, fg, bg, at);
            this->screen.col(10, top + i, 10, state_label(t.state), 0, fg, bg, at);
            snprintf(num, sizeof num, "%.1f", t.cpu_pct);
            this->screen.col(20, top + i, 8, num, 1, sel ? fg : cpu_color(t.cpu_pct), bg, at);
            fmt_cpu(t.cpu_ns, num, sizeof num);
            this->screen.col(28, top + i, 12, num, 1, fg, bg, at);
            this->screen.col(40, top + i, this->screen.w - 40, t.name, 0, fg, bg, at);
        }
        if (this->nthr == 0)
            this->screen.text(2, top, this->screen.w - 4, "(no threads reported for this process)",
                              3, -1, 0);
        if (this->nthr > rows) {
            snprintf(num, sizeof num, "%d threads (showing %d)", this->nthr, rows);
            this->screen.text(2, bottom, this->screen.w - 4, num, 3, -1, 0);
        }
    }

    void render_help_box(void) {
        static const char *lines[] = {
            "  Arrow keys / j    move selection            PgUp/PgDn  page",
            "  Home/End, g/G     jump to top / bottom      Space      pause updates",
            "  s                 sort menu (1-8, r reverses)",
            "  t                 toggle process tree view",
            "  f                 filter by command / user (Esc cancels)",
            "  c                 clear the filter",
            "  k                 signal menu (SIGTERM, SIGKILL, SIGHUP, ...)",
            "  T                 thread view of the selected process (T again to return)",
            "  + / -             faster / slower refresh delay",
            "  h                 this help                        q  quit",
            "",
            "  Non-interactive:  chtop --snapshot [--json] [--sort "
            "cpu|mem|pid|threads|name|user|state|time]",
            "                    [--tree] [--filter TEXT] [--user USER] [--limit N] [--width W "
            "--height H]",
            "                    chtop --threads PID     chtop --send-signal SIG PID",
            (const char *)0};
        int bw = 92;
        int bh = 19;
        if (bw > this->screen.w - 4)
            bw = this->screen.w - 4;
        if (bh > this->screen.h - 4)
            bh = this->screen.h - 4;
        int bx = (this->screen.w - bw) / 2;
        int by = (this->screen.h - bh) / 2;
        this->screen.box(bx, by, bw, bh, 6, 0);
        this->screen.text(bx + 2, by, bw - 4, " chtop help — interactive process monitor ", 6, 0,
                          ATTR_BOLD);
        int i;
        for (i = 0; lines[i] != (const char *)0 && by + 2 + i < by + bh - 1; i++)
            this->screen.text(bx + 2, by + 2 + i, bw - 4, lines[i], 15, 0, 0);
    }

    void render_sort_box(void) {
        static const char *items[] = {"cpu", "mem",      "pid",  "threads",
                                      "name", "user", "state", "time"};
        int bw = 36;
        int bh = 13;
        int bx = (this->screen.w - bw) / 2;
        int by = (this->screen.h - bh) / 2;
        this->screen.box(bx, by, bw, bh, 6, 0);
        this->screen.text(bx + 2, by, bw - 4, " sort by (1-8, r reverse) ", 6, 0, ATTR_BOLD);
        int i;
        for (i = 0; i < 8; i++) {
            char line[64];
            snprintf(line, sizeof line, " %d  %-8s %s", i + 1, items[i],
                     this->sort_key == i ? "<- current" : "");
            this->screen.text(bx + 2, by + 2 + i, bw - 4, line, this->sort_key == i ? 11 : 15, 0,
                              this->sort_key == i ? ATTR_BOLD : 0);
        }
        this->screen.text(bx + 2, by + bh - 2, bw - 4, " Esc closes", 8, 0, 0);
    }

    void render_signal_box(void) {
        static const char *sigs[] = {"SIGTERM", "SIGKILL", "SIGHUP",
                                     "SIGINT",  "SIGSTOP", "SIGCONT"};
        int bw = 44;
        int bh = 13;
        int bx = (this->screen.w - bw) / 2;
        int by = (this->screen.h - bh) / 2;
        this->screen.box(bx, by, bw, bh, 6, 0);
        if (this->overlay == 4) {
            char line[128];
            int idx = this->signal_choice - 1;
            this->screen.text(bx + 2, by, bw - 4, " confirm signal ", 6, 0, ATTR_BOLD);
            if (idx < 0)
                idx = 0;
            if (idx > 5)
                idx = 5;
            snprintf(line, sizeof line, " Send %s to PID %d ?", sigs[idx], this->kill_pid);
            this->screen.text(bx + 2, by + 3, bw - 4, line, 15, 0, ATTR_BOLD);
            this->screen.text(bx + 2, by + 5, bw - 4, " y = send     n / Esc = cancel", 15, 0, 0);
            return;
        }
        this->screen.text(bx + 2, by, bw - 4, " send signal ", 6, 0, ATTR_BOLD);
        int i;
        for (i = 0; i < 6; i++) {
            char line[64];
            snprintf(line, sizeof line, " %d  %s", i + 1, sigs[i]);
            this->screen.text(bx + 2, by + 2 + i, bw - 4, line, 15, 0, 0);
        }
        this->screen.text(bx + 2, by + bh - 2, bw - 4, " Esc cancels", 8, 0, 0);
    }

    void render_screen(void) {
        int w = this->screen.w;
        int h = this->screen.h;
        this->render_header_bars();
        if (this->view == 1) {
            char line[160];
            this->screen.fill(0, 2, w, 1, (uint32_t)' ', 7, 8, ATTR_BOLD);
            this->screen.col(0, 2, 10, "TID", 1, 7, 8, ATTR_BOLD);
            this->screen.col(10, 2, 10, "STATE", 0, 7, 8, ATTR_BOLD);
            this->screen.col(20, 2, 8, "CPU%", 1, 7, 8, ATTR_BOLD);
            this->screen.col(28, 2, 12, "TIME+", 1, 7, 8, ATTR_BOLD);
            snprintf(line, sizeof line, "THREADS of PID %d", this->thread_pid);
            this->screen.col(40, 2, w - 40, line, 0, 7, 8, ATTR_BOLD);
            this->render_thread_rows(3, h - 2);
        } else {
            this->render_proc_header();
            this->render_proc_rows(3, h - 2);
        }
        char foot[256];
        if (this->prompt_mode == 1) {
            snprintf(foot, sizeof foot, " filter: %s_", this->prompt);
            this->screen.fill(0, h - 1, w, 1, (uint32_t)' ', 15, 4, 0);
            this->screen.text(0, h - 1, w, foot, 15, 4, 0);
        } else if (this->msg.length() > 0 && (int32_t)(this->msg_until - chtop_now_ms()) > 0) {
            this->screen.fill(0, h - 1, w, 1, (uint32_t)' ', 15, 1, ATTR_BOLD);
            this->screen.text(1, h - 1, w - 2, this->msg.c_str(), 15, 1, ATTR_BOLD);
        } else {
            const char *hint =
                this->view == 1
                    ? " T/Back  return to processes | Up/Down move | q quit"
                    : " h Help  s Sort  t Tree  f Filter  c Clear  k Kill  T Threads  +/- "
                      "Delay  q Quit";
            this->screen.fill(0, h - 1, w, 1, (uint32_t)' ', 0, 7, 0);
            this->screen.text(0, h - 1, w, hint, 0, 7, 0);
        }
        if (this->overlay == 1)
            this->render_help_box();
        else if (this->overlay == 2)
            this->render_sort_box();
        else if (this->overlay == 3 || this->overlay == 4)
            this->render_signal_box();
    }

/* ------------------------------------------------------------------ */
/* JSON and plain-text reports                                         */
/* ------------------------------------------------------------------ */

    void print_json(void) {
        int i;
        printf("{\n");
        printf("  \"tool\": \"chtop\",\n");
        printf("  \"version\": \"%s\",\n", CHTOP_VERSION);
        printf("  \"system\": {\n");
        printf("    \"load\": [%.2f, %.2f, %.2f],\n", this->sys.load[0], this->sys.load[1],
               this->sys.load[2]);
        printf("    \"cpu_pct\": %.2f,\n", this->sys.cpu_pct);
        printf("    \"ncores\": %d,\n", this->sys.ncores);
        printf("    \"mem_total_kb\": %llu,\n", (unsigned long long)this->sys.mem_total_kb);
        printf("    \"mem_used_kb\": %llu,\n", (unsigned long long)this->sys.mem_used_kb);
        printf("    \"mem_avail_kb\": %llu,\n", (unsigned long long)this->sys.mem_avail_kb);
        printf("    \"uptime_s\": %llu,\n", (unsigned long long)this->sys.uptime_s);
        printf("    \"nproc\": %d,\n", this->sys.nproc);
        printf("    \"nthreads\": %d,\n", this->sys.nthreads);
        printf("    \"nrunning\": %d,\n", this->sys.nrunning);
        printf("    \"nzombie\": %d\n", this->sys.nzombie);
        printf("  },\n");
        printf("  \"processes\": [\n");
        int printed = 0;
        for (i = 0; i < this->nvis; i++) {
            if (this->limit > 0 && i >= this->limit)
                break;
            Proc p = this->procs.at((size_t)this->vis.at((size_t)i));
            printf("    {\"pid\": %d, \"ppid\": %d, \"user\": ", p.pid, p.ppid);
            json_str(stdout, p.user);
            printf(", \"comm\": ");
            json_str(stdout, p.comm);
            printf(", \"state\": \"%c\", \"state_label\": ", p.state);
            json_str(stdout, state_label(p.state));
            printf(", \"cpu_pct\": %.2f, \"mem_pct\": %.3f, \"rss_kb\": %llu, \"vsz_kb\": %llu, "
                   "\"threads\": %d, \"cpu_ns\": %llu, \"depth\": %d}%s\n",
                   p.cpu_pct, p.mem_pct, (unsigned long long)p.rss_kb,
                   (unsigned long long)p.vsz_kb, p.threads, (unsigned long long)p.cpu_ns,
                   this->tree ? this->vdepth.at((size_t)i) : 0,
                   i + 1 < this->nvis && (this->limit <= 0 || i + 1 < this->limit) ? "," : "");
            printed++;
        }
        (void)printed;
        printf("  ]\n}\n");
    }

    void print_json_threads(int pid) {
        int i;
        printf("{\n  \"tool\": \"chtop\",\n  \"version\": \"%s\",\n  \"pid\": %d,\n  \"threads\": "
               "[\n",
               CHTOP_VERSION, pid);
        for (i = 0; i < this->nthr; i++) {
            ThreadInfo t = this->threads.at((size_t)i);
            printf("    {\"tid\": %llu, \"name\": ", (unsigned long long)t.tid);
            json_str(stdout, t.name);
            printf(", \"state\": \"%c\", \"cpu_pct\": %.2f, \"cpu_ns\": %llu}%s\n", t.state,
                   t.cpu_pct, (unsigned long long)t.cpu_ns, i + 1 < this->nthr ? "," : "");
        }
        printf("  ]\n}\n");
    }

    void print_threads_plain(int pid, const char *comm) {
        int i;
        printf("Threads of PID %d (%s) — %d threads\n", pid, comm, this->nthr);
        printf("%10s  %-8s %6s  %12s  %s\n", "TID", "STATE", "CPU%", "TIME+", "NAME");
        for (i = 0; i < this->nthr; i++) {
            ThreadInfo t = this->threads.at((size_t)i);
            char cpu[32];
            fmt_cpu(t.cpu_ns, cpu, sizeof cpu);
            printf("%10llu  %-8s %6.1f  %12s  %s\n", (unsigned long long)t.tid,
                   state_label(t.state), t.cpu_pct, cpu, t.name);
        }
    }

/* ------------------------------------------------------------------ */
/* Interactive terminal loop                                           */
/* ------------------------------------------------------------------ */

    void send_signal_to_pid(int pid, int sig) {
        char sname[16];
        signal_name_from_number(sig, sname, sizeof sname);
        if (kill(pid, sig) == 0) {
            this->message("sent %s to PID %d", sname, pid);
        } else {
            this->message("kill(%d, %s) failed: %s", pid, sname, strerror(errno));
        }
    }

    void sel_move(int delta) {
        if (this->view == 1) {
            this->thr_sel += delta;
            if (this->thr_sel < 0)
                this->thr_sel = 0;
            if (this->thr_sel > this->nthr - 1)
                this->thr_sel = this->nthr > 0 ? this->nthr - 1 : 0;
            return;
        }
        this->selected += delta;
        if (this->selected < 0)
            this->selected = 0;
        if (this->selected > this->nvis - 1)
            this->selected = this->nvis > 0 ? this->nvis - 1 : 0;
    }

    void handle_key(const unsigned char *buf, int n) {
        static const int sig_choices[6] = {SIGTERM, SIGKILL, SIGHUP, SIGINT, SIGSTOP, SIGCONT};
        int i;
        for (i = 0; i < n; i++) {
            unsigned char b = buf[i];

            if (this->prompt_mode == 1) {
                if (b == '\r' || b == '\n') {
                    this->set_filter_text(this->prompt);
                    this->filter_on = this->filter.length() > 0;
                    this->prompt_mode = 0;
                    this->selected = 0;
                    this->scroll = 0;
                    this->build_visible();
                } else if (b == 0x1b) {
                    this->prompt_mode = 0;
                } else if (b == 0x7f || b == 0x08) {
                    if (this->prompt_len > 0) {
                        this->prompt_len--;
                        this->prompt[this->prompt_len] = '\0';
                    }
                } else if (b >= 0x20 && b < 0x7f &&
                           this->prompt_len < (int)sizeof(this->prompt) - 1) {
                    this->prompt[this->prompt_len++] = (char)b;
                    this->prompt[this->prompt_len] = '\0';
                }
                continue;
            }

            if (this->overlay != 0) {
                if (this->overlay == 1) {
                    this->overlay = 0;
                } else if (this->overlay == 2) {
                    if (b == 0x1b) {
                        this->overlay = 0;
                    } else if (b >= '1' && b <= '8') {
                        this->sort_key = (int)(b - '1');
                        this->sort_desc = 0;
                        this->tree = 0;
                        this->overlay = 0;
                        this->selected = 0;
                        this->build_visible();
                    } else if (b == 'r' || b == 'R') {
                        this->sort_desc = !this->sort_desc;
                        this->tree = 0;
                        this->overlay = 0;
                        this->selected = 0;
                        this->build_visible();
                    }
                } else if (this->overlay == 3) {
                    if (b == 0x1b) {
                        this->overlay = 0;
                    } else if (b >= '1' && b <= '6') {
                        this->signal_choice = (int)(b - '0');
                        this->overlay = 4;
                    }
                } else if (this->overlay == 4) {
                    if (b == 'y' || b == 'Y') {
                        int idx = this->signal_choice - 1;
                        if (idx >= 0 && idx < 6)
                            this->send_signal_to_pid(this->kill_pid, sig_choices[idx]);
                        this->overlay = 0;
                    } else {
                        this->overlay = 0;
                    }
                }
                continue;
            }

            /* decode common escape sequences */
            if (this->key_state == 1) {
                if (b == '[') {
                    this->key_state = 2;
                    this->key_param = 0;
                    continue;
                }
                if (b == 'O') {
                    this->key_state = 3;
                    continue;
                }
                this->key_state = 0;
                continue;
            }
            if (this->key_state == 2) {
                if (b >= '0' && b <= '9') {
                    this->key_param = this->key_param * 10 + (int)(b - '0');
                    this->key_state = 4;
                    continue;
                }
                this->key_state = 0;
                int page = this->screen.h - 6 > 1 ? this->screen.h - 6 : 1;
                if (b == 'A')
                    this->sel_move(-1);
                else if (b == 'B')
                    this->sel_move(1);
                else if (b == 'H')
                    this->sel_move(-100000);
                else if (b == 'F')
                    this->sel_move(100000);
                else if (b == '5')
                    this->sel_move(-page);
                else if (b == '6')
                    this->sel_move(page);
                continue;
            }
            if (this->key_state == 4) {
                if (b == '~') {
                    int page = this->screen.h - 6 > 1 ? this->screen.h - 6 : 1;
                    if (this->key_param == 5)
                        this->sel_move(-page);
                    else if (this->key_param == 6)
                        this->sel_move(page);
                    else if (this->key_param == 1 || this->key_param == 7)
                        this->sel_move(-100000);
                    else if (this->key_param == 4 || this->key_param == 8)
                        this->sel_move(100000);
                    else if (this->key_param == 11)
                        this->overlay = 1;
                } else if (b >= '0' && b <= '9') {
                    this->key_param = this->key_param * 10 + (int)(b - '0');
                    continue;
                }
                this->key_state = 0;
                continue;
            }
            if (this->key_state == 3) {
                if (b == 'P')
                    this->overlay = 1;
                else if (b == 'Q')
                    this->overlay = 2;
                this->key_state = 0;
                continue;
            }
            if (b == 0x1b) {
                this->key_state = 1;
                continue;
            }
            if (b == 0x03 || b == 'q') {
                this->quit = 1;
                continue;
            }
            int page = this->screen.h - 6 > 1 ? this->screen.h - 6 : 1;
            if (b == 'j')
                this->sel_move(1);
            else if (b == 'g')
                this->sel_move(-100000);
            else if (b == 'G')
                this->sel_move(100000);
            else if (b == 's') {
                this->overlay = 2;
            } else if (b == 't') {
                this->tree = !this->tree;
                this->selected = 0;
                this->build_visible();
                this->message("tree view %s", this->tree ? "on" : "off");
            } else if (b == 'f') {
                this->prompt_mode = 1;
                this->prompt_len = 0;
                this->prompt[0] = '\0';
            } else if (b == 'c') {
                this->filter_on = 0;
                this->filter.clear();
                this->selected = 0;
                this->build_visible();
                this->message("filter cleared");
            } else if (b == 'K' || b == 'k') {
                if (this->view == 1) {
                    if (this->selected < this->nvis) {
                        this->kill_pid = this->thread_pid;
                        this->signal_choice = 0;
                        this->overlay = 3;
                    }
                } else if (this->view == 0) {
                    if (this->selected < this->nvis) {
                        this->kill_pid = this->vis_pid(this->selected);
                        this->signal_choice = 0;
                        this->overlay = 3;
                    }
                }
            } else if (b == 'T') {
                if (this->view == 0) {
                    if (this->selected < this->nvis) {
                        this->thread_pid = this->vis_pid(this->selected);
                        this->view = 1;
                        this->thr_sel = 0;
                        this->scan_threads(this->thread_pid);
                        if (this->nthr > 1)
                            this->scan_threads(this->thread_pid);
                    }
                } else {
                    this->view = 0;
                }
            } else if (b == '+' || b == '=') {
                this->delay_ms -= 100;
                if (this->delay_ms < 100)
                    this->delay_ms = 100;
                this->message("update delay %.1fs", (double)this->delay_ms / 1000.0);
            } else if (b == '-' || b == '_') {
                this->delay_ms += 100;
                if (this->delay_ms > 10000)
                    this->delay_ms = 10000;
                this->message("update delay %.1fs", (double)this->delay_ms / 1000.0);
            } else if (b == ' ') {
                this->pause = !this->pause;
                this->message(this->pause ? "paused" : "resumed");
            } else if (b == 'h' || b == '?') {
                this->overlay = 1;
            } else if (b == 'r') {
                this->scan_full();
            } else if (b == 0x04) {
                this->sel_move(page);
            } else if (b == 0x15) {
                this->sel_move(-page);
            }
        }
    }

    int run_interactive(void) {
        TermGuard tg;
        if (tg.enter() != 0) {
            fprintf(stderr, "chtop: interactive mode needs a terminal (stdin/stdout); use "
                            "--snapshot for non-interactive output\n");
            return 1;
        }
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_winch;
        sigaction(SIGWINCH, &sa, (struct sigaction *)0);
        this->interactive = 1;
        this->scan_full();
        chtop_sleep_ms(40);
        this->scan_full();
        uint64_t next_scan = chtop_now_ns() + (uint64_t)this->delay_ms * 1000000ull;
        while (!this->quit) {
            if (g_winch) {
                g_winch = 0;
            }
            int w = 100;
            int h = 30;
            term_size(&w, &h);
            this->screen.begin(w, h);
            this->render_screen();
            this->screen.emit_ansi();
            uint64_t now = chtop_now_ns();
            int timeout_ms = 200;
            if (!this->pause) {
                if (next_scan <= now) {
                    timeout_ms = 0;
                } else {
                    uint64_t rem = (next_scan - now) / 1000000ull;
                    if (rem < (uint64_t)timeout_ms)
                        timeout_ms = (int)rem;
                }
            }
            struct pollfd pfd;
            pfd.fd = STDIN_FILENO;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int r = poll(&pfd, 1, timeout_ms);
            if (r > 0 && (pfd.revents & POLLIN)) {
                unsigned char buf[512];
                ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
                if (n > 0)
                    this->handle_key(buf, (int)n);
                else if (n == 0)
                    this->quit = 1;
            }
            if (!this->pause && chtop_now_ns() >= next_scan) {
                this->scan_full();
                next_scan = chtop_now_ns() + (uint64_t)this->delay_ms * 1000000ull;
            }
        }
        tg.drop();
        return 0;
    }

/* ------------------------------------------------------------------ */
/* Self-test and benchmark                                             */
/* ------------------------------------------------------------------ */

    int run_selftest(void) {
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

        char buf[64];
        fmt_bytes(512, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "512K") == 0, "format: 512 KiB -> 512K");
        fmt_bytes(2048, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "2.0M") == 0, "format: 2048 KiB -> 2.0M");
        fmt_bytes(3ull * 1024ull * 1024ull, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "3.0G") == 0, "format: 3 GiB -> 3.0G");

        fmt_uptime(90, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "1m") == 0, "format: uptime 90s -> 1m");
        fmt_uptime(3660, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "1h01m") == 0, "format: uptime 3660s -> 1h01m");
        fmt_uptime(90000, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "1d 1h00m") == 0, "format: uptime 90000s -> 1d 1h00m");

        fmt_cpu(0, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "0:00.00") == 0, "format: cpu time 0 -> 0:00.00");
        fmt_cpu(61500000000ull, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "1:01.50") == 0, "format: cpu time 61.5s -> 1:01.50");
        fmt_cpu(3661000000000ull, buf, sizeof buf);
        CT_CHECK(strcmp(buf, "1h01:01") == 0, "format: cpu time 3661s -> 1h01:01");

        CT_CHECK(strcmp(state_label('R'), "running") == 0, "state: R -> running");
        CT_CHECK(strcmp(state_label('Z'), "zombie") == 0, "state: Z -> zombie");
        CT_CHECK(strcmp(state_label('T'), "stopped") == 0, "state: T -> stopped");
        CT_CHECK(strcmp(state_label('X'), "other") == 0, "state: unknown -> other");

        CT_CHECK(sort_key_from_name("cpu") == SORT_CPU, "sort: name cpu");
        CT_CHECK(sort_key_from_name("mem") == SORT_MEM, "sort: name mem");
        CT_CHECK(sort_key_from_name("rss") == SORT_MEM, "sort: rss is an alias of mem");
        CT_CHECK(sort_key_from_name("nonsense") == -1, "sort: unknown key rejected");

        CT_CHECK(contains_ci("Sleep", "EEP") == 1, "filter: case-insensitive substring");
        CT_CHECK(contains_ci("sleep", "xyz") == 0, "filter: non-matching substring");
        CT_CHECK(contains_ci("sleep", "") == 1, "filter: empty pattern matches");

        CT_CHECK(signal_number_from_name("TERM") == SIGTERM, "signal: TERM");
        CT_CHECK(signal_number_from_name("SIGKILL") == SIGKILL, "signal: SIGKILL");
        CT_CHECK(signal_number_from_name("9") == 9, "signal: numeric");
        CT_CHECK(signal_number_from_name("BOGUS") == -1, "signal: unknown name rejected");

        json_escape_to("a\"b\\c\nd", buf, sizeof buf);
        CT_CHECK(strcmp(buf, "a\\\"b\\\\c\\nd") == 0, "json: escaping");

        /* linux /proc parsers */
        {
            const char *stat =
                "1234 (my proc) S 100 1234 1234 0 -1 4194304 0 0 0 0 11 12 0 0 20 0 7 0 999 123456 "
                "256";
            int ppid = 0;
            char state = '?';
            uint64_t ut = 0;
            uint64_t stt = 0;
            int nth = 0;
            uint64_t rss = 0;
            int rc = parse_proc_stat_line(stat, &ppid, &state, &ut, &stt, &nth, &rss);
            CT_CHECK(rc == 0 && ppid == 100, "linux: /proc stat ppid");
            CT_CHECK(state == 'S', "linux: /proc stat state");
            CT_CHECK(ut == 11 && stt == 12, "linux: /proc stat utime/stime");
            CT_CHECK(nth == 7 && rss == 256, "linux: /proc stat threads and rss");
            uint64_t mem = 0;
            CT_CHECK(parse_meminfo_line("MemTotal:       16384000 kB", &mem) == 0 &&
                         mem == 16384000ull,
                     "linux: /proc meminfo MemTotal");
            CT_CHECK(parse_meminfo_line("MemAvailable:    8192000 kB", &mem) == 0 &&
                         mem == 8192000ull,
                     "linux: /proc meminfo MemAvailable");
            CT_CHECK(parse_meminfo_line("Buffers: 1234 kB", &mem) == -1,
                     "linux: unrelated meminfo ignored");
        }

        /* sorting, filtering and tree ordering on synthetic processes */
        {
            this->nprocs = 4;
            this->sort_key = SORT_CPU;
            this->sort_desc = 1;
            struct {
                int pid;
                int ppid;
                const char *comm;
                double cpu;
                uint64_t rss;
                int thr;
            } sample[4] = {{1, 0, "init", 1.0, 100, 1},
                           {2, 1, "sleep", 50.0, 300, 2},
                           {3, 1, "sleep", 10.0, 500, 3},
                           {4, 2, "worker", 0.0, 50, 1}};
            for (int k = 0; k < 4; k++) {
                Proc p;
                p.pid = sample[k].pid;
                p.ppid = sample[k].ppid;
                snprintf(p.comm, sizeof p.comm, "%s", sample[k].comm);
                snprintf(p.user, sizeof p.user, "%s", "tester");
                p.cpu_pct = sample[k].cpu;
                p.rss_kb = sample[k].rss;
                p.threads = sample[k].thr;
                this->procs.push(p);
            }
            this->build_visible();
            CT_CHECK(this->nvis == 4 && this->vis_pid(0) == 2 && this->vis_pid(1) == 3 &&
                         this->vis_pid(3) == 4,
                     "sort: cpu descending puts the busiest process first");
            this->sort_key = SORT_PID;
            this->sort_desc = 0;
            this->build_visible();
            CT_CHECK(this->vis_pid(0) == 1 && this->vis_pid(3) == 4, "sort: pid ascending");
            this->sort_key = SORT_MEM;
            this->sort_desc = 1;
            this->build_visible();
            CT_CHECK(this->vis_pid(0) == 3, "sort: rss descending");
            this->sort_key = SORT_THREADS;
            this->sort_desc = 1;
            this->build_visible();
            CT_CHECK(this->vis_pid(0) == 3, "sort: threads descending");
            this->sort_key = SORT_NAME;
            this->sort_desc = 0;
            this->build_visible();
            CT_CHECK(this->vis_pid(0) == 1 && this->vis_pid(1) == 2 && this->vis_pid(2) == 3 &&
                         this->vis_pid(3) == 4,
                     "sort: name ascending with pid tie-break");

            this->filter_on = 1;
            this->set_filter_text("worker");
            this->build_visible();
            CT_CHECK(this->nvis == 1 && this->vis_pid(0) == 4, "filter: matches command text");
            this->set_filter_text("tester");
            this->build_visible();
            CT_CHECK(this->nvis == 4, "filter: matches user name");
            this->set_filter_text("3");
            this->build_visible();
            CT_CHECK(this->nvis == 1 && this->vis_pid(0) == 3, "filter: matches pid");
            this->filter_on = 0;

            this->tree = 1;
            this->build_visible();
            int order_ok = this->nvis == 4 && this->vis_pid(0) == 1 && this->vis_pid(1) == 2 &&
                           this->vis_pid(2) == 4 && this->vis_pid(3) == 3;
            CT_CHECK(order_ok, "tree: children follow their parent in pid order");
            CT_CHECK(this->vis_depth_at(0) == 0 && this->vis_depth_at(1) == 1 &&
                         this->vis_depth_at(2) == 2 && this->vis_depth_at(3) == 1,
                     "tree: depths reflect the parent chain");
        }

#undef CT_CHECK
        printf("selftest: %d/%d passed\n", total - fails, total);
        return fails == 0 ? 0 : 1;
    }

    int run_bench(void) {
        this->delay_ms = 1500;
        this->sort_key = SORT_CPU;
        this->sort_desc = 1;
        this->scan_full();
        chtop_sleep_ms(50);
        int n = 40;
        uint64_t t0 = chtop_now_ns();
        for (int i = 0; i < n; i++)
            this->scan_full();
        uint64_t dt = chtop_now_ns() - t0;
        printf("bench procs %d\n", this->nprocs);
        printf("bench scan_ms %.3f\n", (double)dt / 1000000.0 / (double)n);
        printf("bench threads %d\n", this->sys.nthreads);

        t0 = chtop_now_ns();
        int m = 200;
        for (int i = 0; i < m; i++)
            this->build_visible();
        dt = chtop_now_ns() - t0;
        printf("bench build_visible_ms %.3f\n", (double)dt / 1000000.0 / (double)m);

        this->view = 0;
        this->screen.begin(120, 40);
        this->render_screen();
        int frames = 200;
        size_t bytes = 0;
        t0 = chtop_now_ns();
        for (int i = 0; i < frames; i++)
            bytes += (size_t)this->screen.h * (size_t)this->screen.w * 6u;
        dt = chtop_now_ns() - t0;
        (void)bytes;
        /* measure actual ANSI serialisation to /dev/null */
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            FILE *saved = stdout;
            stdout = fdopen(devnull, "w");
            t0 = chtop_now_ns();
            for (int i = 0; i < frames; i++)
                this->screen.emit_ansi();
            fflush(stdout);
            dt = chtop_now_ns() - t0;
            fclose(stdout);
            stdout = saved;
        }
        printf("bench render_120x40_fps %.1f\n", (double)frames * 1000000000.0 / (double)dt);

        int tpid = (int)getpid();
        int best_threads = 0;
        for (int i = 0; i < this->nprocs; i++) {
            Proc p = this->procs.at((size_t)i);
            if (p.threads > best_threads) {
                best_threads = p.threads;
                tpid = p.pid;
            }
        }
        this->scan_threads(tpid);
        t0 = chtop_now_ns();
        for (int i = 0; i < 100; i++)
            this->scan_threads(tpid);
        dt = chtop_now_ns() - t0;
        printf("bench threads_scan_ms %.3f\n", (double)dt / 1000000.0 / 100.0);
        printf("bench scanned_threads %d\n", this->nthr);
        return 0;
    }
};

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void print_help(void) {
    printf("chtop %s — interactive process monitor in Modern C+\n\n", CHTOP_VERSION);
    printf("usage: chtop [options]\n\n");
    printf("interactive:\n");
    printf("  chtop                        live monitor (arrow keys, s sort, t tree, f filter,\n");
    printf("                               k kill/signal, T threads, +/- delay, space pause, h "
           "help, q quit)\n\n");
    printf("options:\n");
    printf("  -d, --delay SEC              refresh delay (default 1.5)\n");
    printf("  -s, --sort KEY               cpu | mem | pid | threads | name | user | state | "
           "time\n");
    printf("  -r, --reverse                reverse sort order\n");
    printf("  -t, --tree                   process tree view\n");
    printf("  -f, --filter TEXT            only show processes whose command/user/pid matches "
           "TEXT\n");
    printf("  -u, --user USER              only show processes owned by USER\n");
    printf("  -n, --limit N                limit the number of process rows\n");
    printf("      --snapshot               print one plain-text frame and exit\n");
    printf("      --frames N               with --snapshot: print N frames (live capture)\n");
    printf("      --json                   machine-readable JSON (with --snapshot / --threads)\n");
    printf("      --width W --height H     snapshot frame size (default 100x30)\n");
    printf("      --threads PID            list the threads of PID\n");
    printf("      --send-signal SIG PID    send a signal (TERM, KILL, HUP, INT, STOP, CONT, "
           "USR1, USR2)\n");
    printf("      --selftest               run the built-in unit tests\n");
    printf("      --bench                  run the micro-benchmarks\n");
    printf("      --version                print the version\n");
    printf("      --help                   this help\n\n");
    printf("backends:\n");
    printf("  macOS: libproc (proc_listallpids / proc_pidinfo) + Mach host_statistics\n");
    printf("  Linux: /proc (stat, status, comm, task, meminfo, loadavg, uptime)\n");
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    int snapshot = 0;
    int json = 0;
    int frames = 1;
    int width = 100;
    int height = 30;
    int threads_pid = -1;
    int have_send_signal = 0;
    CPLUS_NULLABLE const char *send_sig = (const char *)0;
    int send_pid = -1;
    int delay_ms = 1500;
    int sort_key = SORT_CPU;
    int sort_desc = 1;
    int tree = 0;
    const char *filter = "";
    const char *user_filter = "";
    int limit = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            print_help();
            return 0;
        } else if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) {
            printf("chtop %s (Modern C+, C+ 0.4.0-alpha)\n", CHTOP_VERSION);
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            Chtop selftest_app;
            int rc = selftest_app.run_selftest();
            selftest_app.drop();
            return rc;
        } else if (strcmp(a, "--bench") == 0) {
            Chtop bench_app;
            int rc = bench_app.run_bench();
            bench_app.drop();
            return rc;
        } else if (strcmp(a, "--sysinfo") == 0) {
            Chtop dbg;
            dbg.scan_full();
            printf("load=%.2f %.2f %.2f cpu=%.1f cores=%d mem_total=%llu used=%llu avail=%llu "
                   "up=%llu procs=%d\n",
                   dbg.sys.load[0], dbg.sys.load[1], dbg.sys.load[2], dbg.sys.cpu_pct,
                   dbg.sys.ncores, (unsigned long long)dbg.sys.mem_total_kb,
                   (unsigned long long)dbg.sys.mem_used_kb,
                   (unsigned long long)dbg.sys.mem_avail_kb,
                   (unsigned long long)dbg.sys.uptime_s, dbg.sys.nproc);
            for (int k = 0; k < 5 && k < dbg.nprocs; k++) {
                Proc p = dbg.procs.at((size_t)k);
                printf("proc pid=%d ppid=%d state=%c(%s) user=%s comm=%s thr=%d rss=%llu "
                       "cpu=%.1f\n",
                       p.pid, p.ppid, p.state, state_label(p.state), p.user, p.comm, p.threads,
                       (unsigned long long)p.rss_kb, p.cpu_pct);
            }
            dbg.drop();
            return 0;
        } else if (strcmp(a, "--snapshot") == 0) {
            snapshot = 1;
        } else if (strcmp(a, "--json") == 0) {
            json = 1;
        } else if ((strcmp(a, "--frames") == 0) && i + 1 < argc) {
            frames = atoi(argv[++i]);
            snapshot = 1;
        } else if ((strcmp(a, "--width") == 0) && i + 1 < argc) {
            width = atoi(argv[++i]);
        } else if ((strcmp(a, "--height") == 0) && i + 1 < argc) {
            height = atoi(argv[++i]);
        } else if ((strcmp(a, "--threads") == 0) && i + 1 < argc) {
            threads_pid = atoi(argv[++i]);
        } else if ((strcmp(a, "--send-signal") == 0) && i + 2 < argc) {
            have_send_signal = 1;
            send_sig = argv[++i];
            send_pid = atoi(argv[++i]);
        } else if ((strcmp(a, "-d") == 0 || strcmp(a, "--delay") == 0) && i + 1 < argc) {
            double secs = atof(argv[++i]);
            delay_ms = (int)(secs * 1000.0 + 0.5);
            if (delay_ms < 100)
                delay_ms = 100;
        } else if ((strcmp(a, "-s") == 0 || strcmp(a, "--sort") == 0) && i + 1 < argc) {
            sort_key = sort_key_from_name(argv[++i]);
            if (sort_key < 0) {
                fprintf(stderr, "chtop: invalid sort key '%s' (cpu, mem, pid, threads, name, "
                                "user, state, time)\n",
                        argv[i]);
                return 2;
            }
            sort_desc = (sort_key == SORT_CPU || sort_key == SORT_MEM ||
                         sort_key == SORT_THREADS || sort_key == SORT_TIME)
                            ? 1
                            : 0;
        } else if (strcmp(a, "-r") == 0 || strcmp(a, "--reverse") == 0) {
            sort_desc = !sort_desc;
        } else if (strcmp(a, "-t") == 0 || strcmp(a, "--tree") == 0) {
            tree = 1;
        } else if ((strcmp(a, "-f") == 0 || strcmp(a, "--filter") == 0) && i + 1 < argc) {
            filter = argv[++i];
        } else if ((strcmp(a, "-u") == 0 || strcmp(a, "--user") == 0) && i + 1 < argc) {
            user_filter = argv[++i];
        } else if ((strcmp(a, "-n") == 0 || strcmp(a, "--limit") == 0) && i + 1 < argc) {
            limit = atoi(argv[++i]);
            if (limit < 1)
                limit = 1;
        } else {
            fprintf(stderr, "chtop: unknown option %s (try --help)\n", a);
            return 2;
        }
    }

    if (have_send_signal) {
        int sig = signal_number_from_name(send_sig);
        if (sig < 0) {
            fprintf(stderr, "chtop: unknown signal '%s'\n", send_sig ? send_sig : "");
            return 2;
        }
        if (send_pid <= 0) {
            fprintf(stderr, "chtop: invalid pid %d\n", send_pid);
            return 2;
        }
        if (kill(send_pid, sig) != 0) {
            fprintf(stderr, "chtop: kill(%d, %d) failed: %s\n", send_pid, sig, strerror(errno));
            return 1;
        }
        char sname[16];
        signal_name_from_number(sig, sname, sizeof sname);
        if (json)
            printf("{\"tool\": \"chtop\", \"sent\": \"%s\", \"pid\": %d, \"ok\": true}\n", sname,
                   send_pid);
        else
            printf("sent %s to PID %d\n", sname, send_pid);
        return 0;
    }

    Chtop app;
    app.delay_ms = delay_ms;
    app.sort_key = sort_key;
    app.sort_desc = sort_desc;
    app.tree = tree;
    app.limit = limit;
    app.set_user_filter_text(user_filter);
    app.set_filter_text(filter);
    app.filter_on = app.filter.length() > 0;

    if (threads_pid >= 0) {
        if (threads_pid <= 0) {
            fprintf(stderr, "chtop: invalid pid %d\n", threads_pid);
            app.drop();
            return 2;
        }
        app.scan_full();
        chtop_sleep_ms(60);
        app.scan_threads(threads_pid);
        app.scan_threads(threads_pid);
        if (app.nthr == 0 && kill(threads_pid, 0) != 0) {
            fprintf(stderr, "chtop: no such process %d or no threads visible: %s\n", threads_pid,
                    strerror(errno));
            app.drop();
            return 1;
        }
        if (json) {
            app.print_json_threads(threads_pid);
        } else {
            char comm[64];
            comm[0] = '\0';
            for (int i = 0; i < app.nprocs; i++) {
                Proc p = app.procs.at((size_t)i);
                if (p.pid == threads_pid) {
                    snprintf(comm, sizeof comm, "%s", p.comm);
                    break;
                }
            }
            app.print_threads_plain(threads_pid, comm[0] ? comm : "?");
        }
        app.drop();
        return 0;
    }

    if (json && !snapshot) {
        app.scan_full();
        chtop_sleep_ms(40);
        app.scan_full();
        app.print_json();
        app.drop();
        return 0;
    }
    if (snapshot || json) {
        app.scan_full();
        if (frames > 1) {
            chtop_sleep_ms(delay_ms > 2000 ? 2000 : delay_ms);
            app.scan_full();
        }
        for (int f = 0; f < frames; f++) {
            if (frames > 1)
                printf("# frame %d\n", f);
            int w = width > 200 ? 200 : width;
            int h = height > 100 ? 100 : height;
            if (w < 20)
                w = 20;
            if (h < 8)
                h = 8;
            app.screen.begin(w, h);
            app.render_screen();
            app.screen.emit_text(stdout);
            if (f + 1 < frames) {
                chtop_sleep_ms(delay_ms);
                app.scan_full();
            }
        }
        app.drop();
        return 0;
    }

    int rc = app.run_interactive();
    app.drop();
    return rc;
}
