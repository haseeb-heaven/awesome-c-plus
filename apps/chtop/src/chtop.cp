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

static void utf8_put(char *out, unsigned int v) {
    unsigned char b = (unsigned char)(v & 0xFFu);
    memcpy(out, &b, 1u);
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
/* Data model                                                          */
/* ------------------------------------------------------------------ */

typedef struct Proc {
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
} Proc;

typedef struct ThreadInfo {
    uint64_t tid;
    int pid;
    char name[32];
    char state;
    double cpu_pct;
    uint64_t cpu_ns;
} ThreadInfo;

typedef struct SysStats {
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
} SysStats;

typedef struct PrevCpu {
    int pid;
    uint64_t cpu_ns;
} PrevCpu;

typedef struct PrevThreadCpu {
    uint64_t tid;
    uint64_t cpu_ns;
} PrevThreadCpu;

#define SORT_CPU 0
#define SORT_MEM 1
#define SORT_PID 2
#define SORT_THREADS 3
#define SORT_NAME 4
#define SORT_USER 5
#define SORT_STATE 6
#define SORT_TIME 7

typedef struct ChtopState {
    int delay_ms;
    int sort_key;
    int sort_desc;
    int tree;
    int filter_on;
    char filter[64];
    char user_filter[32];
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
    char msg[160];
    uint32_t msg_until;
    int nprocs;
    Proc procs[MAX_PROCS];
    Proc prev_procs[MAX_PROCS];
    int nprev;
    SysStats sys;
    SysStats prev_sys;
    int have_prev_sys;
    int vis[MAX_PROCS];
    int vdepth[MAX_PROCS];
    int nvis;
    ThreadInfo threads[MAX_THREADS];
    PrevThreadCpu prev_threads[MAX_THREADS];
    int nprev_threads;
    int nthr;
    int thr_sel;
    uint64_t last_scan_ns;
    uint64_t prev_scan_ns;
    int interactive;
    int quit;
} ChtopState;

/* ------------------------------------------------------------------ */
/* Formatters and shared pure helpers (unit-tested by --selftest)      */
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

static int proc_matches(const Proc *p, const char *filter, const char *user_filter) {
    if (user_filter != (const char *)0 && user_filter[0] != '\0') {
        if (strcmp(p->user, user_filter) != 0)
            return 0;
    }
    if (filter != (const char *)0 && filter[0] != '\0') {
        if (!contains_ci(p->comm, filter) && !contains_ci(p->user, filter)) {
            char pids[24];
            snprintf(pids, sizeof pids, "%d", p->pid);
            if (strcmp(pids, filter) != 0)
                return 0;
        }
    }
    return 1;
}

static int proc_cmp(const Proc *a, const Proc *b, int key) {
    switch (key) {
    case SORT_CPU: {
        if (a->cpu_pct < b->cpu_pct)
            return -1;
        if (a->cpu_pct > b->cpu_pct)
            return 1;
        return a->pid - b->pid;
    }
    case SORT_MEM:
        if (a->rss_kb < b->rss_kb)
            return -1;
        if (a->rss_kb > b->rss_kb)
            return 1;
        return a->pid - b->pid;
    case SORT_PID:
        return a->pid - b->pid;
    case SORT_THREADS:
        if (a->threads != b->threads)
            return a->threads - b->threads;
        return a->pid - b->pid;
    case SORT_NAME: {
        int c = strcasecmp(a->comm, b->comm);
        if (c != 0)
            return c;
        return a->pid - b->pid;
    }
    case SORT_USER: {
        int c = strcasecmp(a->user, b->user);
        if (c != 0)
            return c;
        return a->pid - b->pid;
    }
    case SORT_STATE: {
        int c = (int)a->state - (int)b->state;
        if (c != 0)
            return c;
        return a->pid - b->pid;
    }
    case SORT_TIME:
        if (a->cpu_ns < b->cpu_ns)
            return -1;
        if (a->cpu_ns > b->cpu_ns)
            return 1;
        return a->pid - b->pid;
    }
    return 0;
}

/* Build the visible list: filter, sort, then (optionally) tree order. */
static void build_visible(ChtopState *st) {
    int i;
    int n = 0;
    static int idx[MAX_PROCS];
    for (i = 0; i < st->nprocs; i++) {
        if (proc_matches(&st->procs[i], st->filter_on ? st->filter : "", st->user_filter)) {
            idx[n] = i;
            n++;
        }
    }
    if (!st->tree) {
        int k;
        for (k = 1; k < n; k++) {
            int cur = idx[k];
            int j = k - 1;
            while (j >= 0) {
                int c = proc_cmp(&st->procs[idx[j]], &st->procs[cur], st->sort_key);
                if (st->sort_desc)
                    c = -c;
                if (c > 0) {
                    idx[j + 1] = idx[j];
                    j--;
                } else {
                    break;
                }
            }
            idx[j + 1] = cur;
        }
        st->nvis = n;
        for (i = 0; i < n; i++) {
            st->vis[i] = idx[i];
            st->vdepth[i] = 0;
        }
        return;
    }
    /* tree order: sort by pid, then DFS from roots with children in pid order */
    {
        int k;
        for (k = 1; k < n; k++) {
            int cur = idx[k];
            int j = k - 1;
            while (j >= 0 && st->procs[idx[j]].pid > st->procs[cur].pid) {
                idx[j + 1] = idx[j];
                j--;
            }
            idx[j + 1] = cur;
        }
        static int emitted[MAX_PROCS];
        static int stack_pos[STACK_MAX];
        static int stack_depth[STACK_MAX];
        static int order[MAX_PROCS];
        static int depth[MAX_PROCS];
        int sp = 0;
        int out = 0;
        for (i = 0; i < n; i++)
            emitted[i] = 0;
        for (k = n - 1; k >= 0; k--) {
            int pidx = idx[k];
            int ppid = st->procs[pidx].ppid;
            int has_parent = 0;
            if (ppid != st->procs[pidx].pid) {
                for (int q = 0; q < n; q++) {
                    if (idx[q] != pidx && st->procs[idx[q]].pid == ppid) {
                        has_parent = 1;
                        break;
                    }
                }
            }
            if (!has_parent && sp < STACK_MAX) {
                stack_pos[sp] = k;
                stack_depth[sp] = 0;
                sp++;
            }
        }
        while (sp > 0 && out < MAX_PROCS) {
            sp--;
            int pos = stack_pos[sp];
            int d = stack_depth[sp];
            if (emitted[pos])
                continue;
            emitted[pos] = 1;
            order[out] = idx[pos];
            depth[out] = d;
            out++;
            int mypid = st->procs[idx[pos]].pid;
            for (k = n - 1; k >= 0; k--) {
                if (!emitted[k] && k != pos && st->procs[idx[k]].ppid == mypid && sp < STACK_MAX) {
                    stack_pos[sp] = k;
                    stack_depth[sp] = d + 1;
                    sp++;
                }
            }
        }
        for (k = 0; k < n && out < MAX_PROCS; k++) {
            if (!emitted[k]) {
                order[out] = idx[k];
                depth[out] = 0;
                out++;
            }
        }
        st->nvis = out;
        for (i = 0; i < out; i++) {
            st->vis[i] = order[i];
            st->vdepth[i] = depth[i];
        }
    }
}

/* ------------------------------------------------------------------ */
/* Platform backends                                                   */
/* ------------------------------------------------------------------ */

typedef struct UserEnt {
    int uid;
    char name[24];
} UserEnt;

static UserEnt g_users[64];
static int g_nusers = 0;

static const char *user_name_for(int uid) {
    int i;
    for (i = 0; i < g_nusers; i++) {
        if (g_users[i].uid == uid)
            return g_users[i].name;
    }
    const char *name = "?";
    char buf[64];
    struct passwd *pw = getpwuid((uid_t)uid);
    if (pw != (struct passwd *)0)
        name = pw->pw_name;
#ifdef __APPLE__
    else {
        struct passwd pwd;
        if (getpwuid_r((uid_t)uid, &pwd, buf, sizeof buf, &pw) == 0 && pw != (struct passwd *)0)
            name = pw->pw_name;
    }
#else
    (void)buf;
#endif
    if (g_nusers < 64) {
        g_users[g_nusers].uid = uid;
        strncpy(g_users[g_nusers].name, name, sizeof(g_users[g_nusers].name) - 1);
        g_users[g_nusers].name[sizeof(g_users[g_nusers].name) - 1] = '\0';
        g_nusers++;
        return g_users[g_nusers - 1].name;
    }
    return name;
}

static void lookup_prev_cpu(ChtopState *st, int pid, uint64_t *prev_ns, int *found) {
    int i;
    *found = 0;
    *prev_ns = 0;
    for (i = 0; i < st->nprev; i++) {
        if (st->prev_procs[i].pid == pid) {
            *prev_ns = st->prev_procs[i].cpu_ns;
            *found = 1;
            return;
        }
    }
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

static void scan_procs(ChtopState *st, SysStats *scan) {
    int pids[MAX_PROCS];
    int bytes = proc_listallpids(pids, (int)sizeof(pids));
    int n = bytes > 0 ? bytes / (int)sizeof(int) : 0;
    int i;
    int out = 0;
    uint64_t now = chtop_now_ns();
    uint64_t elapsed = st->prev_scan_ns > 0 && now > st->prev_scan_ns ? now - st->prev_scan_ns : 0;
    for (i = 0; i < n && out < MAX_PROCS; i++) {
        int pid = pids[i];
        struct proc_taskinfo ti;
        struct proc_bsdinfo bi;
        if (proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &ti, sizeof ti) <= 0)
            continue;
        memset(&bi, 0, sizeof bi);
        proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bi, sizeof bi);
        Proc *p = &st->procs[out];
        memset(p, 0, sizeof(*p));
        p->pid = pid;
        p->ppid = (int)bi.pbi_ppid;
        p->uid = (int)bi.pbi_uid;
        strncpy(p->user, user_name_for(p->uid), sizeof(p->user) - 1);
        p->state = mac_state_char(bi.pbi_status);
        p->threads = ti.pti_threadnum;
        p->rss_kb = (uint64_t)(ti.pti_resident_size / 1024ull);
        p->vsz_kb = (uint64_t)(ti.pti_virtual_size / 1024ull);
        p->cpu_ns = ti.pti_total_user + ti.pti_total_system;
        p->start_time = (uint64_t)bi.pbi_start_tvsec;
        p->cpu_pct = 0.0;
        if (pid == 0) {
            strncpy(p->comm, "kernel_task", sizeof(p->comm) - 1);
        } else {
            char path[PROC_PIDPATHINFO_MAXSIZE];
            int r = proc_pidpath(pid, path, sizeof(path));
            if (r > 0) {
                const char *slash = strrchr(path, '/');
                snprintf(p->comm, sizeof(p->comm), "%s", slash != (const char *)0 ? slash + 1 : path);
            } else if (bi.pbi_name[0] != '\0') {
                snprintf(p->comm, sizeof(p->comm), "%s", bi.pbi_name);
            } else {
                snprintf(p->comm, sizeof(p->comm), "%s", bi.pbi_comm);
            }
        }
        uint64_t prev_ns = 0;
        int found = 0;
        lookup_prev_cpu(st, pid, &prev_ns, &found);
        if (found && elapsed > 0 && p->cpu_ns > prev_ns) {
            p->cpu_pct = (double)(p->cpu_ns - prev_ns) * 100.0 / (double)elapsed;
        }
        out++;
    }
    st->nprocs = out;
    if (scan != (SysStats *)0) {
        scan->nproc = out;
        for (i = 0; i < out; i++) {
            if (st->procs[i].state == 'R')
                scan->nrunning++;
            if (st->procs[i].state == 'Z')
                scan->nzombie++;
            scan->nthreads += st->procs[i].threads;
        }
    }
}

static void scan_system(ChtopState *st, SysStats *scan) {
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
        if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vm, &count) == KERN_SUCCESS) {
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
        static host_cpu_load_info_data_t prev_ci;
        static int have_prev = 0;
        if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, (host_info_t)&ci, &count) == KERN_SUCCESS) {
            if (have_prev) {
                uint64_t u = (uint64_t)(ci.cpu_ticks[CPU_STATE_USER] - prev_ci.cpu_ticks[CPU_STATE_USER]);
                uint64_t s = (uint64_t)(ci.cpu_ticks[CPU_STATE_SYSTEM] - prev_ci.cpu_ticks[CPU_STATE_SYSTEM]);
                uint64_t n = (uint64_t)(ci.cpu_ticks[CPU_STATE_NICE] - prev_ci.cpu_ticks[CPU_STATE_NICE]);
                uint64_t id = (uint64_t)(ci.cpu_ticks[CPU_STATE_IDLE] - prev_ci.cpu_ticks[CPU_STATE_IDLE]);
                uint64_t tot = u + s + n + id;
                scan->cpu_pct = tot > 0 ? (double)(u + s + n) * 100.0 / (double)tot : 0.0;
            }
            prev_ci = ci;
            have_prev = 1;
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
#else
/* Linux: read /proc. The pure parsers are exposed for --selftest. */

static uint64_t read_uptime_s(void) {
    FILE *f = fopen("/proc/uptime", "r");
    if (f == (FILE *)0)
        return 0;
    double up = 0.0;
    if (fscanf(f, "%lf", &up) != 1)
        up = 0.0;
    fclose(f);
    return (uint64_t)up;
}

static int read_first_line(const char *path, char *out, int outsz) {
    FILE *f = fopen(path, "r");
    if (f == (FILE *)0)
        return -1;
    int ok = fgets(out, outsz, f) != (char *)0 ? 0 : -1;
    fclose(f);
    return ok;
}

static int read_uid_from_status(const char *path, int *uid) {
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

static void scan_procs(ChtopState *st, SysStats *scan) {
    uint64_t now = chtop_now_ns();
    uint64_t elapsed = st->prev_scan_ns > 0 && now > st->prev_scan_ns ? now - st->prev_scan_ns : 0;
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0)
        hz = 100;
    if (scan != (SysStats *)0) {
        scan->nproc = 0;
        scan->nrunning = 0;
        scan->nzombie = 0;
        scan->nthreads = 0;
    }
    DIR *d = opendir("/proc");
    int out = 0;
    if (d != (DIR *)0) {
        struct dirent *de;
        while ((de = readdir(d)) != (struct dirent *)0 && out < MAX_PROCS) {
            if (!isdigit((unsigned char)de->d_name[0]))
                continue;
            int pid = atoi(de->d_name);
            char path[128];
            char line[1024];
            snprintf(path, sizeof path, "/proc/%d/stat", pid);
            if (read_first_line(path, line, 1024) != 0)
                continue;
            int ppid = 0;
            char state = '?';
            uint64_t utime = 0;
            uint64_t stime = 0;
            int nthreads = 0;
            uint64_t rss_pages = 0;
            if (parse_proc_stat_line(line, &ppid, &state, &utime, &stime, &nthreads, &rss_pages) != 0)
                continue;
            Proc *p = &st->procs[out];
            memset(p, 0, sizeof(*p));
            p->pid = pid;
            p->ppid = ppid;
            p->state = state;
            p->threads = nthreads;
            p->cpu_ns = (utime + stime) * (1000000000ull / (uint64_t)hz);
            p->rss_kb = rss_pages * 4ull;
            snprintf(path, sizeof path, "/proc/%d/comm", pid);
            if (read_first_line(path, line, 1024) == 0) {
                size_t l = strlen(line);
                while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
                    line[--l] = '\0';
                strncpy(p->comm, line, sizeof(p->comm) - 1);
            }
            snprintf(path, sizeof path, "/proc/%d/status", pid);
            p->uid = 0;
            int uid = 0;
            if (read_uid_from_status(path, &uid) == 0)
                p->uid = uid;
            strncpy(p->user, user_name_for(p->uid), sizeof(p->user) - 1);
            uint64_t prev_ns = 0;
            int found = 0;
            lookup_prev_cpu(st, pid, &prev_ns, &found);
            if (found && elapsed > 0 && p->cpu_ns > prev_ns)
                p->cpu_pct = (double)(p->cpu_ns - prev_ns) * 100.0 / (double)elapsed;
            out++;
        }
        closedir(d);
    }
    st->nprocs = out;
    if (scan != (SysStats *)0) {
        int i;
        scan->nproc = out;
        for (i = 0; i < out; i++) {
            if (st->procs[i].state == 'R')
                scan->nrunning++;
            if (st->procs[i].state == 'Z')
                scan->nzombie++;
            scan->nthreads += st->procs[i].threads;
        }
    }
}

static void scan_system(ChtopState *st, SysStats *scan) {
    double load[3] = {0.0, 0.0, 0.0};
    getloadavg(load, 3);
    scan->load[0] = load[0];
    scan->load[1] = load[1];
    scan->load[2] = load[2];
    scan->ncores = (int)sysconf(_SC_NPROCESSORS_ONLN);
    scan->uptime_s = read_uptime_s();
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
        scan->mem_used_kb = scan->mem_total_kb > scan->mem_avail_kb
                                ? scan->mem_total_kb - scan->mem_avail_kb
                                : 0;
    }
    char statline[512];
    if (read_first_line("/proc/stat", statline, 512) == 0) {
        unsigned long long u = 0, n = 0, s = 0, id = 0, iow = 0, irq = 0, sirq = 0;
        sscanf(statline, "cpu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &id, &iow, &irq,
               &sirq);
        static unsigned long long pu, pn, ps, pidv, piow, pirq, psirq;
        static int have = 0;
        if (have) {
            unsigned long long du = u - pu, dn = n - pn, ds = s - ps, did = id - pidv;
            unsigned long long dio = iow - piow, dirq = irq - pirq, dsirq = sirq - psirq;
            unsigned long long tot = du + dn + ds + did + dio + dirq + dsirq;
            scan->cpu_pct = tot > 0 ? (double)(tot - did) * 100.0 / (double)tot : 0.0;
        }
        pu = u;
        pn = n;
        ps = s;
        pidv = id;
        piow = iow;
        pirq = irq;
        psirq = sirq;
        have = 1;
    }
}
#endif

static void scan_threads(ChtopState *st, int pid);

static void scan_threads(ChtopState *st, int pid) {
    int i;
    uint64_t now = chtop_now_ns();
    uint64_t elapsed = st->prev_scan_ns > 0 && now > st->prev_scan_ns ? now - st->prev_scan_ns : 0;
    st->nthr = 0;
#ifdef __APPLE__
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
        ThreadInfo *t = &st->threads[st->nthr];
        memset(t, 0, sizeof(*t));
        t->tid = tids[i];
        t->pid = pid;
        t->cpu_ns = ti.pth_user_time + ti.pth_system_time;
        switch (ti.pth_run_state) {
        case 1:
            t->state = 'R';
            break;
        case 2:
            t->state = 'T';
            break;
        case 3:
            t->state = 'S';
            break;
        case 4:
            t->state = 'U';
            break;
        default:
            t->state = '?';
            break;
        }
        if (ti.pth_name[0] != '\0') {
            strncpy(t->name, ti.pth_name, sizeof(t->name) - 1);
        } else {
            snprintf(t->name, sizeof t->name, "thread-%llu", (unsigned long long)t->tid);
        }
        uint64_t prev_ns = 0;
        int found = 0;
        for (int k = 0; k < st->nprev_threads; k++) {
            if (st->prev_threads[k].tid == t->tid) {
                prev_ns = st->prev_threads[k].cpu_ns;
                found = 1;
                break;
            }
        }
        if (found && elapsed > 0 && t->cpu_ns > prev_ns)
            t->cpu_pct = (double)(t->cpu_ns - prev_ns) * 100.0 / (double)elapsed;
        st->nthr++;
    }
#else
    char dirpath[128];
    snprintf(dirpath, sizeof dirpath, "/proc/%d/task", pid);
    DIR *d = opendir(dirpath);
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0)
        hz = 100;
    if (d != (DIR *)0) {
        struct dirent *de;
        while ((de = readdir(d)) != (struct dirent *)0 && st->nthr < MAX_THREADS) {
            if (!isdigit((unsigned char)de->d_name[0]))
                continue;
            int tid = atoi(de->d_name);
            char path[160];
            char line[1024];
            snprintf(path, sizeof path, "%s/%d/stat", dirpath, tid);
            if (read_first_line(path, line, 1024) != 0)
                continue;
            int ppid = 0;
            char state = '?';
            uint64_t ut = 0;
            uint64_t stt = 0;
            int nth = 0;
            uint64_t rss = 0;
            if (parse_proc_stat_line(line, &ppid, &state, &ut, &stt, &nth, &rss) != 0)
                continue;
            ThreadInfo *t = &st->threads[st->nthr];
            memset(t, 0, sizeof(*t));
            t->tid = (uint64_t)tid;
            t->pid = pid;
            t->state = state;
            t->cpu_ns = (ut + stt) * (1000000000ull / (uint64_t)hz);
            snprintf(path, sizeof path, "%s/%d/comm", dirpath, tid);
            if (read_first_line(path, line, 1024) == 0) {
                size_t l = strlen(line);
                while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
                    line[--l] = '\0';
                strncpy(t->name, line, sizeof(t->name) - 1);
            }
            uint64_t prev_ns = 0;
            int found = 0;
            for (int k = 0; k < st->nprev_threads; k++) {
                if (st->prev_threads[k].tid == (uint64_t)tid) {
                    prev_ns = st->prev_threads[k].cpu_ns;
                    found = 1;
                    break;
                }
            }
            if (found && elapsed > 0 && t->cpu_ns > prev_ns)
                t->cpu_pct = (double)(t->cpu_ns - prev_ns) * 100.0 / (double)elapsed;
            st->nthr++;
        }
        closedir(d);
    }
#endif
    st->nprev_threads = st->nthr;
    for (i = 0; i < st->nthr && i < MAX_THREADS; i++) {
        st->prev_threads[i].tid = st->threads[i].tid;
        st->prev_threads[i].cpu_ns = st->threads[i].cpu_ns;
    }
}

static void scan_full(ChtopState *st) {
    SysStats scan;
    memset(&scan, 0, sizeof scan);
    scan_system(st, &scan);
    scan_procs(st, &scan);
    st->sys = scan;
    int i;
    for (i = 0; i < st->nprocs; i++) {
        st->procs[i].mem_pct = st->sys.mem_total_kb > 0
                                   ? (double)st->procs[i].rss_kb * 100.0 / (double)st->sys.mem_total_kb
                                   : 0.0;
    }
    int sel_pid = -1;
    if (st->selected >= 0 && st->selected < st->nvis)
        sel_pid = st->procs[st->vis[st->selected]].pid;
    for (i = 0; i < st->nprocs && i < MAX_PROCS; i++)
        st->prev_procs[i] = st->procs[i];
    st->nprev = st->nprocs;
    st->prev_scan_ns = chtop_now_ns();
    build_visible(st);
    int found = -1;
    if (sel_pid >= 0) {
        for (i = 0; i < st->nvis; i++) {
            if (st->procs[st->vis[i]].pid == sel_pid) {
                found = i;
                break;
            }
        }
    }
    if (found >= 0) {
        st->selected = found;
    } else if (st->selected >= st->nvis) {
        st->selected = st->nvis > 0 ? st->nvis - 1 : 0;
    }
    if (st->selected < 0)
        st->selected = 0;
    if (st->view == 1) {
        if (st->selected < st->nvis)
            st->thread_pid = st->procs[st->vis[st->selected]].pid;
        scan_threads(st, st->thread_pid);
        if (st->thr_sel >= st->nthr)
            st->thr_sel = st->nthr > 0 ? st->nthr - 1 : 0;
    }
    st->last_scan_ns = chtop_now_ns();
}

/* ------------------------------------------------------------------ */
/* Screen buffer and rendering                                         */
/* ------------------------------------------------------------------ */

#define ATTR_BOLD 1u
#define ATTR_DIM 2u
#define ATTR_UNDERLINE 4u
#define ATTR_REVERSE 8u

typedef struct CCell {
    uint32_t ch;
    int16_t fg;
    int16_t bg;
    uint8_t attrs;
} CCell;

static CCell g_scr[MAX_ROWS * MAX_COLS];
static int g_sw = 100;
static int g_sh = 30;

static void scr_begin(int w, int h) {
    int i;
    if (w > MAX_COLS)
        w = MAX_COLS;
    if (h > MAX_ROWS)
        h = MAX_ROWS;
    if (w < 20)
        w = 20;
    if (h < 8)
        h = 8;
    g_sw = w;
    g_sh = h;
    for (i = 0; i < w * h; i++) {
        g_scr[i].ch = (uint32_t)' ';
        g_scr[i].fg = -1;
        g_scr[i].bg = -1;
        g_scr[i].attrs = 0;
    }
}

static void scr_put(int x, int y, uint32_t ch, int fg, int bg, uint8_t attrs) {
    if (x < 0 || y < 0 || x >= g_sw || y >= g_sh)
        return;
    CCell *c = &g_scr[y * g_sw + x];
    c->ch = ch;
    c->fg = (int16_t)fg;
    c->bg = (int16_t)bg;
    c->attrs = attrs;
}

static void scr_fill(int x, int y, int w, int h, uint32_t ch, int fg, int bg, uint8_t attrs) {
    int i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            scr_put(x + i, y + j, ch, fg, bg, attrs);
}

static int scr_text(int x, int y, int maxw, const char *text, int fg, int bg, uint8_t attrs) {
    int i = 0;
    int col = 0;
    int len = (int)strlen(text);
    while (i < len && col < maxw) {
        uint32_t cp = utf8_decode_at(text, &i);
        scr_put(x + col, y, cp, fg, bg, attrs);
        col++;
    }
    return col;
}

/* Write text clipped/padded to a fixed column width; right_align pads left. */
static void scr_col(int x, int y, int width, const char *text, int right_align, int fg, int bg,
                    uint8_t attrs) {
    int tlen = (int)strlen(text);
    if (right_align) {
        int pad = width - tlen;
        if (pad > 0) {
            scr_fill(x, y, pad, 1, (uint32_t)' ', fg, bg, attrs);
            scr_text(x + pad, y, width - pad, text, fg, bg, attrs);
        } else {
            scr_text(x, y, width, text, fg, bg, attrs);
        }
    } else {
        int wrote = scr_text(x, y, width, text, fg, bg, attrs);
        if (wrote < width)
            scr_fill(x + wrote, y, width - wrote, 1, (uint32_t)' ', fg, bg, attrs);
    }
}

static void scr_box(int x, int y, int w, int h, int fg, int bg) {
    int i;
    if (w < 2 || h < 2)
        return;
    scr_fill(x, y, w, h, (uint32_t)' ', fg, bg, 0);
    for (i = x + 1; i < x + w - 1; i++) {
        scr_put(i, y, 0x2500u, fg, bg, 0);
        scr_put(i, y + h - 1, 0x2500u, fg, bg, 0);
    }
    for (i = y + 1; i < y + h - 1; i++) {
        scr_put(x, i, 0x2502u, fg, bg, 0);
        scr_put(x + w - 1, i, 0x2502u, fg, bg, 0);
    }
    scr_put(x, y, 0x250Cu, fg, bg, 0);
    scr_put(x + w - 1, y, 0x2510u, fg, bg, 0);
    scr_put(x, y + h - 1, 0x2514u, fg, bg, 0);
    scr_put(x + w - 1, y + h - 1, 0x2518u, fg, bg, 0);
}

static int cpu_color(double pct) {
    if (pct >= 50.0)
        return 9;
    if (pct >= 10.0)
        return 3;
    return 6;
}

#define COL_PID 8
#define COL_USER 12
#define COL_STATE 8
#define COL_CPU 6
#define COL_MEM 6
#define COL_RSS 7
#define COL_THR 5
#define COL_TIME 10

static void render_header_bars(ChtopState *st) {
    int w = g_sw;
    char line[512];
    char up[32];
    fmt_uptime(st->sys.uptime_s, up, sizeof up);
    snprintf(line, sizeof line, " chtop %s  load %.2f %.2f %.2f  cpu %.1f%% (%d cores)  mem %.1fG/%.1fG  up %s ",
             CHTOP_VERSION, st->sys.load[0], st->sys.load[1], st->sys.load[2], st->sys.cpu_pct,
             st->sys.ncores, (double)st->sys.mem_used_kb / (1024.0 * 1024.0),
             (double)st->sys.mem_total_kb / (1024.0 * 1024.0), up);
    scr_fill(0, 0, w, 1, (uint32_t)' ', 0, 4, ATTR_BOLD);
    scr_text(0, 0, w, line, 0, 4, ATTR_BOLD);

    const char *sort_arrow = st->sort_desc ? "\xE2\x96\xBC" : "\xE2\x96\xB2";
    if (st->tree)
        sort_arrow = "tree";
    snprintf(line, sizeof line,
             " tasks: %d, %d threads, %d running, %d zombie  |  sort: %s %s  |  delay: %.1fs%s%s%s",
             st->sys.nproc, st->sys.nthreads, st->sys.nrunning, st->sys.nzombie,
             st->tree ? "pid" : sort_key_name(st->sort_key), sort_arrow,
             (double)st->delay_ms / 1000.0, st->pause ? "  [PAUSED]" : "",
             st->filter_on ? "  filter: " : "", st->filter_on ? st->filter : "");
    scr_fill(0, 1, w, 1, (uint32_t)' ', 15, 2, 0);
    scr_text(0, 1, w, line, 15, 2, 0);
}

static void render_proc_header(ChtopState *st) {
    int w = g_sw;
    int x = 1;
    int fg = 7;
    uint8_t at = ATTR_BOLD;
    const char *arrow = st->sort_desc ? "\xE2\x96\xBC" : "\xE2\x96\xB2";
    scr_fill(0, 2, w, 1, (uint32_t)' ', fg, 8, ATTR_BOLD);
    if (st->tree) {
        scr_col(x, 2, COL_PID, "PID", 1, fg, 8, at);
        x += COL_PID;
        scr_col(x, 2, COL_USER, " USER", 0, fg, 8, at);
        x += COL_USER;
        scr_col(x, 2, COL_STATE, "STATE", 0, fg, 8, at);
        x += COL_STATE;
        scr_col(x, 2, COL_CPU, "CPU%", 1, fg, 8, at);
        x += COL_CPU;
        scr_col(x, 2, COL_MEM, "MEM%", 1, fg, 8, at);
        x += COL_MEM;
        scr_col(x, 2, COL_RSS, "RSS", 1, fg, 8, at);
        x += COL_RSS;
        scr_col(x, 2, COL_THR, "THR", 1, fg, 8, at);
        x += COL_THR;
        scr_col(x, 2, COL_TIME, "TIME+", 1, fg, 8, at);
        x += COL_TIME;
        scr_col(x, 2, w - x, "COMMAND (tree, by pid)", 0, fg, 8, at);
        return;
    }
    if (st->sort_key == SORT_PID)
        scr_col(x, 2, COL_PID, st->sort_desc ? "PID\xE2\x96\xBC" : "PID\xE2\x96\xB2", 1, fg, 8, at);
    else
        scr_col(x, 2, COL_PID, "PID", 1, fg, 8, at);
    x += COL_PID;
    if (st->sort_key == SORT_USER)
        scr_col(x, 2, COL_USER, st->sort_desc ? " USER\xE2\x96\xBC" : " USER\xE2\x96\xB2", 0, fg, 8, at);
    else
        scr_col(x, 2, COL_USER, " USER", 0, fg, 8, at);
    x += COL_USER;
    if (st->sort_key == SORT_STATE)
        scr_col(x, 2, COL_STATE, st->sort_desc ? "STATE\xE2\x96\xBC" : "STATE\xE2\x96\xB2", 0, fg, 8, at);
    else
        scr_col(x, 2, COL_STATE, "STATE", 0, fg, 8, at);
    x += COL_STATE;
    if (st->sort_key == SORT_CPU)
        scr_col(x, 2, COL_CPU, st->sort_desc ? "CPU%\xE2\x96\xBC" : "CPU%\xE2\x96\xB2", 1, fg, 8, at);
    else
        scr_col(x, 2, COL_CPU, "CPU%", 1, fg, 8, at);
    x += COL_CPU;
    if (st->sort_key == SORT_MEM)
        scr_col(x, 2, COL_MEM, st->sort_desc ? "MEM%\xE2\x96\xBC" : "MEM%\xE2\x96\xB2", 1, fg, 8, at);
    else
        scr_col(x, 2, COL_MEM, "MEM%", 1, fg, 8, at);
    x += COL_MEM;
    scr_col(x, 2, COL_RSS, "RSS", 1, fg, 8, at);
    x += COL_RSS;
    if (st->sort_key == SORT_THREADS)
        scr_col(x, 2, COL_THR, st->sort_desc ? "THR\xE2\x96\xBC" : "THR\xE2\x96\xB2", 1, fg, 8, at);
    else
        scr_col(x, 2, COL_THR, "THR", 1, fg, 8, at);
    x += COL_THR;
    if (st->sort_key == SORT_TIME)
        scr_col(x, 2, COL_TIME, st->sort_desc ? "TIME+\xE2\x96\xBC" : "TIME+\xE2\x96\xB2", 1, fg, 8, at);
    else
        scr_col(x, 2, COL_TIME, "TIME+", 1, fg, 8, at);
    x += COL_TIME;
    if (st->sort_key == SORT_NAME)
        scr_col(x, 2, w - x, st->sort_desc ? "COMMAND\xE2\x96\xBC" : "COMMAND\xE2\x96\xB2", 0, fg, 8, at);
    else
        scr_col(x, 2, w - x, "COMMAND", 0, fg, 8, at);
    (void)arrow;
}

static void render_proc_rows(ChtopState *st, int top, int bottom) {
    int rows = bottom - top + 1;
    int i;
    if (st->selected < st->scroll)
        st->scroll = st->selected;
    if (st->selected >= st->scroll + rows)
        st->scroll = st->selected - rows + 1;
    if (st->scroll < 0)
        st->scroll = 0;
    for (i = 0; i < rows; i++) {
        int v = st->scroll + i;
        int y = top + i;
        if (v >= st->nvis)
            break;
        if (st->limit > 0 && v >= st->limit)
            break;
        Proc *p = &st->procs[st->vis[v]];
        int sel = v == st->selected;
        int bg = sel ? 4 : -1;
        int fg = sel ? 15 : -1;
        uint8_t at = sel ? ATTR_BOLD : 0;
        char num[32];
        int x = 1;
        scr_fill(0, y, g_sw, 1, (uint32_t)' ', fg, bg, at);
        snprintf(num, sizeof num, "%d", p->pid);
        scr_col(x, y, COL_PID, num, 1, fg, bg, at);
        x += COL_PID;
        {
            char ubuf[40];
            snprintf(ubuf, sizeof ubuf, " %s", p->user);
            scr_col(x, y, COL_USER, ubuf, 0, fg, bg, at);
        }
        x += COL_USER;
        scr_col(x, y, COL_STATE, state_label(p->state), 0, fg, bg, at);
        x += COL_STATE;
        snprintf(num, sizeof num, "%.1f", p->cpu_pct);
        scr_col(x, y, COL_CPU, num, 1, sel ? fg : cpu_color(p->cpu_pct), bg, at);
        x += COL_CPU;
        snprintf(num, sizeof num, "%.1f", p->mem_pct);
        scr_col(x, y, COL_MEM, num, 1, fg, bg, at);
        x += COL_MEM;
        fmt_bytes(p->rss_kb, num, sizeof num);
        scr_col(x, y, COL_RSS, num, 1, fg, bg, at);
        x += COL_RSS;
        snprintf(num, sizeof num, "%d", p->threads);
        scr_col(x, y, COL_THR, num, 1, fg, bg, at);
        x += COL_THR;
        fmt_cpu(p->cpu_ns, num, sizeof num);
        scr_col(x, y, COL_TIME, num, 1, fg, bg, at);
        x += COL_TIME;
        char cmd[160];
        if (st->tree) {
            int d = st->vdepth[v];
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
            snprintf(cmd + pos, sizeof cmd - (size_t)pos, "%s", p->comm);
        } else {
            snprintf(cmd, sizeof cmd, "%s", p->comm);
        }
        scr_col(x, y, g_sw - x, cmd, 0, fg, bg, at);
    }
    if (st->nvis == 0)
        scr_text(2, top, g_sw - 4, "(no processes match the filter)", 3, -1, 0);
}

static void render_thread_rows(ChtopState *st, int top, int bottom) {
    int rows = bottom - top + 1;
    int i;
    char num[32];
    for (i = 0; i < st->nthr && i < rows; i++) {
        ThreadInfo *t = &st->threads[i];
        int sel = i == st->thr_sel;
        int bg = sel ? 4 : -1;
        int fg = sel ? 15 : -1;
        uint8_t at = sel ? ATTR_BOLD : 0;
        scr_fill(0, top + i, g_sw, 1, (uint32_t)' ', fg, bg, at);
        snprintf(num, sizeof num, "%llu", (unsigned long long)t->tid);
        scr_col(0, top + i, 10, num, 1, fg, bg, at);
        scr_col(10, top + i, 10, state_label(t->state), 0, fg, bg, at);
        snprintf(num, sizeof num, "%.1f", t->cpu_pct);
        scr_col(20, top + i, 8, num, 1, sel ? fg : cpu_color(t->cpu_pct), bg, at);
        fmt_cpu(t->cpu_ns, num, sizeof num);
        scr_col(28, top + i, 12, num, 1, fg, bg, at);
        scr_col(40, top + i, g_sw - 40, t->name, 0, fg, bg, at);
    }
    if (st->nthr == 0)
        scr_text(2, top, g_sw - 4, "(no threads reported for this process)", 3, -1, 0);
    if (st->nthr > rows) {
        snprintf(num, sizeof num, "%d threads (showing %d)", st->nthr, rows);
        scr_text(2, bottom, g_sw - 4, num, 3, -1, 0);
    }
}

static void render_help_box(ChtopState *st) {
    (void)st;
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
        "  Non-interactive:  chtop --snapshot [--json] [--sort cpu|mem|pid|threads|name|user|state|time]",
        "                    [--tree] [--filter TEXT] [--user USER] [--limit N] [--width W --height H]",
        "                    chtop --threads PID     chtop --send-signal SIG PID",
        (const char *)0};
    int bw = 92;
    int bh = 19;
    if (bw > g_sw - 4)
        bw = g_sw - 4;
    if (bh > g_sh - 4)
        bh = g_sh - 4;
    int bx = (g_sw - bw) / 2;
    int by = (g_sh - bh) / 2;
    scr_box(bx, by, bw, bh, 6, 0);
    scr_text(bx + 2, by, bw - 4, " chtop help — interactive process monitor ", 6, 0, ATTR_BOLD);
    int i;
    for (i = 0; lines[i] != (const char *)0 && by + 2 + i < by + bh - 1; i++)
        scr_text(bx + 2, by + 2 + i, bw - 4, lines[i], 15, 0, 0);
}

static void render_sort_box(ChtopState *st) {
    static const char *items[] = {"cpu", "mem", "pid", "threads", "name", "user", "state", "time"};
    int bw = 36;
    int bh = 13;
    int bx = (g_sw - bw) / 2;
    int by = (g_sh - bh) / 2;
    scr_box(bx, by, bw, bh, 6, 0);
    scr_text(bx + 2, by, bw - 4, " sort by (1-8, r reverse) ", 6, 0, ATTR_BOLD);
    int i;
    for (i = 0; i < 8; i++) {
        char line[64];
        snprintf(line, sizeof line, " %d  %-8s %s", i + 1, items[i], st->sort_key == i ? "<- current" : "");
        scr_text(bx + 2, by + 2 + i, bw - 4, line, st->sort_key == i ? 11 : 15, 0,
                 st->sort_key == i ? ATTR_BOLD : 0);
    }
    scr_text(bx + 2, by + bh - 2, bw - 4, " Esc closes", 8, 0, 0);
}

static void render_signal_box(ChtopState *st) {
    static const char *sigs[] = {"SIGTERM", "SIGKILL", "SIGHUP", "SIGINT", "SIGSTOP", "SIGCONT"};
    int bw = 44;
    int bh = 13;
    int bx = (g_sw - bw) / 2;
    int by = (g_sh - bh) / 2;
    scr_box(bx, by, bw, bh, 6, 0);
    if (st->overlay == 4) {
        char line[128];
        int idx = st->signal_choice - 1;
        scr_text(bx + 2, by, bw - 4, " confirm signal ", 6, 0, ATTR_BOLD);
        if (idx < 0)
            idx = 0;
        if (idx > 5)
            idx = 5;
        snprintf(line, sizeof line, " Send %s to PID %d ?", sigs[idx], st->kill_pid);
        scr_text(bx + 2, by + 3, bw - 4, line, 15, 0, ATTR_BOLD);
        scr_text(bx + 2, by + 5, bw - 4, " y = send     n / Esc = cancel", 15, 0, 0);
        return;
    }
    scr_text(bx + 2, by, bw - 4, " send signal ", 6, 0, ATTR_BOLD);
    int i;
    for (i = 0; i < 6; i++) {
        char line[64];
        snprintf(line, sizeof line, " %d  %s", i + 1, sigs[i]);
        scr_text(bx + 2, by + 2 + i, bw - 4, line, 15, 0, 0);
    }
    scr_text(bx + 2, by + bh - 2, bw - 4, " Esc cancels", 8, 0, 0);
}

static void render_screen(ChtopState *st) {
    int w = g_sw;
    int h = g_sh;
    render_header_bars(st);
    if (st->view == 1) {
        char line[160];
        scr_fill(0, 2, w, 1, (uint32_t)' ', 7, 8, ATTR_BOLD);
        scr_col(0, 2, 10, "TID", 1, 7, 8, ATTR_BOLD);
        scr_col(10, 2, 10, "STATE", 0, 7, 8, ATTR_BOLD);
        scr_col(20, 2, 8, "CPU%", 1, 7, 8, ATTR_BOLD);
        scr_col(28, 2, 12, "TIME+", 1, 7, 8, ATTR_BOLD);
        snprintf(line, sizeof line, "THREADS of PID %d", st->thread_pid);
        scr_col(40, 2, w - 40, line, 0, 7, 8, ATTR_BOLD);
        render_thread_rows(st, 3, h - 2);
    } else {
        render_proc_header(st);
        render_proc_rows(st, 3, h - 2);
    }
    char foot[256];
    if (st->prompt_mode == 1) {
        snprintf(foot, sizeof foot, " filter: %s_", st->prompt);
        scr_fill(0, h - 1, w, 1, (uint32_t)' ', 15, 4, 0);
        scr_text(0, h - 1, w, foot, 15, 4, 0);
    } else if (st->msg[0] != '\0' && (int32_t)(st->msg_until - chtop_now_ms()) > 0) {
        scr_fill(0, h - 1, w, 1, (uint32_t)' ', 15, 1, ATTR_BOLD);
        scr_text(1, h - 1, w - 2, st->msg, 15, 1, ATTR_BOLD);
    } else {
        const char *hint = st->view == 1
                               ? " T/Back  return to processes | Up/Down move | q quit"
                               : " h Help  s Sort  t Tree  f Filter  c Clear  k Kill  T Threads  +/- Delay  q Quit";
        scr_fill(0, h - 1, w, 1, (uint32_t)' ', 0, 7, 0);
        scr_text(0, h - 1, w, hint, 0, 7, 0);
    }
    if (st->overlay == 1)
        render_help_box(st);
    else if (st->overlay == 2)
        render_sort_box(st);
    else if (st->overlay == 3 || st->overlay == 4)
        render_signal_box(st);
}

static void emit_style(FILE *out, int fg, int bg, uint8_t attrs) {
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
static void emit_screen_ansi(void) {
    int x, y;
    fputs("\x1b[?25l", stdout);
    for (y = 0; y < g_sh; y++) {
        fprintf(stdout, "\x1b[%d;1H", y + 1);
        int lfg = -2;
        int lbg = -2;
        int lat = 0xFF;
        for (x = 0; x < g_sw; x++) {
            CCell *c = &g_scr[y * g_sw + x];
            if (c->fg != lfg || c->bg != lbg || (int)c->attrs != lat) {
                emit_style(stdout, c->fg, c->bg, c->attrs);
                lfg = c->fg;
                lbg = c->bg;
                lat = c->attrs;
            }
            char enc[8];
            int n = utf8_encode(c->ch != 0u ? c->ch : (uint32_t)' ', enc);
            size_t wrote = fwrite(enc, 1, (size_t)n, stdout);
            (void)wrote;
        }
        fputs("\x1b[0m\x1b[K", stdout);
    }
    fputs("\x1b[0m", stdout);
    fflush(stdout);
}

static void emit_screen_text(FILE *out) {
    int x, y;
    for (y = 0; y < g_sh; y++) {
        char line[MAX_COLS * 4];
        int n = 0;
        for (x = 0; x < g_sw && n < (int)sizeof(line) - 8; x++) {
            CCell *c = &g_scr[y * g_sw + x];
            n += utf8_encode(c->ch != 0u ? c->ch : (uint32_t)' ', line + n);
        }
        while (n > 0 && line[n - 1] == ' ')
            n--;
        line[n] = '\0';
        fprintf(out, "%s\n", line);
    }
}

/* ------------------------------------------------------------------ */
/* JSON output                                                         */
/* ------------------------------------------------------------------ */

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

static void print_json(ChtopState *st) {
    int i;
    printf("{\n");
    printf("  \"tool\": \"chtop\",\n");
    printf("  \"version\": \"%s\",\n", CHTOP_VERSION);
    printf("  \"system\": {\n");
    printf("    \"load\": [%.2f, %.2f, %.2f],\n", st->sys.load[0], st->sys.load[1], st->sys.load[2]);
    printf("    \"cpu_pct\": %.2f,\n", st->sys.cpu_pct);
    printf("    \"ncores\": %d,\n", st->sys.ncores);
    printf("    \"mem_total_kb\": %llu,\n", (unsigned long long)st->sys.mem_total_kb);
    printf("    \"mem_used_kb\": %llu,\n", (unsigned long long)st->sys.mem_used_kb);
    printf("    \"mem_avail_kb\": %llu,\n", (unsigned long long)st->sys.mem_avail_kb);
    printf("    \"uptime_s\": %llu,\n", (unsigned long long)st->sys.uptime_s);
    printf("    \"nproc\": %d,\n", st->sys.nproc);
    printf("    \"nthreads\": %d,\n", st->sys.nthreads);
    printf("    \"nrunning\": %d,\n", st->sys.nrunning);
    printf("    \"nzombie\": %d\n", st->sys.nzombie);
    printf("  },\n");
    printf("  \"processes\": [\n");
    int printed = 0;
    for (i = 0; i < st->nvis; i++) {
        if (st->limit > 0 && i >= st->limit)
            break;
        Proc *p = &st->procs[st->vis[i]];
        printf("    {\"pid\": %d, \"ppid\": %d, \"user\": ", p->pid, p->ppid);
        json_str(stdout, p->user);
        printf(", \"comm\": ");
        json_str(stdout, p->comm);
        printf(", \"state\": \"%c\", \"state_label\": ", p->state);
        json_str(stdout, state_label(p->state));
        printf(", \"cpu_pct\": %.2f, \"mem_pct\": %.3f, \"rss_kb\": %llu, \"vsz_kb\": %llu, "
               "\"threads\": %d, \"cpu_ns\": %llu, \"depth\": %d}%s\n",
               p->cpu_pct, p->mem_pct, (unsigned long long)p->rss_kb, (unsigned long long)p->vsz_kb,
               p->threads, (unsigned long long)p->cpu_ns, st->tree ? st->vdepth[i] : 0,
               i + 1 < st->nvis && (st->limit <= 0 || i + 1 < st->limit) ? "," : "");
        printed++;
    }
    (void)printed;
    printf("  ]\n}\n");
}

static void print_json_threads(ChtopState *st, int pid) {
    int i;
    printf("{\n  \"tool\": \"chtop\",\n  \"version\": \"%s\",\n  \"pid\": %d,\n  \"threads\": [\n",
           CHTOP_VERSION, pid);
    for (i = 0; i < st->nthr; i++) {
        ThreadInfo *t = &st->threads[i];
        printf("    {\"tid\": %llu, \"name\": ", (unsigned long long)t->tid);
        json_str(stdout, t->name);
        printf(", \"state\": \"%c\", \"cpu_pct\": %.2f, \"cpu_ns\": %llu}%s\n", t->state, t->cpu_pct,
               (unsigned long long)t->cpu_ns, i + 1 < st->nthr ? "," : "");
    }
    printf("  ]\n}\n");
}

static void print_threads_plain(ChtopState *st, int pid, const char *comm) {
    int i;
    printf("Threads of PID %d (%s) — %d threads\n", pid, comm, st->nthr);
    printf("%10s  %-8s %6s  %12s  %s\n", "TID", "STATE", "CPU%", "TIME+", "NAME");
    for (i = 0; i < st->nthr; i++) {
        ThreadInfo *t = &st->threads[i];
        char cpu[32];
        fmt_cpu(t->cpu_ns, cpu, sizeof cpu);
        printf("%10llu  %-8s %6.1f  %12s  %s\n", (unsigned long long)t->tid, state_label(t->state), t->cpu_pct, cpu, t->name);
    }
}

/* ------------------------------------------------------------------ */
/* Signals                                                             */
/* ------------------------------------------------------------------ */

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

/* ------------------------------------------------------------------ */
/* Interactive terminal loop                                           */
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

static void chtop_message(ChtopState *st, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(st->msg, sizeof st->msg, fmt, ap);
    va_end(ap);
    st->msg_until = chtop_now_ms() + 2500;
}

static void sel_move(ChtopState *st, int delta) {
    if (st->view == 1) {
        st->thr_sel += delta;
        if (st->thr_sel < 0)
            st->thr_sel = 0;
        if (st->thr_sel > st->nthr - 1)
            st->thr_sel = st->nthr > 0 ? st->nthr - 1 : 0;
        return;
    }
    st->selected += delta;
    if (st->selected < 0)
        st->selected = 0;
    if (st->selected > st->nvis - 1)
        st->selected = st->nvis > 0 ? st->nvis - 1 : 0;
}

static int g_key_state = 0;
static int g_key_param = 0;

static void send_signal_to_pid(ChtopState *st, int pid, int sig) {
    char sname[16];
    signal_name_from_number(sig, sname, sizeof sname);
    if (kill(pid, sig) == 0) {
        chtop_message(st, "sent %s to PID %d", sname, pid);
    } else {
        chtop_message(st, "kill(%d, %s) failed: %s", pid, sname, strerror(errno));
    }
}

static void handle_key(ChtopState *st, const unsigned char *buf, int n) {
    static const int sig_choices[6] = {SIGTERM, SIGKILL, SIGHUP, SIGINT, SIGSTOP, SIGCONT};
    int i;
    for (i = 0; i < n; i++) {
        unsigned char b = buf[i];

        if (st->prompt_mode == 1) {
            if (b == '\r' || b == '\n') {
                strncpy(st->filter, st->prompt, sizeof(st->filter) - 1);
                st->filter[sizeof(st->filter) - 1] = '\0';
                st->filter_on = st->filter[0] != '\0';
                st->prompt_mode = 0;
                st->selected = 0;
                st->scroll = 0;
                build_visible(st);
            } else if (b == 0x1b) {
                st->prompt_mode = 0;
            } else if (b == 0x7f || b == 0x08) {
                if (st->prompt_len > 0) {
                    st->prompt_len--;
                    st->prompt[st->prompt_len] = '\0';
                }
            } else if (b >= 0x20 && b < 0x7f && st->prompt_len < (int)sizeof(st->prompt) - 1) {
                st->prompt[st->prompt_len++] = (char)b;
                st->prompt[st->prompt_len] = '\0';
            }
            continue;
        }

        if (st->overlay != 0) {
            if (st->overlay == 1) {
                st->overlay = 0;
            } else if (st->overlay == 2) {
                if (b == 0x1b) {
                    st->overlay = 0;
                } else if (b >= '1' && b <= '8') {
                    st->sort_key = (int)(b - '1');
                    st->sort_desc = 0;
                    st->tree = 0;
                    st->overlay = 0;
                    st->selected = 0;
                    build_visible(st);
                } else if (b == 'r' || b == 'R') {
                    st->sort_desc = !st->sort_desc;
                    st->tree = 0;
                    st->overlay = 0;
                    st->selected = 0;
                    build_visible(st);
                }
            } else if (st->overlay == 3) {
                if (b == 0x1b) {
                    st->overlay = 0;
                } else if (b >= '1' && b <= '6') {
                    st->signal_choice = (int)(b - '0');
                    st->overlay = 4;
                }
            } else if (st->overlay == 4) {
                if (b == 'y' || b == 'Y') {
                    int idx = st->signal_choice - 1;
                    if (idx >= 0 && idx < 6)
                        send_signal_to_pid(st, st->kill_pid, sig_choices[idx]);
                    st->overlay = 0;
                } else {
                    st->overlay = 0;
                }
            }
            continue;
        }

        /* decode common escape sequences */
        if (g_key_state == 1) {
            if (b == '[') {
                g_key_state = 2;
                g_key_param = 0;
                continue;
            }
            if (b == 'O') {
                g_key_state = 3;
                continue;
            }
            g_key_state = 0;
            continue;
        }
        if (g_key_state == 2) {
            if (b >= '0' && b <= '9') {
                g_key_param = g_key_param * 10 + (int)(b - '0');
                g_key_state = 4;
                continue;
            }
            g_key_state = 0;
            int page = g_sh - 6 > 1 ? g_sh - 6 : 1;
            if (b == 'A')
                sel_move(st, -1);
            else if (b == 'B')
                sel_move(st, 1);
            else if (b == 'H')
                sel_move(st, -100000);
            else if (b == 'F')
                sel_move(st, 100000);
            else if (b == '5')
                sel_move(st, -page);
            else if (b == '6')
                sel_move(st, page);
            continue;
        }
        if (g_key_state == 4) {
            if (b == '~') {
                int page = g_sh - 6 > 1 ? g_sh - 6 : 1;
                if (g_key_param == 5)
                    sel_move(st, -page);
                else if (g_key_param == 6)
                    sel_move(st, page);
                else if (g_key_param == 1 || g_key_param == 7)
                    sel_move(st, -100000);
                else if (g_key_param == 4 || g_key_param == 8)
                    sel_move(st, 100000);
                else if (g_key_param == 11)
                    st->overlay = 1;
            } else if (b >= '0' && b <= '9') {
                g_key_param = g_key_param * 10 + (int)(b - '0');
                continue;
            }
            g_key_state = 0;
            continue;
        }
        if (g_key_state == 3) {
            if (b == 'P')
                st->overlay = 1;
            else if (b == 'Q')
                st->overlay = 2;
            g_key_state = 0;
            continue;
        }
        if (b == 0x1b) {
            g_key_state = 1;
            continue;
        }
        if (b == 0x03 || b == 'q') {
            st->quit = 1;
            continue;
        }
        int page = g_sh - 6 > 1 ? g_sh - 6 : 1;
        if (b == 'j')
            sel_move(st, 1);
        else if (b == 'g')
            sel_move(st, -100000);
        else if (b == 'G')
            sel_move(st, 100000);
        else if (b == 's') {
            st->overlay = 2;
        } else if (b == 't') {
            st->tree = !st->tree;
            st->selected = 0;
            build_visible(st);
            chtop_message(st, "tree view %s", st->tree ? "on" : "off");
        } else if (b == 'f') {
            st->prompt_mode = 1;
            st->prompt_len = 0;
            st->prompt[0] = '\0';
        } else if (b == 'c') {
            st->filter_on = 0;
            st->filter[0] = '\0';
            st->selected = 0;
            build_visible(st);
            chtop_message(st, "filter cleared");
        } else if (b == 'K' || b == 'k') {
            if (st->view == 1) {
                if (st->selected < st->nvis) {
                    st->kill_pid = st->thread_pid;
                    st->signal_choice = 0;
                    st->overlay = 3;
                }
            } else if (st->view == 0) {
                if (st->selected < st->nvis) {
                    st->kill_pid = st->procs[st->vis[st->selected]].pid;
                    st->signal_choice = 0;
                    st->overlay = 3;
                }
            }
        } else if (b == 'T') {
            if (st->view == 0) {
                if (st->selected < st->nvis) {
                    st->thread_pid = st->procs[st->vis[st->selected]].pid;
                    st->view = 1;
                    st->thr_sel = 0;
                    scan_threads(st, st->thread_pid);
                    if (st->nthr > 1)
                        scan_threads(st, st->thread_pid);
                }
            } else {
                st->view = 0;
            }
        } else if (b == '+' || b == '=') {
            st->delay_ms -= 100;
            if (st->delay_ms < 100)
                st->delay_ms = 100;
            chtop_message(st, "update delay %.1fs", (double)st->delay_ms / 1000.0);
        } else if (b == '-' || b == '_') {
            st->delay_ms += 100;
            if (st->delay_ms > 10000)
                st->delay_ms = 10000;
            chtop_message(st, "update delay %.1fs", (double)st->delay_ms / 1000.0);
        } else if (b == ' ') {
            st->pause = !st->pause;
            chtop_message(st, st->pause ? "paused" : "resumed");
        } else if (b == 'h' || b == '?') {
            st->overlay = 1;
        } else if (b == 'r') {
            scan_full(st);
        } else if (b == 0x04) {
            sel_move(st, page);
        } else if (b == 0x15) {
            sel_move(st, -page);
        }
    }
}

static int run_interactive(ChtopState *st) {
    TermGuard tg;
    if (tg.enter() != 0) {
        fprintf(stderr,
                "chtop: interactive mode needs a terminal (stdin/stdout); use --snapshot for non-interactive output\n");
        return 1;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_winch;
    sigaction(SIGWINCH, &sa, (struct sigaction *)0);
    st->interactive = 1;
    scan_full(st);
    chtop_sleep_ms(40);
    scan_full(st);
    uint64_t next_scan = chtop_now_ns() + (uint64_t)st->delay_ms * 1000000ull;
    while (!st->quit) {
        if (g_winch) {
            g_winch = 0;
        }
        int w = 100;
        int h = 30;
        term_size(&w, &h);
        scr_begin(w, h);
        render_screen(st);
        emit_screen_ansi();
        uint64_t now = chtop_now_ns();
        int timeout_ms = 200;
        if (!st->pause) {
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
                handle_key(st, buf, (int)n);
            else if (n == 0)
                st->quit = 1;
        }
        if (!st->pause && chtop_now_ns() >= next_scan) {
            scan_full(st);
            next_scan = chtop_now_ns() + (uint64_t)st->delay_ms * 1000000ull;
        }
    }
    tg.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* Self-test and benchmark                                             */
/* ------------------------------------------------------------------ */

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
            "1234 (my proc) S 100 1234 1234 0 -1 4194304 0 0 0 0 11 12 0 0 20 0 7 0 999 123456 256";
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
        CT_CHECK(parse_meminfo_line("MemTotal:       16384000 kB", &mem) == 0 && mem == 16384000ull,
                 "linux: /proc meminfo MemTotal");
        CT_CHECK(parse_meminfo_line("MemAvailable:    8192000 kB", &mem) == 0 && mem == 8192000ull,
                 "linux: /proc meminfo MemAvailable");
        CT_CHECK(parse_meminfo_line("Buffers: 1234 kB", &mem) == -1, "linux: unrelated meminfo ignored");
    }

    /* sorting, filtering and tree ordering on synthetic processes */
    {
        ChtopState *st = (ChtopState *)stdlib_alloc(sizeof(ChtopState));
        memset(st, 0, sizeof(ChtopState));
        st->nprocs = 4;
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
            st->procs[k].pid = sample[k].pid;
            st->procs[k].ppid = sample[k].ppid;
            strcpy(st->procs[k].comm, sample[k].comm);
            strcpy(st->procs[k].user, "tester");
            st->procs[k].cpu_pct = sample[k].cpu;
            st->procs[k].rss_kb = sample[k].rss;
            st->procs[k].threads = sample[k].thr;
        }
        st->sort_key = SORT_CPU;
        st->sort_desc = 1;
        build_visible(st);
        CT_CHECK(st->nvis == 4 && st->procs[st->vis[0]].pid == 2 && st->procs[st->vis[1]].pid == 3 &&
                     st->procs[st->vis[3]].pid == 4,
                 "sort: cpu descending puts the busiest process first");
        st->sort_key = SORT_PID;
        st->sort_desc = 0;
        build_visible(st);
        CT_CHECK(st->procs[st->vis[0]].pid == 1 && st->procs[st->vis[3]].pid == 4,
                 "sort: pid ascending");
        st->sort_key = SORT_MEM;
        st->sort_desc = 1;
        build_visible(st);
        CT_CHECK(st->procs[st->vis[0]].pid == 3, "sort: rss descending");
        st->sort_key = SORT_THREADS;
        st->sort_desc = 1;
        build_visible(st);
        CT_CHECK(st->procs[st->vis[0]].pid == 3, "sort: threads descending");
        st->sort_key = SORT_NAME;
        st->sort_desc = 0;
        build_visible(st);
        CT_CHECK(st->procs[st->vis[0]].pid == 1 && st->procs[st->vis[1]].pid == 2 &&
                     st->procs[st->vis[2]].pid == 3 && st->procs[st->vis[3]].pid == 4,
                 "sort: name ascending with pid tie-break");

        st->filter_on = 1;
        strcpy(st->filter, "worker");
        build_visible(st);
        CT_CHECK(st->nvis == 1 && st->procs[st->vis[0]].pid == 4, "filter: matches command text");
        strcpy(st->filter, "tester");
        build_visible(st);
        CT_CHECK(st->nvis == 4, "filter: matches user name");
        strcpy(st->filter, "3");
        build_visible(st);
        CT_CHECK(st->nvis == 1 && st->procs[st->vis[0]].pid == 3, "filter: matches pid");
        st->filter_on = 0;

        st->tree = 1;
        build_visible(st);
        int order_ok = st->nvis == 4 && st->procs[st->vis[0]].pid == 1 &&
                       st->procs[st->vis[1]].pid == 2 && st->procs[st->vis[2]].pid == 4 &&
                       st->procs[st->vis[3]].pid == 3;
        CT_CHECK(order_ok, "tree: children follow their parent in pid order");
        CT_CHECK(st->vdepth[0] == 0 && st->vdepth[1] == 1 && st->vdepth[2] == 2 && st->vdepth[3] == 1,
                 "tree: depths reflect the parent chain");
        stdlib_release(st);
    }

#undef CT_CHECK
    printf("selftest: %d/%d passed\n", total - fails, total);
    return fails == 0 ? 0 : 1;
}

static int run_bench(void) {
    ChtopState *st = (ChtopState *)stdlib_alloc(sizeof(ChtopState));
    memset(st, 0, sizeof(ChtopState));
    st->delay_ms = 1500;
    st->sort_key = SORT_CPU;
    st->sort_desc = 1;
    scan_full(st);
    chtop_sleep_ms(50);
    int n = 40;
    uint64_t t0 = chtop_now_ns();
    for (int i = 0; i < n; i++)
        scan_full(st);
    uint64_t dt = chtop_now_ns() - t0;
    printf("bench procs %d\n", st->nprocs);
    printf("bench scan_ms %.3f\n", (double)dt / 1000000.0 / (double)n);
    printf("bench threads %d\n", st->sys.nthreads);

    t0 = chtop_now_ns();
    int m = 200;
    for (int i = 0; i < m; i++)
        build_visible(st);
    dt = chtop_now_ns() - t0;
    printf("bench build_visible_ms %.3f\n", (double)dt / 1000000.0 / (double)m);

    st->view = 0;
    scr_begin(120, 40);
    render_screen(st);
    int frames = 200;
    size_t bytes = 0;
    t0 = chtop_now_ns();
    for (int i = 0; i < frames; i++)
        bytes += (size_t)g_sh * (size_t)g_sw * 6u; /* rough row payload */
    dt = chtop_now_ns() - t0;
    (void)bytes;
    /* measure actual ANSI serialisation to /dev/null */
    int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
        FILE *saved = stdout;
        stdout = fdopen(devnull, "w");
        t0 = chtop_now_ns();
        for (int i = 0; i < frames; i++)
            emit_screen_ansi();
        fflush(stdout);
        dt = chtop_now_ns() - t0;
        fclose(stdout);
        stdout = saved;
    }
    printf("bench render_120x40_fps %.1f\n", (double)frames * 1000000000.0 / (double)dt);

    int tpid = (int)getpid();
    int best_threads = 0;
    for (int i = 0; i < st->nprocs; i++) {
        if (st->procs[i].threads > best_threads) {
            best_threads = st->procs[i].threads;
            tpid = st->procs[i].pid;
        }
    }
    scan_threads(st, tpid);
    t0 = chtop_now_ns();
    for (int i = 0; i < 100; i++)
        scan_threads(st, tpid);
    dt = chtop_now_ns() - t0;
    printf("bench threads_scan_ms %.3f\n", (double)dt / 1000000.0 / 100.0);
    printf("bench scanned_threads %d\n", st->nthr);
    stdlib_release(st);
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void print_help(void) {
    printf("chtop %s — interactive process monitor in Modern C+\n\n", CHTOP_VERSION);
    printf("usage: chtop [options]\n\n");
    printf("interactive:\n");
    printf("  chtop                        live monitor (arrow keys, s sort, t tree, f filter,\n");
    printf("                               k kill/signal, T threads, +/- delay, space pause, h help, q quit)\n\n");
    printf("options:\n");
    printf("  -d, --delay SEC              refresh delay (default 1.5)\n");
    printf("  -s, --sort KEY               cpu | mem | pid | threads | name | user | state | time\n");
    printf("  -r, --reverse                reverse sort order\n");
    printf("  -t, --tree                   process tree view\n");
    printf("  -f, --filter TEXT            only show processes whose command/user/pid matches TEXT\n");
    printf("  -u, --user USER              only show processes owned by USER\n");
    printf("  -n, --limit N                limit the number of process rows\n");
    printf("      --snapshot               print one plain-text frame and exit\n");
    printf("      --frames N               with --snapshot: print N frames (live capture)\n");
    printf("      --json                   machine-readable JSON (with --snapshot / --threads)\n");
    printf("      --width W --height H     snapshot frame size (default 100x30)\n");
    printf("      --threads PID            list the threads of PID\n");
    printf("      --send-signal SIG PID    send a signal (TERM, KILL, HUP, INT, STOP, CONT, USR1, USR2)\n");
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
            return run_selftest();
        } else if (strcmp(a, "--bench") == 0) {
            return run_bench();
        } else if (strcmp(a, "--sysinfo") == 0) {
            int w = 0;
            (void)w;
            ChtopState *dbg = (ChtopState *)stdlib_alloc(sizeof(ChtopState));
            memset(dbg, 0, sizeof(ChtopState));
            scan_full(dbg);
            printf("load=%.2f %.2f %.2f cpu=%.1f cores=%d mem_total=%llu used=%llu avail=%llu up=%llu procs=%d\n",
                   dbg->sys.load[0], dbg->sys.load[1], dbg->sys.load[2], dbg->sys.cpu_pct,
                   dbg->sys.ncores, (unsigned long long)dbg->sys.mem_total_kb,
                   (unsigned long long)dbg->sys.mem_used_kb, (unsigned long long)dbg->sys.mem_avail_kb,
                   (unsigned long long)dbg->sys.uptime_s, dbg->sys.nproc);
            for (int k = 0; k < 5 && k < dbg->nprocs; k++)
                printf("proc pid=%d ppid=%d state=%c(%s) user=%s comm=%s thr=%d rss=%llu cpu=%.1f\n",
                       dbg->procs[k].pid, dbg->procs[k].ppid, dbg->procs[k].state,
                       state_label(dbg->procs[k].state), dbg->procs[k].user, dbg->procs[k].comm,
                       dbg->procs[k].threads, (unsigned long long)dbg->procs[k].rss_kb,
                       dbg->procs[k].cpu_pct);
            stdlib_release(dbg);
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
                fprintf(stderr, "chtop: invalid sort key '%s' (cpu, mem, pid, threads, name, user, state, time)\n",
                        argv[i]);
                return 2;
            }
            sort_desc = (sort_key == SORT_CPU || sort_key == SORT_MEM || sort_key == SORT_THREADS ||
                         sort_key == SORT_TIME)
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
            printf("{\"tool\": \"chtop\", \"sent\": \"%s\", \"pid\": %d, \"ok\": true}\n", sname, send_pid);
        else
            printf("sent %s to PID %d\n", sname, send_pid);
        return 0;
    }

    ChtopState *st = (ChtopState *)stdlib_alloc(sizeof(ChtopState));
    memset(st, 0, sizeof(ChtopState));
    st->delay_ms = delay_ms;
    st->sort_key = sort_key;
    st->sort_desc = sort_desc;
    st->tree = tree;
    st->limit = limit;
    strncpy(st->user_filter, user_filter, sizeof(st->user_filter) - 1);
    strncpy(st->filter, filter, sizeof(st->filter) - 1);
    st->filter_on = st->filter[0] != '\0';

    if (threads_pid >= 0) {
        if (threads_pid <= 0) {
            fprintf(stderr, "chtop: invalid pid %d\n", threads_pid);
            stdlib_release(st);
            return 2;
        }
        scan_full(st);
        chtop_sleep_ms(60);
        scan_threads(st, threads_pid);
        scan_threads(st, threads_pid);
        if (st->nthr == 0 && kill(threads_pid, 0) != 0) {
            fprintf(stderr, "chtop: no such process %d or no threads visible: %s\n", threads_pid,
                    strerror(errno));
            stdlib_release(st);
            return 1;
        }
        if (json) {
            print_json_threads(st, threads_pid);
        } else {
            char comm[64];
            comm[0] = '\0';
            for (int i = 0; i < st->nprocs; i++) {
                if (st->procs[i].pid == threads_pid) {
                    strncpy(comm, st->procs[i].comm, sizeof comm - 1);
                    break;
                }
            }
            print_threads_plain(st, threads_pid, comm[0] ? comm : "?");
        }
        stdlib_release(st);
        return 0;
    }

    if (json && !snapshot) {
        scan_full(st);
        chtop_sleep_ms(40);
        scan_full(st);
        print_json(st);
        stdlib_release(st);
        return 0;
    }
    if (snapshot || json) {
        scan_full(st);
        if (frames > 1) {
            chtop_sleep_ms(delay_ms > 2000 ? 2000 : delay_ms);
            scan_full(st);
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
            scr_begin(w, h);
            render_screen(st);
            emit_screen_text(stdout);
            if (f + 1 < frames) {
                chtop_sleep_ms(delay_ms);
                scan_full(st);
            }
        }
        stdlib_release(st);
        return 0;
    }

    int rc = run_interactive(st);
    stdlib_release(st);
    return rc;
}
