/* sysmon — Real-Time Terminal UI System Monitor in Modern C+ (port of Goose sysmon).
 *
 * Features:
 *   - Live per-core & aggregate CPU usage, User/Sys breakdown, and Unicode sparkline graph
 *   - Activity-Monitor-accurate RAM breakdown (App, Wired, Compressed, Cached, Free) + Swap
 *   - Mounted disk/volume storage bars with Free & Used capacity
 *   - Interactive scrollable Process table sortable by Memory, CPU Time, or PID
 *   - 24-bit TrueColor rendering with Cyber Dark & Nord themes + zero-flicker cell diffing
 *   - CLI flags: --once (plain summary), --ansi-dump (rendered screenshot frame), --test
 */
#include "sysmon_probe.hp"
#include "sysmon_tui.hp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>

#define MAX_CORES 32
#define MAX_DISKS 8
#define MAX_PROCS 32
#define MAX_HIST 44

#define SORT_MEM 0
#define SORT_CPU 1
#define SORT_PID 2

#define KEY_UP 1001
#define KEY_DOWN 1002
#define KEY_HOME 1003
#define KEY_END 1004
#define KEY_PGUP 1005
#define KEY_PGDN 1006
#define KEY_ESC 1007
#define KEY_CTRL_C 1008

typedef struct {
    char mount[32];
    int64_t total;
    int64_t used;
    int64_t avail;
} DiskInfo;

typedef struct {
    int64_t pid;
    char name[32];
    int64_t rss;
    int64_t threads;
    int64_t cpu_ms;
} ProcInfo;

typedef struct {
    char hostname[64];
    char os_name[64];
    char cpu_model[64];
    int64_t logical_cpus;
    int64_t physical_cpus;
    int64_t uptime_s;
    int64_t total_procs;
    double load1;
    double load5;
    double load15;
    int64_t core_count;
    int64_t prev_ticks[128];
    double core_pct[32];
    double total_cpu_pct;
    double user_cpu_pct;
    double sys_cpu_pct;
    bool has_prev_ticks;
    double hist[44];
    int64_t hist_len;
    int64_t ram_total;
    int64_t ram_used;
    int64_t ram_app;
    int64_t ram_wired;
    int64_t ram_compressed;
    int64_t ram_cached;
    int64_t ram_free;
    int64_t swap_total;
    int64_t swap_used;
    int64_t disk_count;
    DiskInfo disks[8];
    int64_t proc_count;
    ProcInfo procs[32];
} SysSnapshot;

typedef struct {
    int64_t sort_mode;
    int64_t theme_idx;
    bool paused;
    int64_t rate_ms;
    int64_t last_poll_ms;
    int64_t sel;
    int64_t top;
} MonState;

static int64_t sm_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000);
}

/* ------------------------------------------------------------------ */
/* Formatting helpers                                                  */
/* ------------------------------------------------------------------ */

static void sm_fmt_two(int64_t v, char *out) {
    int64_t clamped = v % 100;
    if (clamped < 0) clamped = 0;
    if (clamped < 10) snprintf(out, 8, "0%lld", (long long)clamped);
    else snprintf(out, 8, "%lld", (long long)clamped);
}

static void sm_fmt_fixed1(double val, char *out, size_t cap) {
    double v = val < 0.0 ? 0.0 : val;
    int64_t scaled = (int64_t)llround(v * 10.0);
    int64_t whole = scaled / 10;
    int64_t frac = scaled % 10;
    if (frac < 0) frac = -frac;
    snprintf(out, cap, "%lld.%lld", (long long)whole, (long long)frac);
}

static void sm_fmt_bytes(int64_t bytes, char *out, size_t cap) {
    int64_t b = bytes < 0 ? 0 : bytes;
    const int64_t kib = 1024LL;
    const int64_t mib = 1024LL * 1024LL;
    const int64_t gib = 1024LL * 1024LL * 1024LL;
    const int64_t tib = 1024LL * 1024LL * 1024LL * 1024LL;
    char num[32];
    if (b >= tib) {
        sm_fmt_fixed1((double)b / (double)tib, num, sizeof(num));
        snprintf(out, cap, "%s TiB", num);
    } else if (b >= gib) {
        sm_fmt_fixed1((double)b / (double)gib, num, sizeof(num));
        snprintf(out, cap, "%s GiB", num);
    } else if (b >= mib) {
        sm_fmt_fixed1((double)b / (double)mib, num, sizeof(num));
        snprintf(out, cap, "%s MiB", num);
    } else if (b >= kib) {
        snprintf(out, cap, "%lld KiB", (long long)(b / kib));
    } else {
        snprintf(out, cap, "%lld B", (long long)b);
    }
}

static void sm_fmt_pct(double p, char *out, size_t cap) {
    double clamped = sm_clampd(p, 0.0, 100.0);
    char num[32];
    sm_fmt_fixed1(clamped, num, sizeof(num));
    snprintf(out, cap, "%s%%", num);
}

static void sm_fmt_uptime(int64_t sec, char *out, size_t cap) {
    int64_t s = sec < 0 ? 0 : sec;
    int64_t days = s / 86400;
    int64_t hrs = (s % 86400) / 3600;
    int64_t mins = (s % 3600) / 60;
    int64_t secs = s % 60;
    char hb[8], mb[8];
    sm_fmt_two(hrs, hb);
    sm_fmt_two(mins, mb);
    if (days > 0) {
        snprintf(out, cap, "%lldd %sh %sm", (long long)days, hb, mb);
    } else {
        char sb[8];
        sm_fmt_two(secs, sb);
        snprintf(out, cap, "%s:%s:%s", hb, mb, sb);
    }
}

static void sm_fmt_cpu_time(int64_t ms, char *out, size_t cap) {
    int64_t total_ds = (ms < 0 ? 0 : ms) / 100;
    int64_t mins = total_ds / 600;
    int64_t secs = (total_ds / 10) % 60;
    int64_t ds = total_ds % 10;
    char mb[8], sb[8];
    sm_fmt_two(mins % 60, mb);
    sm_fmt_two(secs, sb);
    if (mins >= 60) {
        snprintf(out, cap, "%lldh %sm", (long long)(mins / 60), mb);
    } else {
        char mb2[8];
        sm_fmt_two(mins, mb2);
        snprintf(out, cap, "%s:%s.%lld", mb2, sb, (long long)ds);
    }
}

/* ------------------------------------------------------------------ */
/* CPU delta math                                                      */
/* ------------------------------------------------------------------ */

static void compute_cpu_deltas(const int64_t *prev, const int64_t *cur, int64_t core_cnt,
                               double *out_pct, double *out_tot, double *out_u, double *out_s) {
    int64_t sum_user = 0;
    int64_t sum_sys = 0;
    int64_t sum_idle = 0;
    int64_t sum_tot = 0;
    for (int64_t i = 0; i < core_cnt; i++) {
        int off = (int)(i * 4);
        int64_t du = cur[off + 0] - prev[off + 0];
        int64_t ds = cur[off + 1] - prev[off + 1];
        int64_t di = cur[off + 2] - prev[off + 2];
        int64_t dn = cur[off + 3] - prev[off + 3];
        if (du < 0) du = 0;
        if (ds < 0) ds = 0;
        if (di < 0) di = 0;
        if (dn < 0) dn = 0;
        int64_t dtot = du + ds + di + dn;
        int64_t dbusy = du + ds + dn;
        out_pct[i] = dtot > 0 ? sm_clampd(((double)dbusy * 100.0) / (double)dtot, 0.0, 100.0) : 0.0;
        sum_user += du + dn;
        sum_sys += ds;
        sum_idle += di;
        sum_tot += dtot;
    }
    if (sum_tot <= 0) {
        *out_tot = 0.0;
        *out_u = 0.0;
        *out_s = 0.0;
        return;
    }
    *out_u = sm_clampd(((double)sum_user * 100.0) / (double)sum_tot, 0.0, 100.0);
    *out_s = sm_clampd(((double)sum_sys * 100.0) / (double)sum_tot, 0.0, 100.0);
    *out_tot = sm_clampd(((double)(sum_tot - sum_idle) * 100.0) / (double)sum_tot, 0.0, 100.0);
}

static void push_cpu_hist(SysSnapshot *s, double pct) {
    if (s->hist_len < MAX_HIST) {
        s->hist[s->hist_len] = pct;
        s->hist_len++;
    } else {
        for (int i = 0; i < MAX_HIST - 1; i++) s->hist[i] = s->hist[i + 1];
        s->hist[MAX_HIST - 1] = pct;
    }
}

/* ------------------------------------------------------------------ */
/* Sampling                                                            */
/* ------------------------------------------------------------------ */

static void sample_system(SysSnapshot *s, int64_t sort_mode) {
    int64_t meta[8];
    sm_probe_sys_meta(meta);
    s->logical_cpus = meta[0] > 1 ? meta[0] : 1;
    s->physical_cpus = meta[1] > 1 ? meta[1] : 1;
    s->uptime_s = meta[2];
    s->total_procs = meta[7];
    s->load1 = (double)meta[4] / 100.0;
    s->load5 = (double)meta[5] / 100.0;
    s->load15 = (double)meta[6] / 100.0;

    int64_t cur_ticks[128];
    for (int i = 0; i < 128; i++) cur_ticks[i] = 0;
    int64_t nc = sm_probe_cpu_ticks(cur_ticks, MAX_CORES);
    if (nc < 0) nc = 0;
    if (nc > MAX_CORES) nc = MAX_CORES;
    s->core_count = nc;
    if (!s->has_prev_ticks && nc > 0) {
        for (int64_t i = 0; i < nc * 4; i++) s->prev_ticks[i] = cur_ticks[i];
        usleep(60000);
        int64_t nc2 = sm_probe_cpu_ticks(cur_ticks, MAX_CORES);
        if (nc2 < 0) nc2 = 0;
        if (nc2 > MAX_CORES) nc2 = MAX_CORES;
        s->core_count = nc2;
        s->has_prev_ticks = true;
    }
    if (s->core_count > 0 && s->has_prev_ticks) {
        double tot_p = 0.0, u_p = 0.0, sys_p = 0.0;
        compute_cpu_deltas(s->prev_ticks, cur_ticks, s->core_count, s->core_pct, &tot_p, &u_p,
                           &sys_p);
        s->total_cpu_pct = tot_p;
        s->user_cpu_pct = u_p;
        s->sys_cpu_pct = sys_p;
        for (int64_t i = 0; i < s->core_count * 4; i++) s->prev_ticks[i] = cur_ticks[i];
        push_cpu_hist(s, tot_p);
    }

    int64_t mem[9];
    sm_probe_memory(mem);
    s->ram_total = mem[0];
    s->ram_used = mem[1];
    s->ram_app = mem[2];
    s->ram_wired = mem[3];
    s->ram_compressed = mem[4];
    s->ram_cached = mem[5];
    s->ram_free = mem[6];
    s->swap_total = mem[7];
    s->swap_used = mem[8];

    char mnt_buf[256];
    memset(mnt_buf, 0, sizeof(mnt_buf));
    int64_t d_stats[24];
    for (int i = 0; i < 24; i++) d_stats[i] = 0;
    int64_t dc = sm_probe_disks(mnt_buf, d_stats, MAX_DISKS);
    if (dc < 0) dc = 0;
    if (dc > MAX_DISKS) dc = MAX_DISKS;
    s->disk_count = dc;
    for (int64_t i = 0; i < dc; i++) {
        memset(s->disks[i].mount, 0, sizeof(s->disks[i].mount));
        for (int k = 0; k < 31; k++) {
            char ch = mnt_buf[i * 32 + (int64_t)k];
            if (ch == 0) break;
            s->disks[i].mount[k] = ch;
        }
        s->disks[i].mount[31] = '\0';
        s->disks[i].total = d_stats[i * 3 + 0];
        s->disks[i].used = d_stats[i * 3 + 1];
        s->disks[i].avail = d_stats[i * 3 + 2];
    }

    char pnames[1024];
    memset(pnames, 0, sizeof(pnames));
    int64_t pstats[128];
    for (int i = 0; i < 128; i++) pstats[i] = 0;
    int64_t pc = sm_probe_top_procs(pnames, pstats, MAX_PROCS, sort_mode);
    if (pc < 0) pc = 0;
    if (pc > MAX_PROCS) pc = MAX_PROCS;
    s->proc_count = pc;
    for (int64_t i = 0; i < pc; i++) {
        s->procs[i].pid = pstats[i * 4 + 0];
        memset(s->procs[i].name, 0, sizeof(s->procs[i].name));
        for (int k = 0; k < 31; k++) {
            char ch = pnames[i * 32 + (int64_t)k];
            if (ch == 0) break;
            s->procs[i].name[k] = ch;
        }
        s->procs[i].name[31] = '\0';
        s->procs[i].rss = pstats[i * 4 + 1];
        s->procs[i].threads = pstats[i * 4 + 2];
        s->procs[i].cpu_ms = pstats[i * 4 + 3];
    }
}

static void new_snapshot(SysSnapshot *s) {
    memset(s, 0, sizeof(*s));
    char hbuf[64], obuf[64], cbuf[64];
    memset(hbuf, 0, sizeof(hbuf));
    memset(obuf, 0, sizeof(obuf));
    memset(cbuf, 0, sizeof(cbuf));
    int64_t hlen = sm_probe_hostname(hbuf, 63);
    int64_t olen = sm_probe_os_name(obuf, 63);
    int64_t clen = sm_probe_cpu_model(cbuf, 63);
    if (hlen < 0) hlen = 0;
    if (olen < 0) olen = 0;
    if (clen < 0) clen = 0;
    size_t hn = (size_t)(hlen < 63 ? hlen : 63);
    size_t on = (size_t)(olen < 63 ? olen : 63);
    size_t cn = (size_t)(clen < 63 ? clen : 63);
    memcpy(s->hostname, hbuf, hn);
    s->hostname[hn] = '\0';
    memcpy(s->os_name, obuf, on);
    s->os_name[on] = '\0';
    memcpy(s->cpu_model, cbuf, cn);
    s->cpu_model[cn] = '\0';
    s->logical_cpus = 1;
    s->physical_cpus = 1;
    sample_system(s, SORT_MEM);
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */

static SmTheme get_mon_theme(int64_t idx) {
    if (idx % 2 == 1) return sm_theme_nord();
    return sm_theme_dark();
}

static uint32_t thermal_color(double pct, SmTheme th) {
    if (pct >= 80.0) return th.err;
    if (pct >= 55.0) return th.warn;
    return th.ok;
}

static const char *sort_label(int64_t mode) {
    if (mode == SORT_CPU) return "CPU";
    if (mode == SORT_PID) return "PID";
    return "MEM";
}

static void short_host(const char *h, char *out, size_t cap) {
    size_t n = strlen(h);
    const char *dot = strstr(h, ".local");
    if (dot != (const char *)0) {
        size_t pos = (size_t)(dot - h);
        if (pos > 0 && pos + 6 == n) {
            if (pos >= cap) pos = cap - 1;
            memcpy(out, h, pos);
            out[pos] = '\0';
            return;
        }
    }
    snprintf(out, cap, "%s", h);
}

static void draw_bar(SmCanvas *cv, int x, int y, int w, double frac, uint32_t fill_col,
                     uint32_t bg, uint32_t dim_col) {
    if (w <= 0) return;
    double f = sm_clampd(frac, 0.0, 1.0);
    int filled = (int)llround(f * (double)w);
    SmStyle on_st = sm_style(fill_col, bg);
    SmStyle off_st = sm_style(dim_col, bg);
    for (int i = 0; i < w; i++) {
        uint32_t ch = i < filled ? 0x2588 : 0x2591;
        sm_put(cv, x + i, y, ch, i < filled ? on_st : off_st);
    }
}

static void draw_sysmon(const SysSnapshot *s, MonState *mon, SmCanvas *cv) {
    SmTheme th = get_mon_theme(mon->theme_idx);
    uint32_t bg = th.panel_bg;
    SmStyle st_txt = sm_style(th.fg, bg);
    SmStyle st_dim = sm_style(th.dim, bg);
    SmStyle st_acc = sm_bold(sm_style(th.accent, bg));

    sm_fill_rect(cv, sm_rect(0, 0, cv->w, cv->h), ' ', sm_style(th.fg, th.bg));

    int full_h = cv->h - 1;
    if (full_h < 1) full_h = 1;
    int top_h = full_h < 3 ? full_h : 3;
    SmRect top_r = sm_rect(0, 0, cv->w, top_h);
    SmRect rest1 = sm_rect(0, top_h, cv->w, full_h - top_h);
    int mid_h = rest1.h / 2 - 1;
    if (mid_h < 6) mid_h = 6;
    if (mid_h > 10) mid_h = 10;
    if (mid_h > rest1.h) mid_h = rest1.h;
    SmRect cpu_mem_r = sm_rect(0, rest1.y, cv->w, mid_h);
    SmRect rest2 = sm_rect(0, rest1.y + mid_h, cv->w, rest1.h - mid_h);
    int want_disk_h = (int)(s->disk_count + 2);
    if (want_disk_h < 3) want_disk_h = 3;
    if (want_disk_h > 5) want_disk_h = 5;
    int disk_h = rest2.h - 5;
    if (disk_h < 3) disk_h = 3;
    if (want_disk_h < disk_h) disk_h = want_disk_h;
    if (disk_h > rest2.h) disk_h = rest2.h;
    if (disk_h < 0) disk_h = 0;
    SmRect disk_r = sm_rect(0, rest2.y, cv->w, disk_h);
    SmRect proc_r = sm_rect(0, rest2.y + disk_h, cv->w, rest2.h - disk_h);

    /* 1. Header Banner */
    SmRect hdr_in = sm_panel(cv, top_r, " HEAVEN SYSMON ", th);
    char host_sh[64];
    short_host(s->hostname, host_sh, sizeof(host_sh));
    char left_hdr[192];
    snprintf(left_hdr, sizeof(left_hdr), "%s · %s", host_sh, s->os_name);
    char up_s[64], l1[32], l5[32], l15[32], right_hdr[256];
    sm_fmt_uptime(s->uptime_s, up_s, sizeof(up_s));
    sm_fmt_fixed1(s->load1, l1, sizeof(l1));
    sm_fmt_fixed1(s->load5, l5, sizeof(l5));
    sm_fmt_fixed1(s->load15, l15, sizeof(l15));
    snprintf(right_hdr, sizeof(right_hdr), "Up %s · Load %s %s %s · %lld procs", up_s, l1, l5,
             l15, (long long)s->total_procs);
    int rw = sm_text_width(right_hdr);
    int avail = hdr_in.w - rw - 3;
    if (avail < 1) avail = 1;
    sm_ellipsis(cv, sm_rect(hdr_in.x + 1, hdr_in.y, avail, 1), hdr_in.x + 1, hdr_in.y, left_hdr,
                st_acc);
    int rrw = hdr_in.w - 1;
    if (rrw < 1) rrw = 1;
    sm_draw_text_right(cv, sm_rect(hdr_in.x, hdr_in.y, rrw, 1), hdr_in.y, right_hdr, st_txt);

    /* 2. Split CPU & Memory Panels */
    int cpu_w = (cpu_mem_r.w * 1) / 2;
    SmRect cpu_box = sm_rect(cpu_mem_r.x, cpu_mem_r.y, cpu_w, cpu_mem_r.h);
    SmRect mem_box = sm_rect(cpu_mem_r.x + cpu_w, cpu_mem_r.y, cpu_mem_r.w - cpu_w,
                             cpu_mem_r.h);
    char cpu_title_full[192];
    snprintf(cpu_title_full, sizeof(cpu_title_full), " CPU: %s (%lldP/%lldL) ", s->cpu_model,
             (long long)s->physical_cpus, (long long)s->logical_cpus);
    int max_tlen = cpu_box.w - 4;
    if (max_tlen < 12) max_tlen = 12;
    char cpu_title[192];
    size_t ctlen = strlen(cpu_title_full);
    if ((int)ctlen > max_tlen) ctlen = (size_t)max_tlen;
    memcpy(cpu_title, cpu_title_full, ctlen);
    cpu_title[ctlen] = '\0';
    SmRect cpu_in = sm_panel(cv, cpu_box, cpu_title, th);

    if (cpu_in.h >= 3 && cpu_in.w >= 20) {
        uint32_t cpu_col = thermal_color(s->total_cpu_pct, th);
        char t_pct[32];
        sm_fmt_pct(s->total_cpu_pct, t_pct, sizeof(t_pct));
        char right_cpu[128];
        snprintf(right_cpu, sizeof(right_cpu), "%s  U:%lld%% S:%lld%%", t_pct,
                 (long long)llround(s->user_cpu_pct), (long long)llround(s->sys_cpu_pct));
        sm_draw_text(cv, cpu_in, cpu_in.x + 1, cpu_in.y, "Total", sm_bold(st_txt));
        int bw = cpu_in.w - 9 - sm_text_width(right_cpu);
        if (bw < 6) bw = 6;
        draw_bar(cv, cpu_in.x + 7, cpu_in.y, bw, s->total_cpu_pct / 100.0, cpu_col, bg,
                 th.border);
        sm_draw_text_right(cv, sm_rect(cpu_in.x, cpu_in.y, cpu_in.w - 1, 1), cpu_in.y, right_cpu,
                           sm_bold(sm_style(cpu_col, bg)));

        sm_draw_text(cv, cpu_in, cpu_in.x + 1, cpu_in.y + 1, "Graph", st_dim);
        if (s->hist_len > 0 && cpu_in.w > 10) {
            int sp_w = cpu_in.w - 9;
            if (sp_w < 4) sp_w = 4;
            int hn = (int)(s->hist_len < MAX_HIST ? s->hist_len : MAX_HIST);
            sm_spark(cv, sm_rect(cpu_in.x + 7, cpu_in.y + 1, sp_w, 1), s->hist, hn, th);
        }

        int core_rows = cpu_in.h - 3;
        if (core_rows < 0) core_rows = 0;
        int cols_n = (s->core_count > (int64_t)core_rows * 2) ? 3 : 2;
        int col_w = (cpu_in.w - 2) / cols_n;
        if (col_w < 10) col_w = 10;
        int64_t max_show = s->core_count;
        int64_t cap_show = (int64_t)core_rows * cols_n;
        if (max_show > cap_show) max_show = cap_show;
        for (int64_t ci = 0; ci < max_show; ci++) {
            int r_off = (int)(ci / cols_n);
            int c_off = (int)(ci % cols_n);
            int cx = cpu_in.x + 1 + c_off * col_w;
            int cy = cpu_in.y + 3 + r_off;
            double cpct = s->core_pct[ci];
            uint32_t cc = thermal_color(cpct, th);
            char lbl[16];
            sm_fmt_two(ci, lbl);
            char lbuf[16];
            snprintf(lbuf, sizeof(lbuf), "C%s", lbl);
            char pct_raw[16], pct_s[24];
            snprintf(pct_raw, sizeof(pct_raw), "%lld%%", (long long)llround(cpct));
            int pl = (int)strlen(pct_raw);
            int pad = 4 - pl;
            if (pad < 0) pad = 0;
            int pp = 0;
            for (int k = 0; k < pad && pp < 23; k++) pct_s[pp++] = ' ';
            for (size_t k = 0; k < strlen(pct_raw) && pp < 23; k++) pct_s[pp++] = pct_raw[k];
            pct_s[pp] = '\0';
            sm_draw_text(cv, cpu_in, cx, cy, lbuf, st_dim);
            int mb_w = col_w - 10;
            if (mb_w < 3) mb_w = 3;
            draw_bar(cv, cx + 4, cy, mb_w, cpct / 100.0, cc, bg, th.border);
            sm_draw_text(cv, cpu_in, cx + 4 + mb_w + 1, cy, pct_s, sm_style(cc, bg));
        }
    }

    /* 3. Memory & Swap Panel */
    SmRect mem_in = sm_panel(cv, mem_box, " Memory & Swap ", th);
    if (mem_in.h >= 5 && mem_in.w >= 24) {
        double ram_pct = s->ram_total > 0 ? ((double)s->ram_used * 100.0) / (double)s->ram_total
                                          : 0.0;
        uint32_t ram_col = thermal_color(ram_pct, th);
        char used_s[32], total_s[32], ram_info[80], pct_s[32], free_s[32];
        sm_fmt_bytes(s->ram_used, used_s, sizeof(used_s));
        sm_fmt_bytes(s->ram_total, total_s, sizeof(total_s));
        snprintf(ram_info, sizeof(ram_info), "%s / %s", used_s, total_s);
        sm_draw_text(cv, mem_in, mem_in.x + 1, mem_in.y, "RAM ", sm_bold(st_txt));
        int rbar_w = mem_in.w - 8 - sm_text_width(ram_info);
        if (rbar_w < 6) rbar_w = 6;
        draw_bar(cv, mem_in.x + 6, mem_in.y, rbar_w, ram_pct / 100.0, ram_col, bg, th.border);
        sm_draw_text_right(cv, sm_rect(mem_in.x, mem_in.y, mem_in.w - 1, 1), mem_in.y, ram_info,
                           sm_bold(sm_style(ram_col, bg)));

        sm_fmt_pct(ram_pct, pct_s, sizeof(pct_s));
        sm_fmt_bytes(s->ram_free, free_s, sizeof(free_s));
        char row1[128];
        snprintf(row1, sizeof(row1), "Used: %s   Free: %s", pct_s, free_s);
        sm_draw_text(cv, mem_in, mem_in.x + 1, mem_in.y + 1, row1, st_dim);

        char app_s[32], wired_s[32], comp_s[32], cached_s[32];
        sm_fmt_bytes(s->ram_app, app_s, sizeof(app_s));
        sm_fmt_bytes(s->ram_wired, wired_s, sizeof(wired_s));
        sm_fmt_bytes(s->ram_compressed, comp_s, sizeof(comp_s));
        sm_fmt_bytes(s->ram_cached, cached_s, sizeof(cached_s));
        char row2[128], row3[128];
        snprintf(row2, sizeof(row2), "App: %s  Wired: %s", app_s, wired_s);
        sm_draw_text(cv, mem_in, mem_in.x + 1, mem_in.y + 2, row2, st_txt);
        snprintf(row3, sizeof(row3), "Comp: %s  Cached: %s", comp_s, cached_s);
        sm_draw_text(cv, mem_in, mem_in.x + 1, mem_in.y + 3, row3, st_txt);

        sm_hr(cv, mem_in, mem_in.y + 4, sm_style(th.border, bg));

        if (mem_in.h >= 6) {
            double sw_pct = s->swap_total > 0
                                ? ((double)s->swap_used * 100.0) / (double)s->swap_total
                                : 0.0;
            uint32_t sw_col = thermal_color(sw_pct, th);
            char sw_info[96];
            if (s->swap_total > 0) {
                char su[32], st2[32];
                sm_fmt_bytes(s->swap_used, su, sizeof(su));
                sm_fmt_bytes(s->swap_total, st2, sizeof(st2));
                snprintf(sw_info, sizeof(sw_info), "%s / %s", su, st2);
            } else {
                snprintf(sw_info, sizeof(sw_info), "0 B / 0 B (Inactive)");
            }
            sm_draw_text(cv, mem_in, mem_in.x + 1, mem_in.y + 5, "Swap", sm_bold(st_txt));
            int sbar_w = mem_in.w - 8 - sm_text_width(sw_info);
            if (sbar_w < 6) sbar_w = 6;
            draw_bar(cv, mem_in.x + 6, mem_in.y + 5, sbar_w, sw_pct / 100.0, sw_col, bg,
                     th.border);
            sm_draw_text_right(cv, sm_rect(mem_in.x, mem_in.y + 5, mem_in.w - 1, 1),
                               mem_in.y + 5, sw_info, sm_style(sw_col, bg));
        }

        if (mem_in.h >= 8) {
            char rate_s[32];
            sm_fmt_fixed1((double)mon->rate_ms / 1000.0, rate_s, sizeof(rate_s));
            char meta_line[160];
            snprintf(meta_line, sizeof(meta_line), "Sort: %s   Rate: %ss   Theme: %s",
                     sort_label(mon->sort_mode), rate_s,
                     mon->theme_idx % 2 == 1 ? "Nord" : "Cyber Dark");
            sm_draw_text(cv, mem_in, mem_in.x + 1, mem_in.y + 7, meta_line, st_acc);
        }
    }

    /* 4. Storage & Disks Panel */
    SmRect disk_in = sm_panel(cv, disk_r, " Storage & Disks ", th);
    int64_t show_disks = s->disk_count < disk_in.h ? s->disk_count : disk_in.h;
    for (int64_t di = 0; di < show_disks; di++) {
        DiskInfo d = s->disks[di];
        int dy = disk_in.y + (int)di;
        double dpct = d.total > 0 ? ((double)d.used * 100.0) / (double)d.total : 0.0;
        uint32_t dcol = thermal_color(dpct, th);
        char dpct_s[32], dused_s[32], dtot_s[32], davail_s[32], right_d[160];
        sm_fmt_pct(dpct, dpct_s, sizeof(dpct_s));
        sm_fmt_bytes(d.used, dused_s, sizeof(dused_s));
        sm_fmt_bytes(d.total, dtot_s, sizeof(dtot_s));
        sm_fmt_bytes(d.avail, davail_s, sizeof(davail_s));
        snprintf(right_d, sizeof(right_d), " %s  %s / %s  (Free: %s)", dpct_s, dused_s, dtot_s,
                 davail_s);
        int mnt_w = disk_in.w / 5;
        if (mnt_w < 8) mnt_w = 8;
        if (mnt_w > 18) mnt_w = 18;
        sm_ellipsis(cv, sm_rect(disk_in.x + 1, dy, mnt_w, 1), disk_in.x + 1, dy, d.mount,
                    sm_bold(st_txt));
        int dbar_x = disk_in.x + 1 + mnt_w + 1;
        int dbar_w = disk_in.w - mnt_w - 50;
        if (dbar_w < 8) dbar_w = 8;
        draw_bar(cv, dbar_x, dy, dbar_w, dpct / 100.0, dcol, bg, th.border);
        sm_draw_text_right(cv, sm_rect(disk_in.x, dy, disk_in.w - 1, 1), dy, right_d,
                           sm_style(dcol, bg));
    }

    /* 5. Top Processes Panel */
    char proc_title[96];
    snprintf(proc_title, sizeof(proc_title), " Top Processes (Sort: %s) ",
             sort_label(mon->sort_mode));
    SmRect proc_in = sm_panel(cv, proc_r, proc_title, th);
    if (proc_in.h >= 3 && proc_in.w >= 40) {
        int widths[6] = { 8, 0, 12, 8, 6, 11 };
        SmRect colr[16];
        sm_table_cols(proc_in, widths, 6, colr);
        const char *headers[6] = { "PID", "PROCESS NAME", "MEMORY", "MEM %", "THR", "CPU TIME" };
        SmStyle hst = sm_bold(sm_style(th.title, bg));
        for (int ci = 0; ci < 6; ci++) {
            SmRect cr = colr[ci];
            sm_draw_text(cv, cr, cr.x + 1, proc_in.y, headers[ci], hst);
        }
        sm_hr(cv, proc_in, proc_in.y + 1, sm_style(th.border, bg));

        int body_h = proc_in.h - 2;
        sm_list_scroll(&mon->sel, &mon->top, body_h, s->proc_count);

        for (int r_idx = 0; r_idx < body_h; r_idx++) {
            int64_t pidx = mon->top + r_idx;
            if (pidx >= s->proc_count) break;
            ProcInfo pr = s->procs[pidx];
            int ry = proc_in.y + 2 + r_idx;
            bool sel = (pidx == mon->sel);
            if (sel) {
                sm_fill_rect(cv, sm_rect(proc_in.x, ry, proc_in.w, 1), ' ',
                             sm_style(th.sel_fg, th.sel_bg));
            }
            uint32_t st_row_bg = sel ? th.sel_bg : bg;
            uint32_t st_row_fg = sel ? th.sel_fg : th.fg;
            SmStyle st_pid = sel ? sm_style(th.sel_fg, th.sel_bg) : sm_style(th.dim, st_row_bg);
            SmStyle st_name = sel ? sm_bold(sm_style(th.sel_fg, th.sel_bg))
                                  : sm_style(st_row_fg, st_row_bg);
            double mem_pct = s->ram_total > 0 ? ((double)pr.rss * 100.0) / (double)s->ram_total
                                              : 0.0;
            uint32_t mem_col = sel ? th.sel_fg : thermal_color(mem_pct * 4.0, th);
            SmStyle st_mem = sm_style(mem_col, st_row_bg);
            SmStyle st_cpu = sel ? sm_style(th.sel_fg, th.sel_bg) : sm_style(th.accent, st_row_bg);

            char pid_s[32], rss_s[32], mp_s[32], thr_s[32], cpu_s[32];
            snprintf(pid_s, sizeof(pid_s), "%lld", (long long)pr.pid);
            sm_fmt_bytes(pr.rss, rss_s, sizeof(rss_s));
            sm_fmt_pct(mem_pct, mp_s, sizeof(mp_s));
            snprintf(thr_s, sizeof(thr_s), "%lld", (long long)pr.threads);
            sm_fmt_cpu_time(pr.cpu_ms, cpu_s, sizeof(cpu_s));

            sm_draw_text(cv, colr[0], colr[0].x + 1, ry, pid_s, st_pid);
            int c1w = colr[1].w - 1;
            if (c1w < 1) c1w = 1;
            sm_ellipsis(cv, sm_rect(colr[1].x + 1, ry, c1w, 1), colr[1].x + 1, ry, pr.name,
                        st_name);
            sm_draw_text(cv, colr[2], colr[2].x + 1, ry, rss_s, st_mem);
            sm_draw_text(cv, colr[3], colr[3].x + 1, ry, mp_s, st_mem);
            sm_draw_text(cv, colr[4], colr[4].x + 1, ry, thr_s, st_pid);
            sm_draw_text(cv, colr[5], colr[5].x + 1, ry, cpu_s, st_cpu);
        }
    }

    /* 6. Bottom Status Bar */
    SmRect bot_r = sm_rect(0, cv->h - 1, cv->w, 1);
    char mode_tag[32];
    if (mon->paused) {
        snprintf(mode_tag, sizeof(mode_tag), "PAUSED");
    } else {
        char rate_s[32];
        sm_fmt_fixed1((double)mon->rate_ms / 1000.0, rate_s, sizeof(rate_s));
        snprintf(mode_tag, sizeof(mode_tag), "LIVE %ss", rate_s);
    }
    sm_status(cv, bot_r,
              "Q:Quit  R:Refresh  P:Pause  M/C/I:Sort(MEM/CPU/PID)  T:Theme  +/-:Rate  "
              "Up/Dn:Nav",
              mode_tag, th);
}

/* ------------------------------------------------------------------ */
/* Key handling                                                        */
/* ------------------------------------------------------------------ */

static int64_t sm_wrap_i64(int64_t v, int64_t n) {
    if (n <= 0) return 0;
    int64_t r = v % n;
    if (r < 0) r += n;
    return r;
}

static void sm_table_key(MonState *mon, int key, int64_t rows) {
    if (rows <= 0) return;
    bool moved = true;
    if (key == KEY_DOWN) mon->sel += 1;
    else if (key == KEY_UP) mon->sel -= 1;
    else if (key == KEY_HOME) mon->sel = 0;
    else if (key == KEY_END) mon->sel = rows - 1;
    else if (key == KEY_PGDN) mon->sel += 10;
    else if (key == KEY_PGUP) mon->sel -= 10;
    else moved = false;
    if (moved) mon->sel = sm_wrap_i64(mon->sel, rows);
}

static void handle_key(SysSnapshot *s, MonState *mon, int key, bool *running, int64_t now_ms) {
    if (key == KEY_CTRL_C || key == 'q' || key == 'Q' || key == KEY_ESC) {
        *running = false;
        return;
    }
    if (key == 'p' || key == 'P' || key == ' ') {
        mon->paused = !mon->paused;
        return;
    }
    if (key == 'r' || key == 'R') {
        sample_system(s, mon->sort_mode);
        mon->last_poll_ms = now_ms;
        return;
    }
    if (key == 'm' || key == 'M') {
        mon->sort_mode = SORT_MEM;
        sample_system(s, mon->sort_mode);
        mon->sel = 0;
        mon->top = 0;
        return;
    }
    if (key == 'c' || key == 'C') {
        mon->sort_mode = SORT_CPU;
        sample_system(s, mon->sort_mode);
        mon->sel = 0;
        mon->top = 0;
        return;
    }
    if (key == 'i' || key == 'I') {
        mon->sort_mode = SORT_PID;
        sample_system(s, mon->sort_mode);
        mon->sel = 0;
        mon->top = 0;
        return;
    }
    if (key == 't' || key == 'T') {
        mon->theme_idx = (mon->theme_idx + 1) % 2;
        return;
    }
    if (key == '+' || key == '=') {
        mon->rate_ms -= 500;
        if (mon->rate_ms < 500) mon->rate_ms = 500;
        return;
    }
    if (key == '-' || key == '_') {
        mon->rate_ms += 500;
        if (mon->rate_ms > 3000) mon->rate_ms = 3000;
        return;
    }
    sm_table_key(mon, key, s->proc_count);
}

/* ------------------------------------------------------------------ */
/* Plain output and self-tests                                         */
/* ------------------------------------------------------------------ */

static void sm_gp(const char *s) {
    fputs(s, stdout);
    fputc('\n', stdout);
}

static void print_once(const SysSnapshot *s) {
    char line[1024];
    snprintf(line, sizeof(line), "HEAVEN SYSMON — %s (%s)\n", s->hostname, s->os_name);
    sm_gp(line);
    char pct[32], u[32], sy[32];
    sm_fmt_pct(s->total_cpu_pct, pct, sizeof(pct));
    sm_fmt_pct(s->user_cpu_pct, u, sizeof(u));
    sm_fmt_pct(s->sys_cpu_pct, sy, sizeof(sy));
    snprintf(line, sizeof(line), "CPU   : %s (%lldP / %lldL)  |  Usage: %s (User %s, Sys %s)\n",
             s->cpu_model, (long long)s->physical_cpus, (long long)s->logical_cpus, pct, u, sy);
    sm_gp(line);
    char up[32], l1[32], l5[32], l15[32];
    sm_fmt_uptime(s->uptime_s, up, sizeof(up));
    sm_fmt_fixed1(s->load1, l1, sizeof(l1));
    sm_fmt_fixed1(s->load5, l5, sizeof(l5));
    sm_fmt_fixed1(s->load15, l15, sizeof(l15));
    snprintf(line, sizeof(line), "Uptime: %s  |  Load: %s, %s, %s  |  Procs: %lld\n", up, l1, l5,
             l15, (long long)s->total_procs);
    sm_gp(line);
    char ru[32], rt[32], ra[32], rw[32], rc[32], rcm[32], rf[32];
    sm_fmt_bytes(s->ram_used, ru, sizeof(ru));
    sm_fmt_bytes(s->ram_total, rt, sizeof(rt));
    sm_fmt_bytes(s->ram_app, ra, sizeof(ra));
    sm_fmt_bytes(s->ram_wired, rw, sizeof(rw));
    sm_fmt_bytes(s->ram_compressed, rcm, sizeof(rcm));
    sm_fmt_bytes(s->ram_cached, rc, sizeof(rc));
    sm_fmt_bytes(s->ram_free, rf, sizeof(rf));
    snprintf(line, sizeof(line),
             "RAM   : %s / %s  (App %s, Wired %s, Compr %s, Cached %s, Free %s)\n", ru, rt, ra,
             rw, rcm, rc, rf);
    sm_gp(line);
    char su[32], st2[32];
    sm_fmt_bytes(s->swap_used, su, sizeof(su));
    sm_fmt_bytes(s->swap_total, st2, sizeof(st2));
    snprintf(line, sizeof(line), "Swap  : %s / %s\n", su, st2);
    sm_gp(line);
    sm_gp("Disks :\n");
    for (int64_t di = 0; di < s->disk_count; di++) {
        DiskInfo d = s->disks[di];
        double pct = d.total > 0 ? ((double)d.used * 100.0) / (double)d.total : 0.0;
        char du[32], dt[32], da[32], dp[32];
        sm_fmt_bytes(d.used, du, sizeof(du));
        sm_fmt_bytes(d.total, dt, sizeof(dt));
        sm_fmt_bytes(d.avail, da, sizeof(da));
        sm_fmt_pct(pct, dp, sizeof(dp));
        snprintf(line, sizeof(line), "  %s  %s / %s (%s, Free %s)\n", d.mount, du, dt, dp, da);
        sm_gp(line);
    }
    sm_gp("Top Processes:\n");
    int64_t limit = s->proc_count < 8 ? s->proc_count : 8;
    for (int64_t pi = 0; pi < limit; pi++) {
        ProcInfo p = s->procs[pi];
        char rss[32], cpu[32];
        sm_fmt_bytes(p.rss, rss, sizeof(rss));
        sm_fmt_cpu_time(p.cpu_ms, cpu, sizeof(cpu));
        snprintf(line, sizeof(line), "  %lld\t%s\t%s\tCPU %s\n", (long long)p.pid, p.name, rss,
                 cpu);
        sm_gp(line);
    }
}

static void screen_text(const SmCanvas *c, char *out, size_t cap) {
    uint8_t *u = (uint8_t *)out;
    size_t p = 0;
    for (int y = 0; y < c->h; y++) {
        for (int x = 0; x < c->w; x++) {
            uint32_t cp = c->cells[y * c->w + x].ch;
            if (cp == 0) cp = ' ';
            if (p + 5 >= cap) break;
            if (cp < 0x80) {
                u[p++] = (uint8_t)cp;
            } else if (cp < 0x800) {
                u[p++] = (uint8_t)(0xC0 | (cp >> 6));
                u[p++] = (uint8_t)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                u[p++] = (uint8_t)(0xE0 | (cp >> 12));
                u[p++] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
                u[p++] = (uint8_t)(0x80 | (cp & 0x3F));
            } else {
                u[p++] = (uint8_t)(0xF0 | (cp >> 18));
                u[p++] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
                u[p++] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
                u[p++] = (uint8_t)(0x80 | (cp & 0x3F));
            }
        }
        if (p + 2 < cap) u[p++] = '\n';
    }
    u[p] = 0;
}

static void dump_ansi_frame(void) {
    SysSnapshot snap;
    new_snapshot(&snap);
    double base_cpu = snap.total_cpu_pct > 6.0 ? snap.total_cpu_pct : 6.0;
    snap.hist_len = 0;
    for (int i = 0; i < 36; i++) {
        double wave = sin((double)i * 0.42) * 5.0 + cos((double)i * 0.19) * 3.0;
        push_cpu_hist(&snap, sm_clampd(base_cpu + wave, 2.0, 96.0));
    }
    push_cpu_hist(&snap, snap.total_cpu_pct);

    MonState mon;
    mon.sort_mode = SORT_MEM;
    mon.theme_idx = 0;
    mon.paused = false;
    mon.rate_ms = 1000;
    mon.last_poll_ms = 0;
    mon.sel = 0;
    mon.top = 0;

    SmCanvas cv;
    sm_canvas_alloc(&cv, 96, 28);
    sm_canvas_clear(&cv, sm_style(sm_rgb(214, 222, 235), sm_rgb(11, 14, 22)));
    draw_sysmon(&snap, &mon, &cv);
    SmBuf out;
    sm_buf_init(&out);
    SmCell *front = (SmCell *)malloc(sizeof(SmCell) * (size_t)(cv.w * cv.h));
    if (front != (SmCell *)0) {
        sm_invalidate_front(front, cv.w * cv.h);
        sm_present(&out, &cv, front, cv.w * cv.h);
        if (out.count > 0) fwrite(out.data, 1, out.count, stdout);
        fflush(stdout);
        free(front);
    }
    sm_buf_free(&out);
    sm_canvas_free(&cv);
}

static bool sm_check(bool ok, const char *msg) {
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", msg);
        return false;
    }
    return true;
}

static int run_tests(void) {
    char b[64];
    sm_fmt_bytes(512, b, sizeof(b));
    if (!sm_check(strcmp(b, "512 B") == 0, "format_bytes small failed")) return 1;
    sm_fmt_bytes(1024 * 1024 * 16, b, sizeof(b));
    if (!sm_check(strcmp(b, "16.0 MiB") == 0, "format_bytes MiB failed")) return 1;
    sm_fmt_bytes(2LL * 1024 * 1024 * 1024, b, sizeof(b));
    if (!sm_check(strcmp(b, "2.0 GiB") == 0, "format_bytes GiB failed")) return 1;
    sm_fmt_uptime(3665, b, sizeof(b));
    if (!sm_check(strcmp(b, "01:01:05") == 0, "format_uptime HH:MM:SS failed")) return 1;
    sm_fmt_uptime(90060, b, sizeof(b));
    if (!sm_check(strcmp(b, "1d 01h 01m") == 0, "format_uptime days failed")) return 1;
    sm_fmt_cpu_time(123400, b, sizeof(b));
    if (!sm_check(strcmp(b, "02:03.4") == 0, "format_cpu_time failed")) return 1;

    int64_t p_t[8] = { 100, 50, 1000, 0, 200, 0, 2000, 0 };
    int64_t c_t[8] = { 130, 70, 1050, 0, 215, 10, 2075, 0 };
    double out_c[32];
    double tot_p = 0.0, u_p = 0.0, s_p = 0.0;
    compute_cpu_deltas(p_t, c_t, 2, out_c, &tot_p, &u_p, &s_p);
    if (!sm_check(fabs(out_c[0] - 50.0) < 0.01 && fabs(out_c[1] - 25.0) < 0.01,
                  "per-core delta math failed"))
        return 1;
    if (!sm_check(fabs(tot_p - 37.5) < 0.01 && fabs(u_p - 22.5) < 0.01 &&
                      fabs(s_p - 15.0) < 0.01,
                  "aggregate CPU user/sys delta math failed"))
        return 1;

    SysSnapshot snap;
    new_snapshot(&snap);
    if (!sm_check(snap.hostname[0] != '\0' && snap.os_name[0] != '\0' &&
                      snap.cpu_model[0] != '\0',
                  "host/os/cpu metadata probe returned empty string"))
        return 1;
    if (!sm_check(snap.core_count >= 1 && snap.logical_cpus >= 1, "expected >= 1 CPU core"))
        return 1;
    if (!sm_check(snap.ram_total > 0 && snap.ram_used >= 0 && snap.ram_used <= snap.ram_total,
                  "RAM telemetry values out of range"))
        return 1;
    if (!sm_check(snap.disk_count >= 1 && snap.disks[0].total > 0,
                  "expected >= 1 mounted disk with total > 0"))
        return 1;
    if (!sm_check(snap.proc_count >= 1 && snap.procs[0].pid > 0,
                  "expected >= 1 running process"))
        return 1;

    SysSnapshot snap_tui;
    new_snapshot(&snap_tui);
    MonState mon;
    mon.sort_mode = SORT_MEM;
    mon.theme_idx = 0;
    mon.paused = false;
    mon.rate_ms = 1000;
    mon.last_poll_ms = 0;
    mon.sel = 0;
    mon.top = 0;
    bool running = true;
    SmCanvas cv;
    sm_canvas_alloc(&cv, 96, 28);
    const char *keys = "cmt";
    for (size_t i = 0; i < strlen(keys); i++) {
        sm_canvas_clear(&cv, sm_style(sm_rgb(214, 222, 235), sm_rgb(11, 14, 22)));
        handle_key(&snap_tui, &mon, (int)(unsigned char)keys[i], &running, 0);
        draw_sysmon(&snap_tui, &mon, &cv);
    }
    if (!sm_check(mon.sort_mode == SORT_MEM && mon.theme_idx == 1,
                  "hotkey sort/theme toggle state mismatch"))
        return 1;
    char *txt = (char *)malloc(96 * 28 * 4 + 64);
    if (txt == (char *)0) return 1;
    screen_text(&cv, txt, 96 * 28 * 4 + 64);
    bool ok = sm_check(strstr(txt, "HEAVEN SYSMON") != (char *)0,
                       "sysmon screen missing header title") &&
              sm_check(strstr(txt, "CPU:") != (char *)0 &&
                           strstr(txt, "Memory & Swap") != (char *)0,
                       "sysmon screen missing CPU/Memory panels") &&
              sm_check(strstr(txt, "Storage & Disks") != (char *)0 &&
                           strstr(txt, "Top Processes") != (char *)0,
                       "sysmon screen missing Disks/Processes");
    free(txt);
    sm_canvas_free(&cv);
    if (!ok) return 1;

    sm_gp("PASS sysmon (native OS probes, CPU/RAM/Disk/Proc telemetry, formatting, headless TUI)\n");
    return 0;
}

/* ------------------------------------------------------------------ */
/* Interactive loop                                                    */
/* ------------------------------------------------------------------ */

static bool term_size(int *w, int *h) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *w = (int)ws.ws_col;
        *h = (int)ws.ws_row;
        return true;
    }
    *w = 80;
    *h = 24;
    return false;
}

static void write_all(const uint8_t *data, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t got = write(STDOUT_FILENO, data + off, n - off);
        if (got <= 0) return;
        off += (size_t)got;
    }
}

static int decode_keys(const uint8_t *buf, int n, int *keys, int max_keys) {
    int kc = 0;
    int i = 0;
    while (i < n && kc < max_keys) {
        uint8_t c = buf[i];
        if (c == 0x1b) {
            if (i + 2 < n && buf[i + 1] == '[') {
                uint8_t code = buf[i + 2];
                if (code == 'A') {
                    keys[kc++] = KEY_UP;
                    i += 3;
                    continue;
                }
                if (code == 'B') {
                    keys[kc++] = KEY_DOWN;
                    i += 3;
                    continue;
                }
                if (code == 'H') {
                    keys[kc++] = KEY_HOME;
                    i += 3;
                    continue;
                }
                if (code == 'F') {
                    keys[kc++] = KEY_END;
                    i += 3;
                    continue;
                }
                if (code == '5' && i + 3 < n && buf[i + 3] == '~') {
                    keys[kc++] = KEY_PGUP;
                    i += 4;
                    continue;
                }
                if (code == '6' && i + 3 < n && buf[i + 3] == '~') {
                    keys[kc++] = KEY_PGDN;
                    i += 4;
                    continue;
                }
                i += 3;
                continue;
            }
            keys[kc++] = KEY_ESC;
            i++;
            continue;
        }
        if (c == 3) {
            keys[kc++] = KEY_CTRL_C;
            i++;
            continue;
        }
        if (c >= 0x20 && c < 0x7f) {
            keys[kc++] = (int)c;
        }
        i++;
    }
    return kc;
}

static int run_interactive(void) {
    if (isatty(STDIN_FILENO) != 1 || isatty(STDOUT_FILENO) != 1) {
        fputs("sysmon: open requires an interactive terminal (or run with --once / --test / "
              "--ansi-dump)\n",
              stderr);
        return 1;
    }
    struct termios saved;
    if (tcgetattr(STDIN_FILENO, &saved) != 0) {
        fputs("sysmon: open requires an interactive terminal (or run with --once / --test / "
              "--ansi-dump)\n",
              stderr);
        return 1;
    }
    struct termios raw = saved;
    cfmakeraw(&raw);
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) return 1;
    const char *begin = "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[0m\x1b[2J\x1b[H";
    write_all((const uint8_t *)begin, strlen(begin));

    int tw = 80, th = 24;
    term_size(&tw, &th);
    SmCanvas cv;
    sm_canvas_alloc(&cv, tw, th);
    SmCell *front = (SmCell *)malloc(sizeof(SmCell) * (size_t)(tw * th));
    int front_n = front != (SmCell *)0 ? tw * th : 0;
    if (front != (SmCell *)0) sm_invalidate_front(front, front_n);
    SmBuf out;
    sm_buf_init(&out);

    SysSnapshot snap;
    new_snapshot(&snap);
    MonState mon;
    mon.sort_mode = SORT_MEM;
    mon.theme_idx = 0;
    mon.paused = false;
    mon.rate_ms = 1000;
    mon.last_poll_ms = sm_now_ms();
    mon.sel = 0;
    mon.top = 0;

    bool running = true;
    uint8_t inbuf[64];
    while (running) {
        int64_t now = sm_now_ms();
        int nw = tw, nh = th;
        term_size(&nw, &nh);
        if (nw != cv.w || nh != cv.h) {
            tw = nw;
            th = nh;
            sm_canvas_resize(&cv, tw, th);
            free(front);
            front = (SmCell *)malloc(sizeof(SmCell) * (size_t)(tw * th));
            front_n = front != (SmCell *)0 ? tw * th : 0;
            if (front != (SmCell *)0) sm_invalidate_front(front, front_n);
        }

        struct pollfd pfd;
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 40);
        if (pr < 0) {
            if (errno == EINTR) continue;
            running = false;
            break;
        }
        if (pr > 0 && (pfd.revents & POLLIN) != 0) {
            ssize_t got = read(STDIN_FILENO, inbuf, sizeof(inbuf));
            if (got <= 0) {
                running = false;
                break;
            }
            int keys[32];
            int kc = decode_keys(inbuf, (int)got, keys, 32);
            for (int i = 0; i < kc && running; i++) {
                handle_key(&snap, &mon, keys[i], &running, now);
            }
        }

        now = sm_now_ms();
        if (running && !mon.paused && (now - mon.last_poll_ms >= mon.rate_ms)) {
            sample_system(&snap, mon.sort_mode);
            mon.last_poll_ms = now;
        }
        if (!running) break;

        SmTheme th = get_mon_theme(mon.theme_idx);
        sm_canvas_clear(&cv, sm_style(th.fg, th.bg));
        draw_sysmon(&snap, &mon, &cv);
        out.count = 0;
        if (front != (SmCell *)0) {
            sm_present(&out, &cv, front, front_n);
            if (out.count > 0) write_all(out.data, out.count);
        }
    }

    const char *end = "\x1b[0m\x1b[?1000l\x1b[?1002l\x1b[?1006l\x1b[?7h\x1b[?25h\x1b[?1049l";
    write_all((const uint8_t *)end, strlen(end));
    tcsetattr(STDIN_FILENO, TCSANOW, &saved);
    free(front);
    sm_buf_free(&out);
    sm_canvas_free(&cv);
    return 0;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--test") == 0) return run_tests();
        if (strcmp(argv[i], "--once") == 0) {
            SysSnapshot s;
            new_snapshot(&s);
            print_once(&s);
            return 0;
        }
        if (strcmp(argv[i], "--ansi-dump") == 0) {
            dump_ansi_frame();
            return 0;
        }
    }
    return run_interactive();
}
