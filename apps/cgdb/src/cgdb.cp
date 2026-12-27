/* cgdb — a terminal debugger frontend for LLDB, written in Modern C+.
 *
 * The C+ frontend owns the CLI, the gdb-flavoured command language, a
 * full-screen terminal UI (source window, variables / stack / registers /
 * memory / breakpoints / disassembly panes, console + prompt) and a snapshot
 * mode for tests.  Debugging itself is delegated to an LLDB Python-API bridge
 * (src/lldb_bridge.py, embedded into the binary at build time) that the
 * frontend drives over a private JSON protocol.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "cjson.hp"
#include "backend.hp"
#include "bridge_embed.h"

#define CGDB_VERSION "1.0.0"
#define MAX_BPS 128
#define MAX_VARS 128
#define MAX_REGS 256
#define MAX_FRAMES 64
#define MAX_INSNS 256
#define MAX_SRC_LINES 200000
#define CONSOLE_MAX 400

enum {
    PANE_LOCALS = 0,
    PANE_STACK,
    PANE_REGISTERS,
    PANE_MEMORY,
    PANE_BREAKPOINTS,
    PANE_DISASM,
    PANE_HELP,
    PANE_COUNT
};

static const char *PANE_NAMES[PANE_COUNT] = {
    "locals", "stack", "registers", "memory", "breakpoints", "disassembly", "help"
};

typedef struct BpInfo {
    int id;
    int enabled;
    int one_shot;
    int hits;
    int loc_count;
    char file[512];
    int line;
    char func[128];
} BpInfo;

typedef struct VarRow {
    char name[128];
    char type[128];
    char value[256];
    char summary[256];
} VarRow;

typedef struct RegRow {
    char set[64];
    char name[32];
    char value[64];
} RegRow;

typedef struct FrameRow {
    int index;
    char func[128];
    char file[512];
    int line;
    char pc[32];
} FrameRow;

typedef struct InsnRow {
    char addr[32];
    char mnemonic[32];
    char operands[128];
} InsnRow;

typedef struct CmdResult {
    int ok;
    int prints_stop;
    int quit;
    SB text;
    SB output;
    JVal *data;
    char error[2048];
} CmdResult;

typedef struct App {
    Backend be;
    char lldb_bin[128];
    char program[1024];
    int jmode;
    int timeout_ms;
    int debug;
    /* stop state */
    char state[16];
    char reason[24];
    int proc_exit;
    int bp_id;
    int thread_id;
    int thread_count;
    char cur_file[1024];
    int cur_line;
    char cur_func[256];
    char cur_pc[32];
    int sel_frame;
    /* memory cache */
    int mem_valid;
    char mem_addr[32];
    int mem_size;
    unsigned char mem_bytes[4096];
    /* source cache */
    char src_path[1024];
    char **src_lines;
    int src_n;
    int src_cap;
    /* breakpoint cache */
    BpInfo bps[MAX_BPS];
    int nbps;
} App;

static volatile sig_atomic_t g_interrupted = 0;

static void on_interrupt(int sig) {
    (void)sig;
    g_interrupted = 1;
}

/* ---- small text helpers ------------------------------------------------- */

static const char *base_name(const char *path) {
    const char *slash;
    if (path == (const char *)0)
        return "";
    slash = strrchr(path, '/');
    return slash != (const char *)0 ? slash + 1 : path;
}

/* Number of bytes in the UTF-8 sequence starting at c. */
static int utf8_len(unsigned char c) {
    if (c < 0x80u)
        return 1;
    if ((c & 0xE0u) == 0xC0u)
        return 2;
    if ((c & 0xF0u) == 0xE0u)
        return 3;
    if ((c & 0xF8u) == 0xF0u)
        return 4;
    return 1;
}

/* Appends at most `width` display cells (one per codepoint) of `text`,
 * expanding tabs to 4-column stops and replacing control bytes with spaces. */
static void sb_put_clipped(SB *b, const char *text, int width) {
    const unsigned char *p = (const unsigned char *)(text == (const char *)0 ? "" : text);
    int col = 0;
    while (*p != '\0' && col < width) {
        if (*p == '\t') {
            int pad = 4 - (col % 4);
            while (pad-- > 0 && col < width) {
                sb_putc(b, ' ');
                col++;
            }
            p++;
            continue;
        }
        if (*p < 0x20u || *p == 0x7fu) {
            sb_putc(b, ' ');
            col++;
            p++;
            continue;
        }
        {
            int n = utf8_len(*p);
            int k;
            for (k = 0; k < n && p[k] != '\0'; k++)
                sb_putc(b, (char)p[k]);
            p += n;
            col++;
        }
    }
}

/* Display-cell width of a UTF-8 string (tabs count as 4). */
static int text_cells(const char *text) {
    const unsigned char *p = (const unsigned char *)(text == (const char *)0 ? "" : text);
    int col = 0;
    while (*p != '\0') {
        if (*p == '\t') {
            col += 4 - (col % 4);
            p++;
            continue;
        }
        p += utf8_len(*p);
        col++;
    }
    return col;
}

/* ---- result helpers ------------------------------------------------------ */

static void res_init(CmdResult *r) {
    memset(r, 0, sizeof(*r));
    r->ok = 1;
    sb_init(&r->text);
    sb_init(&r->output);
}

static void res_free(CmdResult *r) {
    sb_free(&r->text);
    sb_free(&r->output);
    if (r->data != (JVal *)0)
        jfree(r->data);
    r->data = (JVal *)0;
}

static void res_fail(CmdResult *r, const char *fmt, ...) {
    va_list ap;
    r->ok = 0;
    va_start(ap, fmt);
    vsnprintf(r->error, sizeof(r->error), fmt, ap);
    va_end(ap);
}

/* ---- app lifecycle ------------------------------------------------------- */

static void app_init(App *a) {
    memset(a, 0, sizeof(*a));
    a->be.pid = -1;
    a->be.wfd = -1;
    a->be.rfd = -1;
    a->be.out_fd = -1;
    snprintf(a->state, sizeof(a->state), "none");
    snprintf(a->reason, sizeof(a->reason), "none");
    snprintf(a->lldb_bin, sizeof(a->lldb_bin), "%s", "lldb");
    a->timeout_ms = 120000;
}

static void app_free_source(App *a) {
    int i;
    for (i = 0; i < a->src_n; i++) {
        if (a->src_lines[i] != (char *)0)
            stdlib_release(a->src_lines[i]);
    }
    if (a->src_lines != (char **)0)
        stdlib_release(a->src_lines);
    a->src_lines = (char **)0;
    a->src_n = 0;
    a->src_cap = 0;
    a->src_path[0] = '\0';
}

static void app_close(App *a) {
    backend_close(&a->be);
    app_free_source(a);
}

/* ---- source file cache --------------------------------------------------- */

static int source_push_line(App *a, const char *s, size_t n) {
    char *copy;
    if (a->src_n >= MAX_SRC_LINES)
        return 0;
    if (a->src_n >= a->src_cap) {
        int next = a->src_cap == 0 ? 128 : a->src_cap * 2;
        char **grown = (char **)stdlib_realloc(a->src_lines, (size_t)next * sizeof(char *));
        if (grown == (char **)0)
            return -1;
        a->src_lines = grown;
        a->src_cap = next;
    }
    copy = (char *)stdlib_alloc(n + 1u);
    if (copy == (char *)0)
        return -1;
    if (n > 0u)
        memcpy(copy, s, n);
    copy[n] = '\0';
    a->src_lines[a->src_n++] = copy;
    return 0;
}

static int app_load_source(App *a, const char *path) {
    int fd;
    char *data;
    size_t len = 0;
    size_t cap = 0;
    size_t i;
    if (path == (const char *)0 || path[0] == '\0')
        return -1;
    if (strcmp(a->src_path, path) == 0 && a->src_n > 0)
        return 0;
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    cap = 65536;
    data = (char *)stdlib_alloc(cap + 1u);
    if (data == (char *)0) {
        close(fd);
        return -1;
    }
    int grow_failed = 0;
    for (;;) {
        ssize_t n;
        if (len >= cap) {
            char *grown;
            if (cap >= 8u * 1024u * 1024u)
                break;
            cap *= 2u;
            grown = (char *)stdlib_realloc(data, cap + 1u);
            if (grown == (char *)0) {
                grow_failed = 1;
                break;
            }
            data = grown;
        }
        n = read(fd, data + len, cap - len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;
        len += (size_t)n;
    }
    close(fd);
    if (grow_failed) {
        stdlib_release(data);
        return -1;
    }
    data[len] = '\0';
    app_free_source(a);
    snprintf(a->src_path, sizeof(a->src_path), "%s", path);
    {
        size_t start = 0;
        for (i = 0; i <= len; i++) {
            if (i == len || data[i] == '\n') {
                size_t end = i;
                if (end > start && data[end - 1] == '\r')
                    end--;
                if (source_push_line(a, data + start, end - start) != 0)
                    break;
                start = i + 1;
            }
        }
    }
    stdlib_release(data);
    return 0;
}

/* ---- stop state ---------------------------------------------------------- */

static void app_apply_stop(App *a, JVal *stop) {
    JVal *frame;
    if (stop == (JVal *)0 || stop->type != J_OBJ)
        return;
    snprintf(a->state, sizeof(a->state), "%s", jstr(jget(stop, "state"), "none"));
    snprintf(a->reason, sizeof(a->reason), "%s", jstr(jget(stop, "reason"), "none"));
    a->proc_exit = jint(jget(stop, "exit_code"), 0);
    a->bp_id = jint(jget(stop, "bp_id"), 0);
    a->thread_id = jint(jget(stop, "thread"), 0);
    a->thread_count = jint(jget(stop, "threads"), 0);
    frame = jget(stop, "frame");
    if (frame != (JVal *)0 && frame->type == J_OBJ) {
        snprintf(a->cur_file, sizeof(a->cur_file), "%s", jstr(jget(frame, "file"), ""));
        a->cur_line = jint(jget(frame, "line"), 0);
        snprintf(a->cur_func, sizeof(a->cur_func), "%s", jstr(jget(frame, "func"), "??"));
        snprintf(a->cur_pc, sizeof(a->cur_pc), "%s", jstr(jget(frame, "pc"), ""));
    } else if (strcmp(a->state, "stopped") != 0) {
        a->cur_file[0] = '\0';
        a->cur_line = 0;
        a->cur_func[0] = '\0';
        a->cur_pc[0] = '\0';
    }
    if (strcmp(a->state, "stopped") == 0)
        a->sel_frame = 0;
}

/* Formats the current stop as a single human-readable line. */
static void app_stop_line(App *a, SB *b) {
    const char *base = base_name(a->cur_file);
    if (strcmp(a->state, "stopped") == 0) {
        if (a->cur_file[0] != '\0' && a->cur_line > 0)
            sb_printf(b, "Stopped at %s:%d in %s", base, a->cur_line, a->cur_func);
        else if (a->cur_file[0] != '\0')
            sb_printf(b, "Stopped in %s", a->cur_func);
        else
            sb_printf(b, "Stopped in %s (pc %s)", a->cur_func, a->cur_pc);
        if (strcmp(a->reason, "breakpoint") == 0) {
            if (a->bp_id > 0)
                sb_printf(b, " (breakpoint %d)", a->bp_id);
            else
                sb_puts(b, " (breakpoint)");
        } else if (strcmp(a->reason, "watchpoint") == 0) {
            sb_puts(b, " (watchpoint)");
        } else if (strcmp(a->reason, "step") == 0) {
            sb_puts(b, " (step)");
        } else if (strcmp(a->reason, "signal") == 0) {
            sb_puts(b, " (signal)");
        } else if (strcmp(a->reason, "exception") == 0) {
            sb_puts(b, " (exception)");
        } else {
            sb_printf(b, " (%s)", a->reason);
        }
    } else if (strcmp(a->state, "exited") == 0) {
        sb_printf(b, "Program exited with code %d", a->proc_exit);
    } else if (strcmp(a->state, "crashed") == 0) {
        sb_puts(b, "Program crashed (signal)");
    } else {
        sb_puts(b, "No process running.");
    }
}

/* Short state for the header bar / status command. */
static void app_state_short(App *a, SB *b) {
    if (strcmp(a->state, "stopped") == 0) {
        if (a->cur_file[0] != '\0' && a->cur_line > 0)
            sb_printf(b, "stopped at %s:%d in %s", base_name(a->cur_file), a->cur_line, a->cur_func);
        else
            sb_printf(b, "stopped in %s", a->cur_func);
        if (strcmp(a->reason, "breakpoint") == 0)
            sb_printf(b, " [breakpoint %d]", a->bp_id);
        else
            sb_printf(b, " [%s]", a->reason);
    } else if (strcmp(a->state, "exited") == 0) {
        sb_printf(b, "exited with code %d", a->proc_exit);
    } else if (strcmp(a->state, "crashed") == 0) {
        sb_puts(b, "crashed");
    } else {
        sb_puts(b, "not started");
    }
}

/* Sends a prepared request; takes the response's "data" on success.  On
 * failure fills r->error and returns -1. */
static int app_exchange_impl(App *a, SB *req, CmdResult *r) {
    JVal *resp = (JVal *)0;
    char err[512];
    sb_putc(req, '}');
    if (backend_send(&a->be, sb_cstr(req), &resp, a->timeout_ms, err, sizeof(err)) != 0) {
        res_fail(r, "%s", err);
        return -1;
    }
    app_apply_stop(a, jget(resp, "stop"));
    if (!jbool(jget(resp, "ok"), 0)) {
        res_fail(r, "%s", jstr(jget(resp, "error"), "backend error"));
        jfree(resp);
        return -1;
    }
    r->data = jtake(resp, "data");
    jfree(resp);
    return 0;
}

#define app_exchange(a, req, out_ptr, r)     ((app_exchange_impl((a), (req), (r)) == 0) ? ((*(out_ptr) = (r)->data), 0) : -1)

/* ---- breakpoint helpers -------------------------------------------------- */

static void app_parse_bps(App *a, JVal *arr) {
    int i;
    int n = jcount(arr);
    a->nbps = 0;
    for (i = 0; i < n && a->nbps < MAX_BPS; i++) {
        JVal *bp = jidx(arr, i);
        BpInfo *info = &a->bps[a->nbps];
        JVal *locs;
        memset(info, 0, sizeof(*info));
        info->id = jint(jget(bp, "id"), 0);
        info->enabled = jbool(jget(bp, "enabled"), 1);
        info->one_shot = jbool(jget(bp, "one_shot"), 0);
        info->hits = jint(jget(bp, "hits"), 0);
        info->loc_count = jint(jget(bp, "location_count"), 0);
        locs = jget(bp, "locations");
        if (jcount(locs) > 0) {
            JVal *loc = jidx(locs, 0);
            snprintf(info->file, sizeof(info->file), "%s", jstr(jget(loc, "file"), ""));
            info->line = jint(jget(loc, "line"), 0);
            snprintf(info->func, sizeof(info->func), "%s", jstr(jget(loc, "func"), ""));
        }
        a->nbps++;
    }
}

static int app_parse_bp(App *a, JVal *bp, CmdResult *r) {
    BpInfo *info = &a->bps[a->nbps];
    JVal *locs = jget(bp, "locations");
    (void)r;
    if (a->nbps >= MAX_BPS)
        return -1;
    memset(info, 0, sizeof(*info));
    info->id = jint(jget(bp, "id"), 0);
    info->enabled = jbool(jget(bp, "enabled"), 1);
    info->one_shot = jbool(jget(bp, "one_shot"), 0);
    info->hits = jint(jget(bp, "hits"), 0);
    info->loc_count = jint(jget(bp, "location_count"), 0);
    if (jcount(locs) > 0) {
        JVal *loc = jidx(locs, 0);
        snprintf(info->file, sizeof(info->file), "%s", jstr(jget(loc, "file"), ""));
        info->line = jint(jget(loc, "line"), 0);
        snprintf(info->func, sizeof(info->func), "%s", jstr(jget(loc, "func"), ""));
    }
    a->nbps++;
    return 0;
}

static int app_find_bp_at(App *a, const char *file, int line, int *bp_id) {
    int i;
    const char *want = base_name(file);
    for (i = 0; i < a->nbps; i++) {
        if (a->bps[i].line == line && strcmp(base_name(a->bps[i].file), want) == 0) {
            if (bp_id != (int *)0)
                *bp_id = a->bps[i].id;
            return 1;
        }
    }
    return 0;
}

static int app_refresh_bps(App *a, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    CmdResult tmp;
    (void)r;
    res_init(&tmp);
    sb_init(&req);
    backend_request(&a->be, &req, "breakpoints");
    if (app_exchange(a, &req, &data, &tmp) != 0) {
        sb_free(&req);
        res_free(&tmp);
        return -1;
    }
    app_parse_bps(a, jget(data, "breakpoints"));
    sb_free(&req);
    res_free(&tmp);
    return 0;
}

/* ---- command helpers ----------------------------------------------------- */

static void split_command(const char *line, char *name, size_t nsz, const char **rest) {
    const char *p = line;
    size_t i = 0;
    while (*p == ' ' || *p == '\t')
        p++;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '=' && i + 1u < nsz) {
        name[i++] = (char)tolower((unsigned char)*p);
        p++;
    }
    name[i] = '\0';
    while (*p == ' ' || *p == '\t')
        p++;
    *rest = p;
}

static void trim_inplace(char *s) {
    size_t n;
    char *start = s;
    while (*start == ' ' || *start == '\t')
        start++;
    if (start != s)
        memmove(s, start, strlen(start) + 1u);
    n = strlen(s);
    while (n > 0u && (s[n - 1u] == ' ' || s[n - 1u] == '\t' || s[n - 1u] == '\r' || s[n - 1u] == '\n'))
        s[--n] = '\0';
}

static int parse_int_strict(const char *s, int *out) {
    char *end = (char *)s;
    long v;
    while (*s == ' ')
        s++;
    if (*s == '\0')
        return -1;
    errno = 0;
    v = strtol(s, &end, 0);
    if (errno != 0 || end == s)
        return -1;
    while (*end == ' ')
        end++;
    if (*end != '\0')
        return -1;
    *out = (int)v;
    return 0;
}

/* Splits a simple command-line into argv (handles double quotes and
 * backslash escapes); returns the count.  Caller frees each string via
 * argv_free(). */
static int argv_split(const char *text, char ***out_argv) {
    int cap = 8;
    int n = 0;
    char **argv = (char **)stdlib_alloc(sizeof(char *) * (size_t)cap);
    const char *p = text;
    if (argv == (char **)0)
        return 0;
    while (*p != '\0') {
        SB item;
        int quote = 0;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0')
            break;
        sb_init(&item);
        while (*p != '\0' && (quote || (*p != ' ' && *p != '\t'))) {
            if (*p == '"') {
                quote = !quote;
                p++;
                continue;
            }
            if (*p == '\\' && p[1] != '\0') {
                p++;
                sb_putc(&item, *p++);
                continue;
            }
            sb_putc(&item, *p++);
        }
        if (n >= cap) {
            char **grown;
            cap *= 2;
            grown = (char **)stdlib_realloc(argv, sizeof(char *) * (size_t)cap);
            if (grown == (char **)0) {
                sb_free(&item);
                break;
            }
            argv = grown;
        }
        argv[n++] = item.p != (char *)0 ? item.p : (char *)stdlib_alloc(1);
        if (argv[n - 1] != (char *)0 && item.p == (char *)0)
            argv[n - 1][0] = '\0';
    }
    *out_argv = argv;
    return n;
}

static void argv_free(char **argv, int n) {
    int i;
    for (i = 0; i < n; i++)
        if (argv[i] != (char *)0)
            stdlib_release(argv[i]);
    if (argv != (char **)0)
        stdlib_release(argv);
}

/* ---- hex dump + command formatting -------------------------------------- */

static void format_hexdump(SB *out, const char *addr_str, const unsigned char *bytes, int len) {
    unsigned long long base = 0;
    int row;
    if (addr_str != (const char *)0)
        base = strtoull(addr_str, (char **)0, 0);
    for (row = 0; row < len; row += 16) {
        int i;
        int n = len - row < 16 ? len - row : 16;
        sb_printf(out, "0x%llx: ", base + (unsigned long long)row);
        for (i = 0; i < 16; i++) {
            if (i < n)
                sb_printf(out, "%02x ", bytes[row + i]);
            else
                sb_puts(out, "   ");
            if (i == 7)
                sb_putc(out, ' ');
        }
        sb_putc(out, ' ');
        sb_putc(out, '|');
        for (i = 0; i < n; i++) {
            unsigned char c = bytes[row + i];
            sb_putc(out, (c >= 0x20u && c < 0x7fu) ? (char)c : '.');
        }
        sb_puts(out, "|\n");
    }
}

static int hex_decode(const char *hex, unsigned char *out, int max) {
    size_t n = strlen(hex);
    size_t i;
    if (n % 2u != 0u || (int)(n / 2u) > max)
        return -1;
    for (i = 0; i < n / 2u; i++) {
        int hi = -1, lo = -1;
        char a = hex[i * 2u];
        char b = hex[i * 2u + 1u];
        if (a >= '0' && a <= '9') hi = a - '0';
        else if (a >= 'a' && a <= 'f') hi = a - 'a' + 10;
        else if (a >= 'A' && a <= 'F') hi = a - 'A' + 10;
        if (b >= '0' && b <= '9') lo = b - '0';
        else if (b >= 'a' && b <= 'f') lo = b - 'a' + 10;
        else if (b >= 'A' && b <= 'F') lo = b - 'A' + 10;
        if (hi < 0 || lo < 0)
            return -1;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return (int)(n / 2u);
}

static void format_variable(SB *out, JVal *v) {
    const char *value = jstr(jget(v, "value"), "");
    const char *summary = jstr(jget(v, "summary"), "");
    const char *type = jstr(jget(v, "type"), "");
    sb_printf(out, "%s = ", jstr(jget(v, "name"), "?"));
    if (value[0] != '\0' || summary[0] == '\0')
        sb_puts(out, value);
    if (summary[0] != '\0') {
        if (value[0] != '\0' && strcmp(value, summary) != 0)
            sb_putc(out, ' ');
        sb_puts(out, summary);
    }
    if (type[0] != '\0')
        sb_printf(out, " (%s)", type);
    sb_putc(out, '\n');
}

static void format_breakpoint_line(SB *out, BpInfo *bp) {
    if (bp->loc_count > 0 && bp->line > 0) {
        if (bp->func[0] != '\0')
            sb_printf(out, "%s:%d in %s", base_name(bp->file), bp->line, bp->func);
        else
            sb_printf(out, "%s:%d", base_name(bp->file), bp->line);
    } else {
        sb_puts(out, "(pending)");
    }
}

static void help_text(SB *out) {
    sb_puts(out,
        "Commands:\n"
        "  break <func|file:line|*addr>    set a breakpoint (alias b)\n"
        "  tbreak <spec>                   one-shot breakpoint\n"
        "  delete <id> | delete all        remove breakpoint(s) (alias d)\n"
        "  enable <id> / disable <id>      toggle a breakpoint\n"
        "  breakpoints                     list breakpoints (info breakpoints)\n"
        "  run [args...]                   start or restart the program (alias r)\n"
        "  continue                        resume until next breakpoint (alias c)\n"
        "  next                            step over (alias n)\n"
        "  step                            step into (alias s)\n"
        "  finish                          step out of the current frame (alias fin)\n"
        "  kill                            kill the running program\n"
        "  locals | args                   list local variables / arguments\n"
        "  print <expr>                    evaluate an expression (alias p)\n"
        "  set <var> = <expr>              assign to a variable\n"
        "  backtrace                       show the call stack (alias bt)\n"
        "  frame <n>                       select a stack frame (alias f)\n"
        "  registers                       list CPU registers (alias reg)\n"
        "  register <name>                 show one register\n"
        "  memory <addr|&var> [n] [unit]   dump memory: unit = bytes|words|qwords (alias x)\n"
        "  disassemble [func]              show instructions (alias disas)\n"
        "  threads                         list threads (info threads)\n"
        "  list [file:line|line] [count]   show source around a line\n"
        "  status                          show debugger and process state\n"
        "  help                            this text\n"
        "  quit                            quit cgdb (alias q)\n"
        "\n"
        "TUI keys: s step, n next, f finish, c continue, r run, b breakpoint at cursor,\n"
        "          B clear breakpoints, j/k/arrows scroll, PgUp/PgDn page, g/G top/bottom,\n"
        "          1-6 / Tab switch the side pane, : command prompt, ? help, q quit.\n");
}

/* ---- command dispatcher -------------------------------------------------- */

static void cmd_break(App *a, const char *rest, int one_shot, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    BpInfo info;
    if (rest[0] == '\0') {
        res_fail(r, "usage: %s <function|file:line|*address>", one_shot ? "tbreak" : "break");
        return;
    }
    sb_init(&req);
    backend_request(&a->be, &req, "break");
    sb_puts(&req, ",\"target\":");
    sb_json_str(&req, rest);
    sb_printf(&req, ",\"one_shot\":%s", one_shot ? "true" : "false");
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    memset(&info, 0, sizeof(info));
    info.id = jint(jget(data, "id"), 0);
    info.enabled = jbool(jget(data, "enabled"), 1);
    info.one_shot = jbool(jget(data, "one_shot"), 0);
    info.hits = jint(jget(data, "hits"), 0);
    info.loc_count = jint(jget(data, "location_count"), 0);
    if (jcount(jget(data, "locations")) > 0) {
        JVal *loc = jidx(jget(data, "locations"), 0);
        snprintf(info.file, sizeof(info.file), "%s", jstr(jget(loc, "file"), ""));
        info.line = jint(jget(loc, "line"), 0);
        snprintf(info.func, sizeof(info.func), "%s", jstr(jget(loc, "func"), ""));
    }
    if (info.loc_count > 0 && info.line > 0) {
        if (info.loc_count > 1)
            sb_printf(&r->text, "Breakpoint %d at %s:%d in %s (%d locations)%s\n", info.id,
                      base_name(info.file), info.line, info.func, info.loc_count,
                      info.one_shot ? " [one-shot]" : "");
        else
            sb_printf(&r->text, "Breakpoint %d at %s:%d in %s%s\n", info.id,
                      base_name(info.file), info.line, info.func,
                      info.one_shot ? " [one-shot]" : "");
    } else {
        sb_printf(&r->text, "Breakpoint %d is pending (no code location resolved yet)\n", info.id);
    }
    (void)app_refresh_bps(a, r);
}

static void cmd_delete(App *a, const char *rest, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    int id = 0;
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s", rest);
    trim_inplace(tmp);
    if (tmp[0] == '\0') {
        res_fail(r, "usage: delete <id>|all");
        return;
    }
    sb_init(&req);
    backend_request(&a->be, &req, "delete");
    if (strcmp(tmp, "all") == 0) {
        sb_puts(&req, ",\"all\":true");
    } else if (parse_int_strict(tmp, &id) == 0 && id > 0) {
        sb_printf(&req, ",\"bp\":%d", id);
    } else {
        sb_free(&req);
        res_fail(r, "usage: delete <id>|all (got '%s')", tmp);
        return;
    }
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    if (strcmp(tmp, "all") == 0)
        sb_puts(&r->text, "Deleted all breakpoints.\n");
    else
        sb_printf(&r->text, "Deleted breakpoint %d.\n", id);
    (void)app_refresh_bps(a, r);
}

static void cmd_toggle_bp(App *a, const char *rest, int on, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    int id = 0;
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s", rest);
    trim_inplace(tmp);
    if (parse_int_strict(tmp, &id) != 0 || id <= 0) {
        res_fail(r, "usage: %s <id>", on ? "enable" : "disable");
        return;
    }
    sb_init(&req);
    backend_request(&a->be, &req, "enable");
    sb_printf(&req, ",\"bp\":%d,\"on\":%s", id, on ? "true" : "false");
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    sb_printf(&r->text, "Breakpoint %d %s.\n", id, on ? "enabled" : "disabled");
    (void)app_refresh_bps(a, r);
}

static void cmd_breakpoints(App *a, CmdResult *r) {
    int i;
    JVal *data = (JVal *)0;
    SB req;
    sb_init(&req);
    backend_request(&a->be, &req, "breakpoints");
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    app_parse_bps(a, jget(data, "breakpoints"));
    if (a->nbps == 0) {
        sb_puts(&r->text, "No breakpoints.\n");
        return;
    }
    sb_puts(&r->text, "Num  Type        Disp  Enb  Hits  Where\n");
    for (i = 0; i < a->nbps; i++) {
        BpInfo *bp = &a->bps[i];
        sb_printf(&r->text, "%-4d %-11s %-5s %-4s %-5d ", bp->id, "breakpoint",
                  bp->one_shot ? "del" : "keep", bp->enabled ? "yes" : "no", bp->hits);
        format_breakpoint_line(&r->text, bp);
        sb_putc(&r->text, '\n');
    }
}

static void cmd_run(App *a, const char *rest, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    CPLUS_NULLABLE char **args = nullptr;
    int nargs = 0;
    int i;
    if (rest[0] != '\0')
        nargs = argv_split(rest, &args);
    sb_init(&req);
    backend_request(&a->be, &req, "run");
    if (nargs > 0 && args != (char **)0) {
        sb_puts(&req, ",\"args\":[");
        for (i = 0; i < nargs; i++) {
            char *arg = args[i];
            if (i > 0)
                sb_putc(&req, ',');
            sb_json_str(&req, arg != (char *)0 ? arg : "");
        }
        sb_putc(&req, ']');
    }
    if (args != (char **)0)
        argv_free(args, nargs);
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    a->be.out_offset = 0;
    r->data = (JVal *)0;
    jfree(data);
    r->prints_stop = 1;
    (void)app_refresh_bps(a, r);
}

static void cmd_exec_control(App *a, const char *op, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    sb_init(&req);
    backend_request(&a->be, &req, op);
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    if (strcmp(op, "kill") == 0) {
        sb_puts(&r->text, "Killed the process.\n");
    } else {
        r->prints_stop = 1;
    }
    if (strcmp(op, "continue") == 0 || strcmp(op, "next") == 0 ||
        strcmp(op, "step") == 0 || strcmp(op, "finish") == 0) {
        r->data = data;
        app_parse_bps(a, jget(data, "breakpoints_tmp"));
    } else {
        jfree(data);
    }
}

static void cmd_vars(App *a, const char *op, int only_args, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    int i, n;
    sb_init(&req);
    backend_request(&a->be, &req, op);
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    n = jcount(jget(data, "variables"));
    if (n == 0) {
        sb_printf(&r->text, "%s\n", only_args ? "No arguments." : "No locals.");
        return;
    }
    for (i = 0; i < n; i++)
        format_variable(&r->text, jidx(jget(data, "variables"), i));
}

static void cmd_print(App *a, const char *rest, int is_set, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    char expr[1024];
    sb_init(&req);
    backend_request(&a->be, &req, "print");
    sb_puts(&req, ",\"expr\":");
    sb_json_str(&req, rest);
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    snprintf(expr, sizeof(expr), "%s", rest);
    trim_inplace(expr);
    if (is_set) {
        char *eq = strchr(expr, '=');
        if (eq != (char *)0) {
            *eq = '\0';
            trim_inplace(expr);
        }
        sb_printf(&r->text, "%s = %s", expr, jstr(jget(data, "value"), ""));
        if (jstr(jget(data, "type"), "")[0] != '\0')
            sb_printf(&r->text, " (%s)", jstr(jget(data, "type"), ""));
        sb_putc(&r->text, '\n');
    } else {
        sb_printf(&r->text, "%s = %s", jstr(jget(data, "name"), "$"), jstr(jget(data, "value"), ""));
        if (jstr(jget(data, "summary"), "")[0] != '\0') {
            if (jstr(jget(data, "value"), "")[0] != '\0')
                sb_putc(&r->text, ' ');
            sb_puts(&r->text, jstr(jget(data, "summary"), ""));
        }
        if (jstr(jget(data, "type"), "")[0] != '\0')
            sb_printf(&r->text, " (%s)", jstr(jget(data, "type"), ""));
        sb_putc(&r->text, '\n');
    }
    (void)a;
}

static void cmd_backtrace(App *a, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    int i, n;
    sb_init(&req);
    backend_request(&a->be, &req, "backtrace");
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    a->sel_frame = jint(jget(data, "selected"), 0);
    n = jcount(jget(data, "frames"));
    for (i = 0; i < n; i++) {
        JVal *f = jidx(jget(data, "frames"), i);
        int idx = jint(jget(f, "index"), i);
        const char *file = jstr(jget(f, "file"), "");
        int line = jint(jget(f, "line"), 0);
        sb_printf(&r->text, "%s#%d  %s", idx == a->sel_frame ? "> " : "  ", idx,
                  jstr(jget(f, "func"), "??"));
        if (file[0] != '\0' && line > 0)
            sb_printf(&r->text, " at %s:%d", base_name(file), line);
        sb_printf(&r->text, " (pc %s)\n", jstr(jget(f, "pc"), "?"));
    }
    if (n == 0)
        sb_puts(&r->text, "No stack frames.\n");
}

static void cmd_frame(App *a, const char *rest, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    int idx = 0;
    if (parse_int_strict(rest, &idx) != 0 || idx < 0) {
        res_fail(r, "usage: frame <n>");
        return;
    }
    sb_init(&req);
    backend_request(&a->be, &req, "frame");
    sb_printf(&req, ",\"index\":%d", idx);
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    a->sel_frame = idx;
    {
        JVal *f = jget(data, "frame");
        sb_printf(&r->text, "Switched to frame %d: %s", idx, jstr(jget(f, "func"), "??"));
        if (jstr(jget(f, "file"), "")[0] != '\0' && jint(jget(f, "line"), 0) > 0)
            sb_printf(&r->text, " at %s:%d", base_name(jstr(jget(f, "file"), "")), jint(jget(f, "line"), 0));
        sb_putc(&r->text, '\n');
    }
}

static void cmd_registers(App *a, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    int i, n;
    sb_init(&req);
    backend_request(&a->be, &req, "registers");
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    n = jcount(jget(data, "registers"));
    if (n == 0) {
        sb_puts(&r->text, "No registers available.\n");
        return;
    }
    for (i = 0; i < n; i++) {
        JVal *reg = jidx(jget(data, "registers"), i);
        sb_printf(&r->text, "%-5s = %s\n", jstr(jget(reg, "name"), "?"), jstr(jget(reg, "value"), ""));
    }
}

static void cmd_register(App *a, const char *rest, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    char name[64];
    snprintf(name, sizeof(name), "%s", rest);
    trim_inplace(name);
    if (name[0] == '\0') {
        res_fail(r, "usage: register <name>");
        return;
    }
    sb_init(&req);
    backend_request(&a->be, &req, "register");
    sb_puts(&req, ",\"name\":");
    sb_json_str(&req, name);
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    sb_printf(&r->text, "%s = %s\n", jstr(jget(data, "name"), name), jstr(jget(data, "value"), ""));
}

static void cmd_memory(App *a, const char *rest, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    char work[512];
    char *addr;
    CPLUS_NULLABLE char *count_s;
    CPLUS_NULLABLE char *unit;
    int count = 16;
    const char *unit_name = "bytes";
    int decoded;
    snprintf(work, sizeof(work), "%s", rest);
    addr = work;
    while (*addr == ' ')
        addr++;
    count_s = strchr(addr, ' ');
    if (count_s != (char *)0) {
        *count_s++ = '\0';
        while (*count_s == ' ')
            count_s++;
        unit = strchr(count_s, ' ');
        if (unit != (char *)0) {
            *unit++ = '\0';
            while (*unit == ' ')
                unit++;
            trim_inplace(unit);
        }
        trim_inplace(count_s);
    } else {
        count_s = nullptr;
        unit = nullptr;
    }
    trim_inplace(addr);
    if (addr[0] == '\0') {
        res_fail(r, "usage: memory <address|&variable> [count] [bytes|words|qwords]");
        return;
    }
    if (count_s != (char *)0 && count_s[0] != '\0') {
        if (parse_int_strict(count_s, &count) != 0 || count <= 0) {
            res_fail(r, "bad count '%s' (expected a positive integer)", count_s);
            return;
        }
    }
    if (unit != (char *)0 && unit[0] != '\0') {
        if (strcmp(unit, "bytes") == 0 || strcmp(unit, "b") == 0) unit_name = "bytes";
        else if (strcmp(unit, "words") == 0 || strcmp(unit, "w") == 0) unit_name = "words";
        else if (strcmp(unit, "qwords") == 0 || strcmp(unit, "g") == 0 || strcmp(unit, "giant") == 0) unit_name = "qwords";
        else {
            res_fail(r, "bad unit '%s' (use bytes, words or qwords)", unit);
            return;
        }
    }
    sb_init(&req);
    backend_request(&a->be, &req, "memory");
    sb_puts(&req, ",\"addr\":");
    sb_json_str(&req, addr);
    sb_printf(&req, ",\"count\":%d,\"unit\":", count);
    sb_json_str(&req, unit_name);
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    decoded = hex_decode(jstr(jget(data, "hex"), ""), a->mem_bytes, (int)sizeof(a->mem_bytes));
    if (decoded >= 0) {
        a->mem_valid = 1;
        a->mem_size = decoded;
        snprintf(a->mem_addr, sizeof(a->mem_addr), "%s", jstr(jget(data, "addr"), "0x0"));
        format_hexdump(&r->text, a->mem_addr, a->mem_bytes, a->mem_size);
    }
}

static void cmd_disassemble(App *a, const char *rest, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    char func[256];
    int i, n;
    snprintf(func, sizeof(func), "%s", rest);
    trim_inplace(func);
    sb_init(&req);
    backend_request(&a->be, &req, "disassemble");
    if (func[0] != '\0') {
        sb_puts(&req, ",\"func\":");
        sb_json_str(&req, func);
    }
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    n = jcount(jget(data, "instructions"));
    for (i = 0; i < n; i++) {
        JVal *ins = jidx(jget(data, "instructions"), i);
        sb_printf(&r->text, "%s  %-8s %s\n", jstr(jget(ins, "addr"), "?"),
                  jstr(jget(ins, "mnemonic"), "?"), jstr(jget(ins, "operands"), ""));
    }
    if (n == 0)
        sb_puts(&r->text, "No instructions.\n");
}

static void cmd_threads(App *a, CmdResult *r) {
    SB req;
    JVal *data = (JVal *)0;
    int i, n;
    sb_init(&req);
    backend_request(&a->be, &req, "threads");
    if (app_exchange(a, &req, &data, r) != 0) {
        sb_free(&req);
        return;
    }
    sb_free(&req);
    r->data = data;
    n = jcount(jget(data, "threads"));
    for (i = 0; i < n; i++) {
        JVal *t = jidx(jget(data, "threads"), i);
        int idx = jint(jget(t, "index"), 0);
        JVal *f = jget(t, "frame");
        sb_printf(&r->text, "%s thread #%d (id %d) %s", idx == a->thread_id ? "*" : " ", idx,
                  jint(jget(t, "id"), 0), jstr(jget(f, "func"), "??"));
        if (jstr(jget(f, "file"), "")[0] != '\0')
            sb_printf(&r->text, " at %s:%d", base_name(jstr(jget(f, "file"), "")), jint(jget(f, "line"), 0));
        sb_putc(&r->text, '\n');
    }
}

static void cmd_list(App *a, const char *rest, CmdResult *r) {
    char spec[1024];
    CPLUS_NULLABLE char *file = nullptr;
    int line = 0;
    int count = 10;
    char *sp;
    int i;
    int first;
    int last;
    snprintf(spec, sizeof(spec), "%s", rest);
    trim_inplace(spec);
    sp = strchr(spec, ' ');
    if (sp != (char *)0) {
        char *cnt = sp + 1;
        *sp = '\0';
        trim_inplace(cnt);
        if (cnt[0] != '\0' && (parse_int_strict(cnt, &count) != 0 || count <= 0)) {
            res_fail(r, "list: bad count '%s'", cnt);
            return;
        }
        trim_inplace(spec);
    }
    if (spec[0] != '\0') {
        char *colon = strrchr(spec, ':');
        if (colon != (char *)0) {
            char *end = colon;
            long ln;
            *colon = '\0';
            ln = strtol(colon + 1, &end, 10);
            if (end == colon + 1 || *end != '\0' || ln <= 0) {
                res_fail(r, "list: bad location '%s'", spec);
                return;
            }
            line = (int)ln;
            file = spec;
        } else if (parse_int_strict(spec, &line) == 0) {
            file = nullptr;
        } else {
            res_fail(r, "list: bad argument '%s' (use file:line or line)", spec);
            return;
        }
    }
    if (file != (char *)0 && file[0] != '\0') {
        if (app_load_source(a, file) != 0) {
            res_fail(r, "list: cannot read source file '%s'", file);
            return;
        }
    } else {
        if (a->cur_file[0] == '\0') {
            res_fail(r, "list: no current source file (run the program first)");
            return;
        }
        if (app_load_source(a, a->cur_file) != 0) {
            res_fail(r, "list: cannot read source file '%s'", base_name(a->cur_file));
            return;
        }
        if (line <= 0)
            line = a->cur_line > 0 ? a->cur_line : 1;
    }
    if (count > 100)
        count = 100;
    first = line - count / 2;
    if (first < 1)
        first = 1;
    last = first + count - 1;
    if (last > a->src_n)
        last = a->src_n;
    for (i = first; i <= last; i++) {
        int is_cur = (i == a->cur_line &&
                      (file == (char *)0 || strcmp(file, a->cur_file) == 0));
        sb_printf(&r->text, "%s %4d  %s\n", is_cur ? ">" : " ", i, a->src_lines[i - 1]);
    }
}

static void cmd_status(App *a, CmdResult *r) {
    SB state;
    sb_init(&state);
    app_state_short(a, &state);
    sb_printf(&r->text, "program: %s\nstate: %s\nbreakpoints: %d\nthreads: %d\n",
              a->program, sb_cstr(&state), a->nbps, a->thread_count);
    sb_free(&state);
}

static int app_command(App *a, const char *line, CmdResult *r) {
    char name[64];
    const char *rest = "";
    res_init(r);
    split_command(line, name, sizeof(name), &rest);
    if (name[0] == '\0' || name[0] == '#')
        return 0;
    if (strcmp(name, "break") == 0 || strcmp(name, "b") == 0) {
        cmd_break(a, rest, 0, r);
    } else if (strcmp(name, "tbreak") == 0) {
        cmd_break(a, rest, 1, r);
    } else if (strcmp(name, "delete") == 0 || strcmp(name, "d") == 0) {
        cmd_delete(a, rest, r);
    } else if (strcmp(name, "enable") == 0) {
        cmd_toggle_bp(a, rest, 1, r);
    } else if (strcmp(name, "disable") == 0) {
        cmd_toggle_bp(a, rest, 0, r);
    } else if (strcmp(name, "breakpoints") == 0) {
        cmd_breakpoints(a, r);
    } else if (strcmp(name, "run") == 0 || strcmp(name, "r") == 0) {
        cmd_run(a, rest, r);
    } else if (strcmp(name, "continue") == 0 || strcmp(name, "cont") == 0 || strcmp(name, "c") == 0) {
        cmd_exec_control(a, "continue", r);
    } else if (strcmp(name, "next") == 0 || strcmp(name, "n") == 0) {
        cmd_exec_control(a, "next", r);
    } else if (strcmp(name, "step") == 0 || strcmp(name, "s") == 0) {
        cmd_exec_control(a, "step", r);
    } else if (strcmp(name, "finish") == 0 || strcmp(name, "fin") == 0) {
        cmd_exec_control(a, "finish", r);
    } else if (strcmp(name, "kill") == 0) {
        cmd_exec_control(a, "kill", r);
    } else if (strcmp(name, "locals") == 0) {
        cmd_vars(a, "locals", 0, r);
    } else if (strcmp(name, "args") == 0) {
        cmd_vars(a, "args", 1, r);
    } else if (strcmp(name, "info") == 0) {
        char sub[64];
        char sub_name[64];
        const char *sub_rest = "";
        split_command(rest, sub_name, sizeof(sub_name), &sub_rest);
        snprintf(sub, sizeof(sub), "%s", sub_name);
        if (strcmp(sub, "locals") == 0) cmd_vars(a, "locals", 0, r);
        else if (strcmp(sub, "args") == 0) cmd_vars(a, "args", 1, r);
        else if (strcmp(sub, "breakpoints") == 0 || strcmp(sub, "break") == 0 || strcmp(sub, "b") == 0) cmd_breakpoints(a, r);
        else if (strcmp(sub, "registers") == 0 || strcmp(sub, "reg") == 0) cmd_registers(a, r);
        else if (strcmp(sub, "threads") == 0) cmd_threads(a, r);
        else res_fail(r, "info: unknown subcommand '%s' (try: locals, args, breakpoints, registers, threads)", sub);
    } else if (strcmp(name, "print") == 0 || strcmp(name, "p") == 0) {
        if (rest[0] == '\0')
            res_fail(r, "usage: print <expression>");
        else
            cmd_print(a, rest, 0, r);
    } else if (strcmp(name, "set") == 0) {
        if (rest[0] == '\0')
            res_fail(r, "usage: set <variable> = <expression>");
        else
            cmd_print(a, rest, 1, r);
    } else if (strcmp(name, "backtrace") == 0 || strcmp(name, "bt") == 0 || strcmp(name, "where") == 0) {
        cmd_backtrace(a, r);
    } else if (strcmp(name, "frame") == 0 || strcmp(name, "f") == 0) {
        cmd_frame(a, rest, r);
    } else if (strcmp(name, "registers") == 0 || strcmp(name, "reg") == 0) {
        cmd_registers(a, r);
    } else if (strcmp(name, "register") == 0) {
        cmd_register(a, rest, r);
    } else if (strcmp(name, "memory") == 0 || strcmp(name, "x") == 0) {
        cmd_memory(a, rest, r);
    } else if (strcmp(name, "disassemble") == 0 || strcmp(name, "disas") == 0) {
        cmd_disassemble(a, rest, r);
    } else if (strcmp(name, "threads") == 0) {
        cmd_threads(a, r);
    } else if (strcmp(name, "list") == 0 || strcmp(name, "source") == 0) {
        cmd_list(a, rest, r);
    } else if (strcmp(name, "status") == 0) {
        cmd_status(a, r);
    } else if (strcmp(name, "help") == 0 || strcmp(name, "?") == 0) {
        help_text(&r->text);
    } else if (strcmp(name, "quit") == 0 || strcmp(name, "q") == 0 || strcmp(name, "exit") == 0) {
        r->quit = 1;
    } else {
        res_fail(r, "unknown command '%s' (try help)", name);
    }
    if (r->prints_stop && r->ok) {
        SB stop;
        sb_init(&stop);
        app_stop_line(a, &stop);
        sb_puts(&stop, "\n");
        if (r->text.len > 0) {
            SB combined;
            sb_init(&combined);
            sb_putn(&combined, sb_cstr(&r->text), r->text.len);
            sb_putn(&combined, sb_cstr(&stop), stop.len);
            sb_free(&r->text);
            r->text = combined;
        } else {
            sb_putn(&r->text, sb_cstr(&stop), stop.len);
        }
        sb_free(&stop);
    }
    backend_drain_output(&a->be, &r->output);
    return r->ok ? 0 : 1;
}

/* ---- batch mode ---------------------------------------------------------- */

static void print_result_text(FILE *out, const char *cmd, CmdResult *r) {
    fprintf(out, "(cgdb) %s\n", cmd);
    if (r->output.len > 0)
        fwrite(r->output.p, 1, r->output.len, out);
    if (!r->ok)
        fprintf(out, "error: %s\n", r->error);
    else if (r->text.len > 0)
        fwrite(r->text.p, 1, r->text.len, out);
    fflush(out);
}

static void print_result_json(FILE *out, const char *cmd, CmdResult *r, App *a) {
    SB j;
    sb_init(&j);
    sb_puts(&j, "{\"cmd\":");
    sb_json_str(&j, cmd);
    sb_printf(&j, ",\"ok\":%s", r->ok ? "true" : "false");
    sb_puts(&j, ",\"text\":");
    sb_json_str(&j, sb_cstr(&r->text));
    sb_puts(&j, ",\"output\":");
    sb_json_str(&j, sb_cstr(&r->output));
    if (!r->ok) {
        sb_puts(&j, ",\"error\":");
        sb_json_str(&j, r->error);
    }
    if (r->data != (JVal *)0) {
        sb_puts(&j, ",\"data\":");
        jwrite(&j, r->data);
    }
    sb_puts(&j, ",\"stop\":{\"state\":");
    sb_json_str(&j, a->state);
    sb_puts(&j, ",\"reason\":");
    sb_json_str(&j, a->reason);
    sb_printf(&j, ",\"exit_code\":%d,\"bp_id\":%d,\"file\":", a->proc_exit, a->bp_id);
    sb_json_str(&j, a->cur_file);
    sb_printf(&j, ",\"line\":%d,\"func\":", a->cur_line);
    sb_json_str(&j, a->cur_func);
    sb_puts(&j, ",\"pc\":");
    sb_json_str(&j, a->cur_pc);
    sb_puts(&j, "}}");
    fprintf(out, "%s\n", sb_cstr(&j));
    fflush(out);
    sb_free(&j);
}

static int run_commands_batch(App *a, char **cmds, int ncmds, int json) {
    int i;
    int failed = 0;
    for (i = 0; i < ncmds; i++) {
        CmdResult r;
        app_command(a, cmds[i], &r);
        if (json)
            print_result_json(stdout, cmds[i], &r, a);
        else
            print_result_text(stdout, cmds[i], &r);
        if (!r.ok)
            failed = 1;
        res_free(&r);
        if (r.quit)
            break;
    }
    return failed;
}

/* ---- terminal UI --------------------------------------------------------- */

static const char *CLR_RESET = "\x1b[0m";
static const char *CLR_BOLD = "\x1b[1m";
static const char *CLR_DIM = "\x1b[90m";
static const char *CLR_RED = "\x1b[31m";
static const char *CLR_BRED = "\x1b[1;31m";
static const char *CLR_GREEN = "\x1b[32m";
static const char *CLR_YELLOW = "\x1b[33m";
static const char *CLR_BYELLOW = "\x1b[1;33m";
static const char *CLR_CYAN = "\x1b[36m";
static const char *CLR_BCYAN = "\x1b[1;36m";
static const char *CLR_REVERSE = "\x1b[7m";
static const char *CLR_WHITE = "\x1b[97m";
static const char *CLR_HL = "\x1b[30;47m";     /* black on white: current line */
static const char *CLR_HLBP = "\x1b[30;41m";   /* black on red: bp + current */
static const char *CLR_TITLE = "\x1b[1;36m";

typedef struct Row {
    SB b;
    int cols;
    int used;
    int last;
} Row;

static void row_begin(Row *row, int cols) {
    sb_init(&row->b);
    row->cols = cols;
    row->used = 0;
    row->last = 0;
}

static void row_text(Row *row, const char *text) {
    const unsigned char *p = (const unsigned char *)(text == (const char *)0 ? "" : text);
    while (*p != '\0' && row->used < row->cols) {
        if (*p == '\t') {
            int pad = 4 - (row->used % 4);
            while (pad-- > 0 && row->used < row->cols) {
                sb_putc(&row->b, ' ');
                row->used++;
            }
            p++;
            continue;
        }
        if (*p < 0x20u || *p == 0x7fu) {
            sb_putc(&row->b, ' ');
            row->used++;
            p++;
            continue;
        }
        {
            int n = utf8_len(*p);
            int k;
            for (k = 0; k < n && p[k] != '\0'; k++)
                sb_putc(&row->b, (char)p[k]);
            p += n;
            row->used++;
        }
    }
}

static void row_color(Row *row, const char *sgr, const char *text) {
    if (row->used >= row->cols)
        return;
    sb_puts(&row->b, sgr);
    row_text(row, text);
    sb_puts(&row->b, CLR_RESET);
}

static void row_pad(Row *row) {
    while (row->used < row->cols) {
        sb_putc(&row->b, ' ');
        row->used++;
    }
}

static void row_finish(Row *row, SB *out) {
    row_pad(row);
    sb_puts(&row->b, CLR_RESET);
    sb_putn(out, row->b.p, row->b.len);
    if (!row->last)
        sb_puts(out, "\r\n");
    sb_free(&row->b);
}

/* Appends `n` copies of a box-drawing horizontal glyph. */
static void row_rule(Row *row, const char *glyph, int n) {
    int i;
    for (i = 0; i < n && row->used < row->cols; i++) {
        sb_puts(&row->b, glyph);
        row->used++;
    }
}

typedef struct LogLine {
    char *text;
    int err;
} LogLine;

typedef struct KeyEvent {
    int kind;
    char ch;
} KeyEvent;

enum {
    KEY_NONE = 0,
    KEY_CHAR,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_PGUP,
    KEY_PGDN,
    KEY_HOME,
    KEY_END,
    KEY_ENTER,
    KEY_BACKSPACE,
    KEY_ESC,
    KEY_TAB,
    KEY_CTRLC
};

typedef struct Tui {
    App *app;
    int rows;
    int cols;
    struct termios saved;
    int raw_on;
    int right_mode;
    int src_top;
    int cursor;
    int follow;
    int prompt_on;
    char prompt[512];
    size_t prompt_len;
    char msg[256];
    int msg_err;
    int quit;
    LogLine log[CONSOLE_MAX];
    int log_count;
    int log_head;
    VarRow vars[MAX_VARS];
    int nvars;
    RegRow regs[MAX_REGS];
    int nregs;
    FrameRow frames[MAX_FRAMES];
    int nframes;
    InsnRow insns[MAX_INSNS];
    int ninsns;
    int panel_loaded;
} Tui;

static void tui_log(Tui *t, const char *text, int err) {
    int slot;
    size_t n = strlen(text);
    char *copy;
    while (n > 0u && (text[n - 1u] == '\n' || text[n - 1u] == '\r'))
        n--;
    copy = (char *)stdlib_alloc(n + 1u);
    if (copy == (char *)0)
        return;
    memcpy(copy, text, n);
    copy[n] = '\0';
    if (t->log_count < CONSOLE_MAX) {
        slot = t->log_count++;
    } else {
        slot = t->log_head;
        if (t->log[slot].text != (char *)0)
            stdlib_release(t->log[slot].text);
        t->log_head = (t->log_head + 1) % CONSOLE_MAX;
    }
    t->log[slot].text = copy;
    t->log[slot].err = err;
}

static void tui_log_lines(Tui *t, const char *text, int err) {
    const char *p = text;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        if (nl == (const char *)0) {
            tui_log(t, p, err);
            break;
        }
        {
            char line[1024];
            size_t n = (size_t)(nl - p);
            if (n >= sizeof(line))
                n = sizeof(line) - 1u;
            memcpy(line, p, n);
            line[n] = '\0';
            tui_log(t, line, err);
        }
        p = nl + 1;
    }
}

static int tui_log_at(Tui *t, int back) {
    /* returns ring index for the element `back` lines from the newest (0 = newest) */
    int idx;
    if (back < 0 || back >= t->log_count)
        return -1;
    if (t->log_count < CONSOLE_MAX)
        return t->log_count - 1 - back;
    idx = t->log_head - 1 - back;
    while (idx < 0)
        idx += CONSOLE_MAX;
    return idx % CONSOLE_MAX;
}

static struct termios tui_saved_termios;
static int tui_raw_active = 0;

static int tui_enter_raw(Tui *t, int fd) {
    struct termios raw;
    if (tcgetattr(fd, &t->saved) != 0)
        return -1;
    tui_saved_termios = t->saved;
    raw = t->saved;
    raw.c_iflag &= (tcflag_t)~(ICRNL | IXON);
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSAFLUSH, &raw) != 0)
        return -1;
    t->raw_on = 1;
    tui_raw_active = 1;
    return 0;
}

static void tui_leave_raw(Tui *t, int fd) {
    if (t->raw_on) {
        tcsetattr(fd, TCSAFLUSH, &t->saved);
        t->raw_on = 0;
        tui_raw_active = 0;
    }
}

static void tui_term_size(Tui *t) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        t->cols = ws.ws_col;
        t->rows = ws.ws_row;
    }
    if (t->cols < 50)
        t->cols = 50;
    if (t->rows < 14)
        t->rows = 14;
}

/* ---- pane data loading --------------------------------------------------- */

static JVal *tui_call(App *a, const char *cmd, const char *extra_json) {
    SB req;
    JVal *data = (JVal *)0;
    CmdResult r;
    res_init(&r);
    sb_init(&req);
    backend_request(&a->be, &req, cmd);
    if (extra_json != (const char *)0)
        sb_puts(&req, extra_json);
    if (app_exchange(a, &req, &data, &r) != 0) {
        if (getenv("CGDB_DEBUG") != (char *)0)
            fprintf(stderr, "[cgdb] %s failed: %s\n", cmd, r.error);
        data = (JVal *)0;
    } else {
        r.data = (JVal *)0;
    }
    res_free(&r);
    sb_free(&req);
    return data;
}

static void tui_load_breakpoints(Tui *t) {
    JVal *data = tui_call(t->app, "breakpoints", (const char *)0);
    if (data != (JVal *)0) {
        app_parse_bps(t->app, jget(data, "breakpoints"));
        jfree(data);
    }
}

static void tui_load_locals(Tui *t) {
    JVal *data;
    int i, n;
    t->nvars = 0;
    data = tui_call(t->app, "locals", (const char *)0);
    if (data == (JVal *)0)
        return;
    n = jcount(jget(data, "variables"));
    for (i = 0; i < n && t->nvars < MAX_VARS; i++) {
        JVal *v = jidx(jget(data, "variables"), i);
        VarRow *row = &t->vars[t->nvars++];
        snprintf(row->name, sizeof(row->name), "%s", jstr(jget(v, "name"), "?"));
        snprintf(row->type, sizeof(row->type), "%s", jstr(jget(v, "type"), ""));
        snprintf(row->value, sizeof(row->value), "%s", jstr(jget(v, "value"), ""));
        snprintf(row->summary, sizeof(row->summary), "%s", jstr(jget(v, "summary"), ""));
    }
    jfree(data);
}

static void tui_load_frames(Tui *t) {
    JVal *data;
    int i, n;
    t->nframes = 0;
    data = tui_call(t->app, "backtrace", (const char *)0);
    if (data == (JVal *)0)
        return;
    n = jcount(jget(data, "frames"));
    for (i = 0; i < n && t->nframes < MAX_FRAMES; i++) {
        JVal *f = jidx(jget(data, "frames"), i);
        FrameRow *row = &t->frames[t->nframes++];
        row->index = jint(jget(f, "index"), i);
        snprintf(row->func, sizeof(row->func), "%s", jstr(jget(f, "func"), "??"));
        snprintf(row->file, sizeof(row->file), "%s", jstr(jget(f, "file"), ""));
        row->line = jint(jget(f, "line"), 0);
        snprintf(row->pc, sizeof(row->pc), "%s", jstr(jget(f, "pc"), ""));
    }
    jfree(data);
}

static void tui_load_registers(Tui *t) {
    JVal *data;
    int i, n;
    t->nregs = 0;
    data = tui_call(t->app, "registers", (const char *)0);
    if (data == (JVal *)0)
        return;
    n = jcount(jget(data, "registers"));
    for (i = 0; i < n && t->nregs < MAX_REGS; i++) {
        JVal *r = jidx(jget(data, "registers"), i);
        RegRow *row = &t->regs[t->nregs++];
        snprintf(row->set, sizeof(row->set), "%s", jstr(jget(r, "set"), ""));
        snprintf(row->name, sizeof(row->name), "%s", jstr(jget(r, "name"), "?"));
        snprintf(row->value, sizeof(row->value), "%s", jstr(jget(r, "value"), ""));
    }
    jfree(data);
}

static void tui_load_disasm(Tui *t) {
    JVal *data;
    SB extra;
    int i, n;
    t->ninsns = 0;
    sb_init(&extra);
    if (t->app->cur_func[0] != '\0' && strcmp(t->app->cur_func, "??") != 0) {
        char func[128];
        snprintf(func, sizeof(func), "%s", t->app->cur_func);
        /* strip a leading frame marker that lldb sometimes includes */
        sb_puts(&extra, ",\"func\":");
        sb_json_str(&extra, func);
    }
    data = tui_call(t->app, "disassemble", extra.p != (char *)0 ? sb_cstr(&extra) : (const char *)0);
    sb_free(&extra);
    if (data == (JVal *)0)
        return;
    n = jcount(jget(data, "instructions"));
    for (i = 0; i < n && t->ninsns < MAX_INSNS; i++) {
        JVal *ins = jidx(jget(data, "instructions"), i);
        InsnRow *row = &t->insns[t->ninsns++];
        snprintf(row->addr, sizeof(row->addr), "%s", jstr(jget(ins, "addr"), "?"));
        snprintf(row->mnemonic, sizeof(row->mnemonic), "%s", jstr(jget(ins, "mnemonic"), "?"));
        snprintf(row->operands, sizeof(row->operands), "%s", jstr(jget(ins, "operands"), ""));
    }
    jfree(data);
}

static void tui_load_memory(Tui *t) {
    App *a = t->app;
    SB req;
    JVal *data = (JVal *)0;
    CmdResult r;
    if (strcmp(a->state, "stopped") != 0 || a->mem_valid)
        return;
    res_init(&r);
    sb_init(&req);
    backend_request(&a->be, &req, "memory");
    sb_puts(&req, ",\"addr\":\"$sp\",\"count\":64,\"unit\":\"bytes\"");
    if (app_exchange(a, &req, &data, &r) == 0 && data != (JVal *)0) {
        int decoded = hex_decode(jstr(jget(data, "hex"), ""), a->mem_bytes, (int)sizeof(a->mem_bytes));
        if (decoded >= 0) {
            a->mem_valid = 1;
            a->mem_size = decoded;
            snprintf(a->mem_addr, sizeof(a->mem_addr), "%s", jstr(jget(data, "addr"), "0x0"));
        }
    }
    res_free(&r);
    sb_free(&req);
}

static void tui_load_pane(Tui *t) {
    App *a = t->app;
    switch (t->right_mode) {
    case PANE_LOCALS:
        tui_load_locals(t);
        break;
    case PANE_STACK:
        tui_load_frames(t);
        break;
    case PANE_REGISTERS:
        tui_load_registers(t);
        break;
    case PANE_MEMORY:
        tui_load_memory(t);
        break;
    case PANE_BREAKPOINTS:
        tui_load_breakpoints(t);
        break;
    case PANE_DISASM:
        tui_load_disasm(t);
        break;
    default:
        break;
    }
    t->panel_loaded = 1;
    (void)a;
}

static void tui_refresh(Tui *t) {
    App *a = t->app;
    if (a->cur_file[0] != '\0') {
        if (app_load_source(a, a->cur_file) != 0 && a->src_n == 0)
            snprintf(t->msg, sizeof(t->msg), "source not available: %s", a->cur_file);
    }
    tui_load_breakpoints(t);
    if (strcmp(a->state, "stopped") == 0) {
        tui_load_pane(t);
        if (t->follow && a->cur_line > 0)
            t->cursor = a->cur_line - 1;
    }
    if (t->cursor < 0)
        t->cursor = 0;
    if (t->cursor >= a->src_n)
        t->cursor = a->src_n > 0 ? a->src_n - 1 : 0;
}

/* Before the program has run there is no stop location yet; show the source
 * of main() so the first frame is useful and `b` can set a breakpoint. */
static void tui_lookup_entry(Tui *t) {
    App *a = t->app;
    JVal *data;
    if (a->src_n > 0 || a->cur_file[0] != '\0')
        return;
    data = tui_call(a, "lookup", ",\"symbol\":\"main\"");
    if (data == (JVal *)0)
        return;
    {
        const char *file = jstr(jget(data, "file"), "");
        int line = jint(jget(data, "line"), 0);
        if (file[0] != '\0' && line > 0 && app_load_source(a, file) == 0) {
            t->cursor = line - 1;
            t->src_top = 0;
        }
    }
    jfree(data);
}

/* ---- rendering ----------------------------------------------------------- */

static void row_seg(Row *row, const char *sgr, const char *text) {
    if (row->used >= row->cols)
        return;
    sb_puts(&row->b, sgr);
    row_text(row, text);
    sb_puts(&row->b, CLR_RESET);
}

static void row_seg_raw(Row *row, const char *sgr, const char *text) {
    if (row->used >= row->cols)
        return;
    sb_puts(&row->b, sgr);
    row_text(row, text);
}

static int tui_visible_lines(Tui *t) {
    int console_h = t->rows >= 24 ? 6 : 4;
    int main_h = t->rows - 1 - console_h - 1;
    if (main_h < 5)
        main_h = 5;
    return main_h - 2;
}

static void tui_clamp_scroll(Tui *t, int content_h) {
    App *a = t->app;
    int max_top;
    if (t->follow && a->cur_line > 0)
        t->src_top = a->cur_line - 1 - content_h / 3;
    if (t->cursor < t->src_top)
        t->src_top = t->cursor;
    if (content_h > 0 && t->cursor >= t->src_top + content_h)
        t->src_top = t->cursor - content_h + 1;
    max_top = a->src_n - content_h;
    if (max_top < 0)
        max_top = 0;
    if (t->src_top > max_top)
        t->src_top = max_top;
    if (t->src_top < 0)
        t->src_top = 0;
}

static void tui_source_row(Tui *t, int idx, int main_h, Row *row) {
    App *a = t->app;
    int content_h = main_h - 2;
    int width = row->cols;
    if (idx == 0 || idx == main_h - 1) {
        char info[64];
        const char *title = a->src_path[0] != '\0' ? base_name(a->src_path) : "(no source)";
        if (idx == 0) {
            int title_w = text_cells(title);
            int fill;
            snprintf(info, sizeof(info), "%d/%d", a->src_n > 0 ? (t->cursor + 1) : 0, a->src_n);
            {
                int info_w = text_cells(info);
                int fixed = 7 + info_w;
                fill = width - fixed - title_w;
                row_seg(row, CLR_DIM, "┌─ ");
                if (fill < 1) {
                    row_seg(row, CLR_TITLE, title);
                    row_rule(row, "─", 1);
                    row_seg(row, CLR_DIM, "┐");
                } else {
                    row_seg(row, CLR_TITLE, title);
                    row_seg(row, CLR_DIM, " ");
                    row_rule(row, "─", fill);
                    row_seg(row, CLR_DIM, " ");
                    row_seg(row, CLR_DIM, info);
                    row_seg(row, CLR_DIM, " ");
                    row_seg(row, CLR_DIM, "┐");
                }
            }
        } else {
            row_seg(row, CLR_DIM, "└");
            row_rule(row, "─", width - 2);
            row_seg(row, CLR_DIM, "┘");
        }
        row_pad(row);
        return;
    }
    {
        int line_no = t->src_top + (idx - 1) + 1;
        const char *text;
        int has_bp;
        int is_cur;
        int dummy_id = 0;
        char num[16];
        if (line_no < 1 || line_no > a->src_n) {
            row_seg(row, CLR_DIM, "│");
            row_pad(row);
            row_seg(row, CLR_DIM, "│");
            return;
        }
        text = a->src_lines[line_no - 1];
        has_bp = app_find_bp_at(a, a->src_path, line_no, &dummy_id);
        is_cur = (line_no == a->cur_line);
        snprintf(num, sizeof(num), "%4d", line_no);
        if (is_cur) {
            const char *bg = has_bp ? CLR_HLBP : CLR_HL;
            int code_w = width - 2 - 1 - 2 - 4 - 1;
            row_seg_raw(row, bg, "│");
            row_seg_raw(row, bg, " ");
            row_seg_raw(row, bg, has_bp ? "● " : "> ");
            row_seg_raw(row, bg, num);
            row_seg_raw(row, bg, " ");
            if (code_w > 0) {
                const unsigned char *p = (const unsigned char *)text;
                int col = 0;
                sb_puts(&row->b, bg);
                while (*p != '\0' && col < code_w) {
                    if (*p == '\t') {
                        int pad = 4 - (col % 4);
                        while (pad-- > 0 && col < code_w) {
                            sb_putc(&row->b, ' ');
                            col++;
                        }
                        p++;
                        continue;
                    }
                    if (*p < 0x20u || *p == 0x7fu) {
                        sb_putc(&row->b, ' ');
                        col++;
                        p++;
                        continue;
                    }
                    {
                        int n = utf8_len(*p);
                        int k;
                        for (k = 0; k < n && p[k] != '\0'; k++)
                            sb_putc(&row->b, (char)p[k]);
                        p += n;
                        col++;
                        row->used++;
                    }
                }
                sb_puts(&row->b, CLR_RESET);
            }
            row_pad(row);
            row_seg_raw(row, bg, "│");
            return;
        }
        row_seg(row, CLR_DIM, "│");
        row_seg(row, CLR_DIM, " ");
        if (has_bp)
            row_seg(row, CLR_BRED, "● ");
        else
            row_seg(row, CLR_DIM, "  ");
        if (has_bp)
            row_seg(row, CLR_BRED, num);
        else
            row_seg(row, CLR_DIM, num);
        row_seg(row, CLR_DIM, " ");
        row_text(row, text);
        row_pad(row);
        row_seg(row, CLR_DIM, "│");
    }
}

static void tui_pane_row(Tui *t, int idx, int main_h, Row *row) {
    App *a = t->app;
    int width = row->cols;
    int content_h = main_h - 2;
    char title[128];
    if (idx == 0 || idx == main_h - 1) {
        if (idx == 0) {
            int fill;
            int title_w;
            snprintf(title, sizeof(title), "%s", PANE_NAMES[t->right_mode < PANE_COUNT ? t->right_mode : 0]);
            title_w = text_cells(title);
            fill = width - (5 + title_w);
            row_seg(row, CLR_DIM, "┌─ ");
            if (fill >= 1) {
                row_seg(row, CLR_TITLE, title);
                row_seg(row, CLR_DIM, " ");
                row_rule(row, "─", fill);
                row_seg(row, CLR_DIM, "┐");
            } else {
                row_seg(row, CLR_TITLE, title);
                row_seg(row, CLR_DIM, "┐");
            }
        } else {
            row_seg(row, CLR_DIM, "└");
            row_rule(row, "─", width - 2);
            row_seg(row, CLR_DIM, "┘");
        }
        row_pad(row);
        return;
    }
    {
        int row_i = idx - 1;
        char buf[512];
        row_seg(row, CLR_DIM, "│");
        row_seg(row, CLR_DIM, " ");
        if (t->right_mode == PANE_HELP) {
            static const char *HELP_LINES[] = {
                "keys",
                "  s step into     n step over",
                "  f finish        c continue",
                "  r run           b toggle bp",
                "  B clear bps     j/k scroll",
                "  1 locals   2 stack",
                "  3 registers  4 memory",
                "  5 breakpoints 6 disasm",
                "  Tab next pane   ? this help",
                "  : command prompt",
                "  q quit",
                "",
                "commands: break run next step",
                "continue print locals bt",
                "registers memory disassemble",
                "list status help quit",
                (const char *)0};
            int n = 0;
            while (HELP_LINES[n] != (const char *)0) {
                if (n == row_i) {
                    row_seg(row, CLR_BOLD, HELP_LINES[n]);
                    row_pad(row);
                    row_seg(row, CLR_DIM, "│");
                    return;
                }
                n++;
            }
            row_pad(row);
            row_seg(row, CLR_DIM, "│");
            return;
        }
        if (t->right_mode == PANE_LOCALS) {
            if (t->nvars == 0) {
                if (row_i == 0)
                    row_seg(row, CLR_DIM, strcmp(a->state, "stopped") == 0 ? "(no locals in this frame)" : "(not stopped)");
            } else if (row_i < t->nvars) {
                VarRow *v = &t->vars[row_i];
                const char *val = v->value[0] != '\0' ? v->value : v->summary;
                snprintf(buf, sizeof(buf), "%-12s ", v->name);
                row_seg(row, CLR_BOLD, buf);
                snprintf(buf, sizeof(buf), "%-12s ", v->type);
                row_seg(row, CLR_DIM, buf);
                row_seg(row, CLR_CYAN, val);
            }
        } else if (t->right_mode == PANE_STACK) {
            if (t->nframes == 0) {
                if (row_i == 0)
                    row_seg(row, CLR_DIM, strcmp(a->state, "stopped") == 0 ? "(no frames)" : "(not stopped)");
            } else if (row_i < t->nframes) {
                FrameRow *f = &t->frames[row_i];
                snprintf(buf, sizeof(buf), "%s #%-2d ", f->index == a->sel_frame ? ">" : " ", f->index);
                row_seg(row, f->index == a->sel_frame ? CLR_BYELLOW : CLR_BOLD, buf);
                snprintf(buf, sizeof(buf), "%s", f->func);
                row_seg(row, CLR_WHITE, buf);
                if (f->file[0] != '\0' && f->line > 0) {
                    snprintf(buf, sizeof(buf), "  %s:%d", base_name(f->file), f->line);
                    row_seg(row, CLR_DIM, buf);
                }
            }
        } else if (t->right_mode == PANE_REGISTERS) {
            if (t->nregs == 0) {
                if (row_i == 0)
                    row_seg(row, CLR_DIM, strcmp(a->state, "stopped") == 0 ? "(no registers)" : "(not stopped)");
            } else if (width >= 46) {
                int half = (width - 4) / 2;
                int li = row_i * 2;
                int ri = li + 1;
                if (li < t->nregs) {
                    RegRow *r = &t->regs[li];
                    int name_w = 5;
                    char cell[256];
                    snprintf(cell, sizeof(cell), "%-*s ", name_w, r->name);
                    row_seg(row, CLR_BOLD, cell);
                    snprintf(cell, sizeof(cell), "%s", r->value);
                    row_seg(row, CLR_CYAN, cell);
                    /* pad to half width */
                    {
                        int used_cells = text_cells(r->name) + 1 + text_cells(r->value);
                        while (used_cells < half) {
                            sb_putc(&row->b, ' ');
                            row->used++;
                            used_cells++;
                        }
                    }
                }
                if (ri < t->nregs) {
                    RegRow *r = &t->regs[ri];
                    char cell[256];
                    snprintf(cell, sizeof(cell), "%-5s ", r->name);
                    row_seg(row, CLR_BOLD, cell);
                    row_seg(row, CLR_CYAN, r->value);
                }
            } else if (row_i < t->nregs) {
                RegRow *r = &t->regs[row_i];
                snprintf(buf, sizeof(buf), "%-5s ", r->name);
                row_seg(row, CLR_BOLD, buf);
                row_seg(row, CLR_CYAN, r->value);
            }
        } else if (t->right_mode == PANE_MEMORY) {
            if (!a->mem_valid) {
                if (row_i == 0)
                    row_seg(row, CLR_DIM, "(no memory data)");
                if (row_i == 1)
                    row_seg(row, CLR_DIM, "use: memory &var 32");
                if (row_i == 2)
                    row_seg(row, CLR_DIM, "or :memory $sp 64");
            } else {
                int row_off = row_i * 16;
                if (row_off < a->mem_size) {
                    int n = a->mem_size - row_off < 16 ? a->mem_size - row_off : 16;
                    int i;
                    unsigned long long base = strtoull(a->mem_addr, (char **)0, 0);
                    SB part;
                    sb_init(&part);
                    sb_printf(&part, "0x%llx: ", base + (unsigned long long)row_off);
                    for (i = 0; i < n && i < 8; i++)
                        sb_printf(&part, "%02x ", a->mem_bytes[row_off + i]);
                    row_seg(row, CLR_DIM, sb_cstr(&part));
                    sb_reset(&part);
                    for (i = 8; i < n; i++)
                        sb_printf(&part, "%02x ", a->mem_bytes[row_off + i]);
                    if (n > 8) {
                        row_seg(row, CLR_BOLD, sb_cstr(&part));
                        sb_reset(&part);
                    }
                    for (i = 0; i < n; i++) {
                        unsigned char c = a->mem_bytes[row_off + i];
                        sb_putc(&part, (c >= 0x20u && c < 0x7fu) ? (char)c : '.');
                    }
                    sb_puts(&part, "  ");
                    row_seg(row, CLR_CYAN, sb_cstr(&part));
                    sb_free(&part);
                }
            }
        } else if (t->right_mode == PANE_BREAKPOINTS) {
            if (a->nbps == 0) {
                if (row_i == 0)
                    row_seg(row, CLR_DIM, "(no breakpoints — press b on a line)");
            } else if (row_i == 0) {
                row_seg(row, CLR_DIM, "id  enb  where");
            } else if (row_i - 1 < a->nbps) {
                BpInfo *bp = &a->bps[row_i - 1];
                snprintf(buf, sizeof(buf), "#%-3d %-3s ", bp->id, bp->enabled ? "yes" : "no");
                row_seg(row, bp->enabled ? CLR_BRED : CLR_DIM, buf);
                if (bp->loc_count > 0 && bp->line > 0) {
                    snprintf(buf, sizeof(buf), "%s:%d in %s", base_name(bp->file), bp->line, bp->func);
                    row_seg(row, CLR_WHITE, buf);
                } else {
                    row_seg(row, CLR_DIM, "(pending)");
                }
                snprintf(buf, sizeof(buf), "  hits:%d", bp->hits);
                row_seg(row, CLR_DIM, buf);
            }
        } else if (t->right_mode == PANE_DISASM) {
            if (t->ninsns == 0) {
                if (row_i == 0)
                    row_seg(row, CLR_DIM, strcmp(a->state, "stopped") == 0 ? "(no disassembly)" : "(not stopped)");
            } else if (row_i < t->ninsns) {
                InsnRow *ins = &t->insns[row_i];
                int at_pc = (strcmp(ins->addr, a->cur_pc) == 0);
                snprintf(buf, sizeof(buf), "%s  %-8s %s", ins->addr, ins->mnemonic, ins->operands);
                row_seg(row, at_pc ? CLR_BYELLOW : CLR_WHITE, buf);
            }
        }
        row_pad(row);
        row_seg(row, CLR_DIM, "│");
        (void)content_h;
    }
}

static void tui_render(Tui *t, SB *out) {
    App *a = t->app;
    int rows = t->rows;
    int cols = t->cols;
    int console_h = rows >= 24 ? 6 : 4;
    int main_h = rows - 1 - console_h - 1;
    int left_w, right_w;
    int i;
    int line_no = 0;
    int content_h;
    int cursor_row = 0;
    int cursor_col = 0;

    if (main_h < 5)
        main_h = 5;
    left_w = cols * 56 / 100;
    if (left_w < 32)
        left_w = 32;
    if (cols - left_w < 28)
        left_w = cols - 28;
    if (left_w < 20)
        left_w = cols / 2;
    right_w = cols - left_w;
    content_h = main_h - 2;
    tui_clamp_scroll(t, content_h);

    sb_puts(out, "\x1b[?25l\x1b[H");

    {
        Row row;
        SB left, state, right;
        int lw, rw, gap;
        row_begin(&row, cols);
        row.last = 1;
        sb_init(&left);
        sb_init(&state);
        sb_init(&right);
        app_state_short(a, &state);
        sb_printf(&left, " cgdb %s  │ %s  │ %s", CGDB_VERSION, base_name(a->program), sb_cstr(&state));
        if (a->cur_pc[0] != '\0')
            sb_printf(&right, "pc %s  threads %d ", a->cur_pc, a->thread_count > 0 ? a->thread_count : 0);
        lw = text_cells(sb_cstr(&left));
        rw = text_cells(sb_cstr(&right));
        gap = cols - lw - rw;
        if (gap < 1)
            gap = 1;
        row_seg_raw(&row, CLR_REVERSE, sb_cstr(&left));
        {
            int k;
            for (k = 0; k < gap && row.used < row.cols; k++) {
                sb_putc(&row.b, ' ');
                row.used++;
            }
        }
        row_seg_raw(&row, CLR_REVERSE, sb_cstr(&right));
        row_finish(&row, out);
        sb_free(&left);
        sb_free(&state);
        sb_free(&right);
        sb_puts(out, "\r\n");
        line_no++;
    }

    for (i = 0; i < main_h; i++) {
        Row lrow, rrow;
        row_begin(&lrow, left_w);
        row_begin(&rrow, right_w);
        tui_source_row(t, i, main_h, &lrow);
        tui_pane_row(t, i, main_h, &rrow);
        sb_puts(&lrow.b, CLR_RESET);
        sb_puts(&rrow.b, CLR_RESET);
        sb_puts(out, CLR_RESET);
        sb_putn(out, lrow.b.p, lrow.b.len);
        sb_putn(out, rrow.b.p, rrow.b.len);
        sb_puts(out, "\x1b[K");
        sb_free(&lrow.b);
        sb_free(&rrow.b);
        if (line_no < rows - 1)
            sb_puts(out, "\r\n");
        line_no++;
    }

    {
        Row row;
        row_begin(&row, cols);
        row.last = 1;
        row_seg(&row, CLR_DIM, "─");
        row_rule(&row, "─", cols - 1);
        row_finish(&row, out);
        sb_puts(out, "\r\n");
        line_no++;
    }
    {
        int log_rows = console_h - 2;
        for (i = 0; i < log_rows; i++) {
            Row row;
            int back = log_rows - 1 - i;
            int idx = tui_log_at(t, back);
            row_begin(&row, cols);
            row.last = 1;
            if (idx >= 0 && t->log[idx].text != (char *)0) {
                row_seg(&row, t->log[idx].err ? CLR_BRED : CLR_WHITE, t->log[idx].text);
            }
            row_finish(&row, out);
            sb_puts(out, "\r\n");
            line_no++;
        }
    }
    {
        Row row;
        row_begin(&row, cols);
        if (t->prompt_on) {
            char combined[600];
            snprintf(combined, sizeof(combined), "%s", t->prompt);
            row_seg_raw(&row, CLR_BCYAN, "(cgdb) ");
            row_seg_raw(&row, CLR_WHITE, combined);
            cursor_row = line_no + 1;
            cursor_col = 7 + (int)t->prompt_len + 1;
            if (cursor_col > cols)
                cursor_col = cols;
        } else {
            row_seg_raw(&row, CLR_BCYAN, "(cgdb) ");
            if (t->msg[0] != '\0')
                row_seg(&row, t->msg_err ? CLR_BRED : CLR_GREEN, t->msg);
            else
                row_seg(&row, CLR_DIM, "press : for a command, ? for help, q to quit");
        }
        row_finish(&row, out);
    }

    {
        Row row;
        row_begin(&row, cols);
        row.last = 1;
        row_seg_raw(&row, CLR_REVERSE,
            " s step  n next  f finish  c continue  r run  b bp  B clear  j/k scroll  1-6|Tab pane  : cmd  ? help  q quit");
        row_finish(&row, out);
    }
    if (t->prompt_on) {
        sb_printf(out, "\x1b[%d;%dH\x1b[?25h", cursor_row, cursor_col);
    }
}

/* ---- key input + interactive loop ---------------------------------------- */

static int write_all_fd(int fd, const char *data, size_t len) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, data + done, len - done);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static int read_byte_timeout(int fd, int ms, unsigned char *out) {
    struct pollfd pfd;
    int pr;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    pr = poll(&pfd, 1, ms);
    if (pr <= 0)
        return 0;
    if (read(fd, out, 1) == 1)
        return 1;
    return 0;
}

static int tui_read_key(int fd, KeyEvent *ev) {
    unsigned char c = 0;
    ev->kind = KEY_NONE;
    ev->ch = 0;
    if (!read_byte_timeout(fd, 250, &c))
        return 0;
    if (c == 27) {
        unsigned char c2 = 0;
        if (!read_byte_timeout(fd, 30, &c2)) {
            ev->kind = KEY_ESC;
            return 1;
        }
        if (c2 == '[' || c2 == 'O') {
            unsigned char params[16];
            int pn = 0;
            unsigned char final = 0;
            while (read_byte_timeout(fd, 30, &final)) {
                if (final >= 0x40u && final <= 0x7Eu)
                    break;
                if (pn < (int)sizeof(params) - 1)
                    params[pn++] = final;
                final = 0;
            }
            params[pn] = '\0';
            if (final == 'A') ev->kind = KEY_UP;
            else if (final == 'B') ev->kind = KEY_DOWN;
            else if (final == 'C') ev->kind = KEY_RIGHT;
            else if (final == 'D') ev->kind = KEY_LEFT;
            else if (final == 'H') ev->kind = KEY_HOME;
            else if (final == 'F') ev->kind = KEY_END;
            else if (final == '~') {
                int num = atoi((const char *)params);
                if (num == 5) ev->kind = KEY_PGUP;
                else if (num == 6) ev->kind = KEY_PGDN;
                else if (num == 1 || num == 7) ev->kind = KEY_HOME;
                else if (num == 4 || num == 8) ev->kind = KEY_END;
            }
            return 1;
        }
        ev->kind = KEY_ESC;
        return 1;
    }
    if (c == '\r' || c == '\n') {
        ev->kind = KEY_ENTER;
    } else if (c == 127 || c == 8) {
        ev->kind = KEY_BACKSPACE;
    } else if (c == 3) {
        ev->kind = KEY_CTRLC;
    } else if (c == '\t') {
        ev->kind = KEY_TAB;
    } else {
        ev->kind = KEY_CHAR;
        ev->ch = (char)c;
    }
    return 1;
}

static void tui_after_command(Tui *t, CmdResult *r, const char *line) {
    char echo[700];
    App *a = t->app;
    snprintf(echo, sizeof(echo), "(cgdb) %s", line);
    tui_log(t, echo, 0);
    if (r->output.len > 0)
        tui_log_lines(t, sb_cstr(&r->output), 0);
    if (!r->ok) {
        char e[2200];
        snprintf(e, sizeof(e), "error: %s", r->error);
        tui_log_lines(t, e, 1);
        snprintf(t->msg, sizeof(t->msg), "error: %s", r->error);
        {
            char *nl = strchr(t->msg, '\n');
            if (nl != (char *)0)
                *nl = '\0';
        }
        t->msg_err = 1;
    } else {
        t->msg[0] = '\0';
        t->msg_err = 0;
        if (r->text.len > 0)
            tui_log_lines(t, sb_cstr(&r->text), 0);
    }
    if (r->quit)
        t->quit = 1;
    t->follow = 1;
    if (strcmp(a->state, "stopped") == 0 && a->cur_line > 0)
        t->cursor = a->cur_line - 1;
}

static void tui_run_line(Tui *t, const char *line) {
    CmdResult r;
    app_command(t->app, line, &r);
    tui_after_command(t, &r, line);
    res_free(&r);
    tui_refresh(t);
}

static void tui_set_pane(Tui *t, int pane) {
    if (pane < 0 || pane >= PANE_COUNT)
        return;
    t->right_mode = pane;
    t->msg[0] = '\0';
    t->msg_err = 0;
    tui_load_pane(t);
}

static void tui_scroll(Tui *t, int delta) {
    t->follow = 0;
    t->cursor += delta;
    if (t->cursor < 0)
        t->cursor = 0;
    if (t->cursor >= t->app->src_n)
        t->cursor = t->app->src_n > 0 ? t->app->src_n - 1 : 0;
}

static void tui_toggle_bp(Tui *t) {
    App *a = t->app;
    int line;
    int id = 0;
    char cmd[1400];
    if (a->src_n == 0 || a->src_path[0] == '\0') {
        snprintf(t->msg, sizeof(t->msg), "no source file loaded");
        t->msg_err = 1;
        return;
    }
    line = t->cursor + 1;
    if (app_find_bp_at(a, a->src_path, line, &id)) {
        snprintf(cmd, sizeof(cmd), "delete %d", id);
    } else {
        snprintf(cmd, sizeof(cmd), "break %s:%d", a->src_path, line);
    }
    tui_run_line(t, cmd);
    if (t->msg[0] == '\0')
        t->follow = 0;
}

static void tui_handle_key(Tui *t, KeyEvent *ev) {
    App *a = t->app;
    if (t->prompt_on) {
        switch (ev->kind) {
        case KEY_ENTER: {
            char line[512];
            snprintf(line, sizeof(line), "%s", t->prompt);
            t->prompt_on = 0;
            t->prompt_len = 0;
            t->prompt[0] = '\0';
            trim_inplace(line);
            if (line[0] != '\0')
                tui_run_line(t, line);
            break;
        }
        case KEY_BACKSPACE:
            if (t->prompt_len > 0) {
                t->prompt_len--;
                t->prompt[t->prompt_len] = '\0';
            }
            break;
        case KEY_ESC:
        case KEY_CTRLC:
            t->prompt_on = 0;
            t->prompt_len = 0;
            t->prompt[0] = '\0';
            break;
        case KEY_CHAR:
            if (t->prompt_len + 1u < sizeof(t->prompt)) {
                t->prompt[t->prompt_len++] = ev->ch;
                t->prompt[t->prompt_len] = '\0';
            }
            break;
        default:
            break;
        }
        return;
    }
    switch (ev->kind) {
    case KEY_CTRLC:
        t->quit = 1;
        break;
    case KEY_CHAR:
        switch (ev->ch) {
        case 'q': t->quit = 1; break;
        case 's': tui_run_line(t, "step"); break;
        case 'n': tui_run_line(t, "next"); break;
        case 'f': tui_run_line(t, "finish"); break;
        case 'c': tui_run_line(t, "continue"); break;
        case 'r': tui_run_line(t, "run"); break;
        case 'b': tui_toggle_bp(t); break;
        case 'B': tui_run_line(t, "delete all"); break;
        case 'j': tui_scroll(t, 1); break;
        case 'k': tui_scroll(t, -1); break;
        case 'g': t->follow = 0; t->cursor = 0; break;
        case 'G': t->follow = 0; t->cursor = a->src_n > 0 ? a->src_n - 1 : 0; break;
        case ':': t->prompt_on = 1; t->prompt_len = 0; t->prompt[0] = '\0'; break;
        case '?': tui_set_pane(t, PANE_HELP); break;
        case '1': tui_set_pane(t, PANE_LOCALS); break;
        case '2': tui_set_pane(t, PANE_STACK); break;
        case '3': tui_set_pane(t, PANE_REGISTERS); break;
        case '4': tui_set_pane(t, PANE_MEMORY); break;
        case '5': tui_set_pane(t, PANE_BREAKPOINTS); break;
        case '6': tui_set_pane(t, PANE_DISASM); break;
        default: break;
        }
        break;
    case KEY_DOWN: tui_scroll(t, 1); break;
    case KEY_UP: tui_scroll(t, -1); break;
    case KEY_PGDN: tui_scroll(t, 10); break;
    case KEY_PGUP: tui_scroll(t, -10); break;
    case KEY_HOME: t->follow = 0; t->cursor = 0; break;
    case KEY_END: t->follow = 0; t->cursor = a->src_n > 0 ? a->src_n - 1 : 0; break;
    case KEY_TAB: tui_set_pane(t, (t->right_mode + 1) % 6); break;
    default: break;
    }
}

static void tui_free(Tui *t) {
    int i;
    for (i = 0; i < CONSOLE_MAX; i++) {
        if (t->log[i].text != (char *)0)
            stdlib_release(t->log[i].text);
        t->log[i].text = (char *)0;
    }
}

static int tui_run(App *a, char **init_cmds, int ninit, int pane) {
    Tui t;
    int i;
    int prev_rows, prev_cols;
    memset(&t, 0, sizeof(t));
    t.app = a;
    t.rows = 30;
    t.cols = 100;
    t.right_mode = pane;
    t.follow = 1;
    tui_term_size(&t);
    if (tui_enter_raw(&t, STDIN_FILENO) != 0) {
        fprintf(stderr, "cgdb: cannot configure the terminal (is stdin a TTY?)\n");
        return 1;
    }
    write_all_fd(STDOUT_FILENO, "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H", 24);
    tui_load_breakpoints(&t);
    if (a->cur_file[0] != '\0')
        (void)app_load_source(a, a->cur_file);
    tui_lookup_entry(&t);
    for (i = 0; i < ninit && !t.quit; i++)
        tui_run_line(&t, init_cmds[i]);
    tui_refresh(&t);
    prev_rows = t.rows;
    prev_cols = t.cols;
    while (!t.quit) {
        SB frame;
        KeyEvent ev;
        sb_init(&frame);
        tui_render(&t, &frame);
        write_all_fd(STDOUT_FILENO, sb_cstr(&frame), frame.len);
        sb_free(&frame);
        prev_rows = t.rows;
        prev_cols = t.cols;
        for (;;) {
            int got = tui_read_key(STDIN_FILENO, &ev);
            tui_term_size(&t);
            if (t.rows != prev_rows || t.cols != prev_cols) {
                prev_rows = t.rows;
                prev_cols = t.cols;
                break;
            }
            if (got == 1) {
                tui_handle_key(&t, &ev);
                break;
            }
            if (got < 0)
                t.quit = 1;
        }
    }
    write_all_fd(STDOUT_FILENO, "\x1b[0m\x1b[?25h\x1b[?1049l", 20);
    tui_leave_raw(&t, STDIN_FILENO);
    tui_free(&t);
    return 0;
}

static int run_dump_ui(App *a, char **cmds, int ncmds, int rows, int cols, int pane) {
    Tui t;
    int i;
    SB out;
    memset(&t, 0, sizeof(t));
    t.app = a;
    t.rows = rows;
    t.cols = cols;
    t.right_mode = pane;
    t.follow = 1;
    tui_load_breakpoints(&t);
    if (a->cur_file[0] != '\0')
        (void)app_load_source(a, a->cur_file);
    tui_lookup_entry(&t);
    for (i = 0; i < ncmds; i++) {
        CmdResult r;
        app_command(a, cmds[i], &r);
        if (r.quit)
            t.quit = 1;
        res_free(&r);
        if (a->cur_line > 0)
            t.cursor = a->cur_line - 1;
        if (t.quit)
            break;
    }
    tui_refresh(&t);
    sb_init(&out);
    tui_render(&t, &out);
    write_all_fd(STDOUT_FILENO, sb_cstr(&out), out.len);
    sb_free(&out);
    tui_free(&t);
    return 0;
}

/* ---- target setup -------------------------------------------------------- */

static int app_open_target(App *a, const char *program, char **args, int nargs, CmdResult *r) {
    SB req;
    int i;
    int rc;
    sb_init(&req);
    backend_request(&a->be, &req, "init");
    sb_puts(&req, ",\"program\":");
    sb_json_str(&req, program);
    sb_puts(&req, ",\"args\":[");
    for (i = 0; i < nargs; i++) {
        if (i > 0)
            sb_putc(&req, ',');
        sb_json_str(&req, args[i]);
    }
    sb_puts(&req, "]");
    rc = app_exchange_impl(a, &req, r);
    sb_free(&req);
    if (rc == 0)
        snprintf(a->program, sizeof(a->program), "%s", program);
    return rc;
}

/* ---- selftest ------------------------------------------------------------ */

static int st_pass = 0;
static int st_total = 0;

static void st_check(int cond, const char *name) {
    st_total++;
    if (cond) {
        st_pass++;
    } else {
        printf("  FAIL: %s\n", name);
    }
}

static int sb_has(SB *b, const char *needle) {
    return b->p != (char *)0 && strstr(b->p, needle) != (char *)0;
}

static int selftest_unit(void) {
    SB b;
    JVal *v;
    char err[160];
    sb_init(&b);
    sb_put_clipped(&b, "abcdefgh", 5);
    st_check(strcmp(sb_cstr(&b), "abcde") == 0, "clipping truncates to display width");
    sb_reset(&b);
    sb_put_clipped(&b, "a\tb", 10);
    st_check(strcmp(sb_cstr(&b), "a   b") == 0, "tabs expand to 4-column stops");
    sb_reset(&b);
    sb_json_str(&b, "a\"b\\c\nd");
    v = jparse(sb_cstr(&b), err, sizeof(err));
    st_check(v != (JVal *)0 && strcmp(jstr(v, ""), "a\"b\\c\nd") == 0, "JSON string round-trip with escapes");
    jfree(v);
    sb_reset(&b);
    v = jparse("{\"a\":1,\"b\":[true,null,\"x\"],\"c\":{\"d\":2.5}}", err, sizeof(err));
    st_check(v != (JVal *)0, "JSON object parses");
    if (v != (JVal *)0) {
        st_check(jint(jget(v, "a"), 0) == 1, "JSON integer field");
        st_check(jcount(jget(v, "b")) == 3 && jbool(jidx(jget(v, "b"), 0), 0) == 1, "JSON array items");
        st_check(strcmp(jstr(jidx(jget(v, "b"), 2), ""), "x") == 0, "JSON nested string");
        st_check(jnum(jget(jget(v, "c"), "d"), 0.0) == 2.5, "JSON nested number");
        {
            JVal *taken = jtake(v, "a");
            st_check(taken != (JVal *)0 && jget(v, "a") == (JVal *)0, "jtake removes the member");
            jfree(taken);
        }
        jfree(v);
    }
    st_check(jparse("{bad", err, sizeof(err)) == (JVal *)0, "JSON rejects malformed object");
    st_check(jparse("[1,]", err, sizeof(err)) == (JVal *)0, "JSON rejects trailing comma");
    st_check(jparse("{\"a\":}", err, sizeof(err)) == (JVal *)0, "JSON rejects missing value");
    st_check(jparse("\"unterminated", err, sizeof(err)) == (JVal *)0, "JSON rejects unterminated string");
    {
        char name[64];
        const char *rest = "";
        split_command("  Break   add", name, sizeof(name), &rest);
        st_check(strcmp(name, "break") == 0 && strcmp(rest, "add") == 0, "split_command lowercases name and keeps rest");
    }
    {
        int n = 0;
        st_check(parse_int_strict("0x10", &n) == 0 && n == 16, "parse_int_strict accepts hex");
        st_check(parse_int_strict("12x", &n) != 0, "parse_int_strict rejects trailing junk");
        st_check(parse_int_strict("", &n) != 0, "parse_int_strict rejects empty input");
    }
    {
        unsigned char bytes[3] = {0x41, 0x00, 0x7f};
        unsigned char back[4];
        sb_reset(&b);
        format_hexdump(&b, "0x1000", bytes, 3);
        st_check(sb_has(&b, "0x1000: 41 00 7f") && sb_has(&b, "|A..|"), "hexdump formats address, bytes and ASCII");
        st_check(hex_decode("41007f", back, 4) == 3 && back[0] == 0x41 && back[2] == 0x7f, "hex_decode reverses hexdump input");
        st_check(hex_decode("4g", back, 4) < 0, "hex_decode rejects non-hex");
    }
    {
        CPLUS_NULLABLE char **argv = nullptr;
        int n = argv_split("one \"two three\" four\\ five", &argv);
        st_check(n == 3 && strcmp(argv[0], "one") == 0 && strcmp(argv[1], "two three") == 0 &&
                 strcmp(argv[2], "four five") == 0, "argv_split handles quotes and escapes");
        argv_free(argv, n);
    }
    {
        int w = text_cells("héllo");
        st_check(w == 5, "text_cells counts codepoints");
    }
    sb_free(&b);
    return 0;
}

static int selftest_live(void) {
    char dir[] = "/tmp/cgdb-selftest-XXXXXX";
    char src[512], bin[512], cmd[1100];
    int fd;
    App a;
    CmdResult r;
    char *noargs[1];
    char err[512];
    int live_ok = 1;
    int started = 0;
    static const char *FIXTURE =
        "#include <stdio.h>\n"
        "int cgdb_add(int a, int b) {\n"
        "    int s = a + b;\n"
        "    return s;\n"
        "}\n"
        "int main(void) {\n"
        "    int x = 7;\n"
        "    int y = cgdb_add(x, 5);\n"
        "    printf(\"%d\\n\", y);\n"
        "    return 0;\n"
        "}\n";
    if (mkdtemp(dir) == (char *)0)
        return 0;
    snprintf(src, sizeof(src), "%s/fixture.c", dir);
    snprintf(bin, sizeof(bin), "%s/fixture", dir);
    fd = open(src, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        rmdir(dir);
        return 0;
    }
    (void)write_all_fd(fd, FIXTURE, strlen(FIXTURE));
    close(fd);
    snprintf(cmd, sizeof(cmd), "cc -g -O0 -o '%s' '%s' >/dev/null 2>&1", bin, src);
    if (system(cmd) != 0) {
        printf("  (live checks skipped: no working C compiler)\n");
        unlink(src);
        rmdir(dir);
        return 0;
    }
    app_init(&a);
    if (backend_start(&a.be, CGDB_BRIDGE_PY, a.lldb_bin, err, sizeof(err)) != 0) {
        printf("  (live checks skipped: %s)\n", err);
        unlink(src);
        unlink(bin);
        rmdir(dir);
        return 0;
    }
    started = 1;
    res_init(&r);
    st_check(app_open_target(&a, bin, noargs, 0, &r) == 0, "live: open target");
    res_free(&r);
    res_init(&r);
    app_command(&a, "break cgdb_add", &r);
    st_check(r.ok && sb_has(&r.text, "Breakpoint 1 at fixture.c:3 in cgdb_add"), "live: set breakpoint by function");
    res_free(&r);
    res_init(&r);
    app_command(&a, "run", &r);
    st_check(r.ok && strcmp(a.state, "stopped") == 0 && strcmp(a.cur_func, "cgdb_add") == 0 && a.cur_line == 3,
             "live: run stops at breakpoint");
    st_check(sb_has(&r.text, "Stopped at fixture.c:3 in cgdb_add (breakpoint 1)"), "live: stop line mentions location");
    res_free(&r);
    res_init(&r);
    app_command(&a, "locals", &r);
    st_check(r.ok && sb_has(&r.text, "a = 7 (int)") && sb_has(&r.text, "b = 5 (int)"), "live: locals inspect arguments");
    res_free(&r);
    res_init(&r);
    app_command(&a, "print a + b", &r);
    st_check(r.ok && sb_has(&r.text, "= 12"), "live: print evaluates expression");
    res_free(&r);
    res_init(&r);
    app_command(&a, "memory &a 4", &r);
    st_check(r.ok && sb_has(&r.text, "07 00 00 00"), "live: memory reads &a bytes");
    res_free(&r);
    res_init(&r);
    app_command(&a, "registers", &r);
#if defined(__aarch64__) || defined(__arm64__)
    st_check(r.ok && sb_has(&r.text, "pc") && sb_has(&r.text, "x0"), "live: registers list includes pc and x0");
#else
    st_check(r.ok && sb_has(&r.text, "rip") && sb_has(&r.text, "rax"), "live: registers list includes rip and rax");
#endif
    res_free(&r);
    res_init(&r);
    app_command(&a, "backtrace", &r);
    st_check(r.ok && sb_has(&r.text, "#0  cgdb_add") && sb_has(&r.text, "#1  main"), "live: backtrace has add and main");
    res_free(&r);
    res_init(&r);
    app_command(&a, "next", &r);
    st_check(r.ok, "live: next steps over a statement");
    res_free(&r);
    res_init(&r);
    app_command(&a, "next", &r);
    st_check(r.ok && strcmp(a.cur_func, "main") == 0, "live: next steps over into caller frame");
    res_free(&r);
    res_init(&r);
    app_command(&a, "step", &r);
    st_check(r.ok, "live: step executes");
    res_free(&r);
    res_init(&r);
    app_command(&a, "continue", &r);
    st_check(r.ok && strcmp(a.state, "exited") == 0 && a.proc_exit == 0, "live: continue runs to exit 0");
    st_check(sb_has(&r.output, "12"), "live: program output captured");
    res_free(&r);
    res_init(&r);
    app_command(&a, "break nosuchfunction_zzz", &r);
    st_check(r.ok && sb_has(&r.text, "pending"), "live: unresolved breakpoint is reported as pending");
    res_free(&r);
    res_init(&r);
    app_command(&a, "step", &r);
    st_check(!r.ok, "live: stepping after exit is rejected");
    res_free(&r);
    if (started)
        app_close(&a);
    unlink(src);
    unlink(bin);
    rmdir(dir);
    return live_ok;
}

static int run_selftest(void) {
    int have_cc;
    int started;
    st_pass = 0;
    st_total = 0;
    selftest_unit();
    printf("cgdb selftest: unit %d/%d checks passed\n", st_pass, st_total);
    started = st_total;
    have_cc = system("cc --version >/dev/null 2>&1") == 0;
    if (have_cc) {
        selftest_live();
        printf("cgdb selftest: live %d/%d checks passed\n", st_pass - started, st_total - started);
    } else {
        printf("cgdb selftest: live checks skipped (no C compiler)\n");
    }
    printf("cgdb selftest: %d/%d checks passed total\n", st_pass, st_total);
    return st_pass == st_total ? 0 : 1;
}

/* ---- CLI ----------------------------------------------------------------- */

static void usage_text(FILE *out) {
    fprintf(out,
        "cgdb %s — terminal debugger frontend for LLDB (C+)\n"
        "\n"
        "USAGE\n"
        "  cgdb [options] <program> [program args...]\n"
        "\n"
        "MODES\n"
        "  (default)              full-screen terminal UI when stdin/stdout are a TTY\n"
        "  -b, --batch            run the -ex commands and exit (implied for non-TTY stdout)\n"
        "      --dump-ui          render one UI frame after the -ex commands and exit\n"
        "\n"
        "OPTIONS\n"
        "  -h, --help             show this help\n"
        "  -V, --version          show version\n"
        "  -b, --batch            batch mode (no TUI)\n"
        "  -j, --json             print one JSON object per command in batch mode\n"
        "  -e, --ex CMD           execute CMD before the UI / during batch (repeatable)\n"
        "  -x, --command-file F   execute commands from F (one per line, # comments)\n"
        "      --dump-ui          print one rendered TUI frame and exit (non-interactive)\n"
        "      --size WxH         frame size for --dump-ui (default 100x30)\n"
        "      --ui-pane NAME     side pane: locals|stack|registers|memory|breakpoints|disassembly|help\n"
        "      --timeout MS       backend command timeout in milliseconds (default 120000)\n"
        "      --lldb PATH        LLDB executable to use (default: lldb from PATH)\n"
        "      --selftest         run built-in unit + live LLDB checks and exit\n"
        "\n"
        "EXAMPLES\n"
        "  cgdb ./fixture\n"
        "  cgdb -ex 'break add' -ex run ./fixture\n"
        "  cgdb --batch -ex 'break add' -ex run -ex locals -ex 'print a + b' -ex continue ./fixture\n"
        "  cgdb --batch --json -ex 'break main' -ex run -ex registers ./fixture\n"
        "  cgdb --dump-ui --size 100x30 -ex 'break add' -ex run --ui-pane registers ./fixture\n"
        "\n"
        "Program arguments follow the program: cgdb ./fixture arg1 arg2\n",
        CGDB_VERSION);
}

typedef struct Cli {
    int want_help;
    int want_version;
    int want_selftest;
    int batch;
    int json;
    int dump_ui;
    int rows;
    int cols;
    int pane;
    int timeout_ms;
    char lldb[128];
    char *program;
    char **prog_args;
    int nprog_args;
    char **cmds;
    int ncmds;
    int ccap;
    char *cmd_file;
} Cli;

static int cli_add_cmd(Cli *c, const char *text) {
    if (c->ncmds >= c->ccap) {
        int next = c->ccap == 0 ? 8 : c->ccap * 2;
        char **grown = (char **)stdlib_realloc(c->cmds, sizeof(char *) * (size_t)next);
        if (grown == (char **)0)
            return -1;
        c->cmds = grown;
        c->ccap = next;
    }
    c->cmds[c->ncmds] = (char *)stdlib_alloc(strlen(text) + 1u);
    if (c->cmds[c->ncmds] == (char *)0)
        return -1;
    strcpy(c->cmds[c->ncmds], text);
    c->ncmds++;
    return 0;
}

static int cli_load_file(Cli *c, const char *path) {
    FILE *f = fopen(path, "r");
    char line[1024];
    if (f == (FILE *)0)
        return -1;
    while (fgets(line, sizeof(line), f) != (char *)0) {
        trim_inplace(line);
        if (line[0] == '\0' || line[0] == '#')
            continue;
        if (cli_add_cmd(c, line) != 0) {
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    return 0;
}

static int parse_size(const char *s, int *rows, int *cols) {
    int w = 0, h = 0;
    if (sscanf(s, "%dx%d", &w, &h) != 2 || w < 40 || h < 14 || w > 400 || h > 200)
        return -1;
    *cols = w;
    *rows = h;
    return 0;
}

static int pane_from_name(const char *name) {
    int i;
    for (i = 0; i < PANE_COUNT; i++) {
        if (strcmp(name, PANE_NAMES[i]) == 0)
            return i;
    }
    return -1;
}

int main(int argc, char **argv) {
    Cli cli;
    int i;
    char err[512];
    App app;
    char resolved[PATH_MAX];
    int is_tty_out;
    int is_tty_in;
    int rc = 0;

    memset(&cli, 0, sizeof(cli));
    cli.prog_args = (char **)stdlib_alloc(sizeof(char *) * (size_t)(argc + 1));
    cli.rows = 30;
    cli.cols = 100;
    cli.pane = PANE_LOCALS;
    cli.timeout_ms = 120000;
    snprintf(cli.lldb, sizeof(cli.lldb), "%s", "lldb");
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_interrupt);

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (cli.program != (char *)0) {
            if (cli.prog_args != (char **)0)
                cli.prog_args[cli.nprog_args++] = argv[i];
            continue;
        }
        if (strcmp(arg, "--") == 0) {
            if (i + 1 < argc)
                cli.program = argv[++i];
            continue;
        }
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            cli.want_help = 1;
        } else if (strcmp(arg, "-V") == 0 || strcmp(arg, "--version") == 0) {
            cli.want_version = 1;
        } else if (strcmp(arg, "--selftest") == 0) {
            cli.want_selftest = 1;
        } else if (strcmp(arg, "-b") == 0 || strcmp(arg, "--batch") == 0) {
            cli.batch = 1;
        } else if (strcmp(arg, "-j") == 0 || strcmp(arg, "--json") == 0) {
            cli.json = 1;
            cli.batch = 1;
        } else if (strcmp(arg, "--dump-ui") == 0) {
            cli.dump_ui = 1;
        } else if (strcmp(arg, "-e") == 0 || strcmp(arg, "--ex") == 0 || strcmp(arg, "-ex") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cgdb: %s needs a command argument\n", arg);
                return 2;
            }
            if (strncmp(argv[i + 1], "-ex=", 4) == 0)
                cli_add_cmd(&cli, argv[i + 1] + 4);
            else
                cli_add_cmd(&cli, argv[++i]);
        } else if (strncmp(arg, "--ex=", 5) == 0) {
            cli_add_cmd(&cli, arg + 5);
        } else if (strncmp(arg, "-ex=", 4) == 0) {
            cli_add_cmd(&cli, arg + 4);
        } else if (strcmp(arg, "-x") == 0 || strcmp(arg, "--command-file") == 0 || strcmp(arg, "-c") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cgdb: %s needs a file argument\n", arg);
                return 2;
            }
            cli.cmd_file = argv[++i];
        } else if (strncmp(arg, "--command-file=", 15) == 0) {
            cli.cmd_file = (char *)(arg + 15);
        } else if (strcmp(arg, "--size") == 0) {
            if (i + 1 >= argc || parse_size(argv[++i], &cli.rows, &cli.cols) != 0) {
                fprintf(stderr, "cgdb: --size expects WxH (minimum 40x14), e.g. 100x30\n");
                return 2;
            }
        } else if (strncmp(arg, "--size=", 7) == 0) {
            if (parse_size(arg + 7, &cli.rows, &cli.cols) != 0) {
                fprintf(stderr, "cgdb: --size expects WxH (minimum 40x14), e.g. 100x30\n");
                return 2;
            }
        } else if (strcmp(arg, "--ui-pane") == 0) {
            if (i + 1 >= argc || pane_from_name(argv[i + 1]) < 0) {
                fprintf(stderr, "cgdb: --ui-pane expects locals|stack|registers|memory|breakpoints|disassembly|help\n");
                return 2;
            }
            cli.pane = pane_from_name(argv[++i]);
        } else if (strncmp(arg, "--ui-pane=", 10) == 0) {
            int p = pane_from_name(arg + 10);
            if (p < 0) {
                fprintf(stderr, "cgdb: --ui-pane expects locals|stack|registers|memory|breakpoints|disassembly|help\n");
                return 2;
            }
            cli.pane = p;
        } else if (strcmp(arg, "--timeout") == 0) {
            if (i + 1 >= argc || parse_int_strict(argv[i + 1], &cli.timeout_ms) != 0 || cli.timeout_ms <= 0) {
                fprintf(stderr, "cgdb: --timeout expects milliseconds\n");
                return 2;
            }
            i++;
        } else if (strcmp(arg, "--lldb") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cgdb: --lldb needs a path\n");
                return 2;
            }
            snprintf(cli.lldb, sizeof(cli.lldb), "%s", argv[++i]);
        } else if (arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "cgdb: unknown option '%s' (try --help)\n", arg);
            return 2;
        } else {
            cli.program = argv[i];
        }
    }

    if (cli.want_help) {
        usage_text(stdout);
        return 0;
    }
    if (cli.want_version) {
        printf("cgdb %s\n", CGDB_VERSION);
        printf("backend: LLDB Python API bridge (lldb -b)\n");
        printf("built with: C+ %s\n", "0.4.0-alpha");
        return 0;
    }
    if (cli.want_selftest)
        return run_selftest();

    if (cli.program == (char *)0) {
        fprintf(stderr, "cgdb: no program specified (try --help)\n");
        return 2;
    }
    if (cli.cmd_file != (char *)0) {
        if (cli_load_file(&cli, cli.cmd_file) != 0) {
            fprintf(stderr, "cgdb: cannot read command file '%s'\n", cli.cmd_file);
            return 2;
        }
    }
    if (access(cli.program, R_OK) != 0) {
        fprintf(stderr, "cgdb: program not found: %s\n", cli.program);
        return 2;
    }
    if (realpath(cli.program, resolved) == (char *)0)
        snprintf(resolved, sizeof(resolved), "%s", cli.program);

    app_init(&app);
    snprintf(app.lldb_bin, sizeof(app.lldb_bin), "%s", cli.lldb);
    app.jmode = cli.json;
    app.timeout_ms = cli.timeout_ms;
    if (backend_start(&app.be, CGDB_BRIDGE_PY, app.lldb_bin, err, sizeof(err)) != 0) {
        fprintf(stderr, "cgdb: %s\n", err);
        return 1;
    }
    {
        CmdResult r;
        res_init(&r);
        if (app_open_target(&app, resolved, cli.prog_args, cli.nprog_args, &r) != 0) {
            fprintf(stderr, "cgdb: cannot load '%s': %s\n", cli.program, r.error);
            res_free(&r);
            app_close(&app);
            return 1;
        }
        res_free(&r);
    }

    is_tty_out = isatty(STDOUT_FILENO);
    is_tty_in = isatty(STDIN_FILENO);

    if (cli.dump_ui) {
        rc = run_dump_ui(&app, cli.cmds, cli.ncmds, cli.rows, cli.cols, cli.pane);
    } else if (cli.batch || !is_tty_out || !is_tty_in) {
        if (cli.ncmds == 0) {
            CmdResult r;
            res_init(&r);
            app_command(&app, "status", &r);
            if (cli.json)
                print_result_json(stdout, "status", &r, &app);
            else
                print_result_text(stdout, "status", &r);
            res_free(&r);
        } else {
            rc = run_commands_batch(&app, cli.cmds, cli.ncmds, cli.json);
        }
    } else {
        rc = tui_run(&app, cli.cmds, cli.ncmds, cli.pane);
    }

    app_close(&app);
    for (i = 0; i < cli.ncmds; i++)
        stdlib_release(cli.cmds[i]);
    if (cli.cmds != (char **)0)
        stdlib_release(cli.cmds);
    return rc;
}
