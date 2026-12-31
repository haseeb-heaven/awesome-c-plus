/* sysmon — Real-Time Terminal UI System Monitor in Modern C+ (port of Goose sysmon).
 *
 * Features:
 *   - Live per-core & aggregate CPU usage, User/Sys breakdown, and Unicode sparkline graph
 *   - Activity-Monitor-accurate RAM breakdown (App, Wired, Compressed, Cached, Free) + Swap
 *   - Mounted disk/volume storage bars with Free & Used capacity
 *   - Interactive scrollable Process table sortable by Memory, CPU Time, or PID
 *   - 24-bit TrueColor rendering with Cyber Dark & Nord themes + zero-flicker cell diffing
 *   - CLI flags: --once (plain summary), --ansi-dump (rendered screenshot frame), --test
 *
 * Layout: SystemProbe (native telemetry classes), Theme/Style/Rect/Canvas/AnsiOut
 * (the TUI layer), Formatter (text helpers), SysmonView (screen layout), SysmonApp
 * (CLI + interactive loop).
 */
#include <cplus/cplus.h>
#include <cplus/string.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/* The WebAssembly sandbox has no OS kernel, /proc or sysctl: the probe reports
 * a simulated 4-core machine whose load, memory and process activity evolve
 * every sample, so the same sysmon TUI renders live in the browser. */
#ifdef __wasm32__
typedef int sm_wasm_platform;
#elif defined(__APPLE__)
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/mach_time.h>
#include <mach/processor_info.h>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/utsname.h>
#elif defined(__linux__)
#include <dirent.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#else
#include <sys/utsname.h>
#endif

#define MAX_CORES 32
#define MAX_DISKS 8
#define MAX_PROCS 32
#define MAX_HIST 44
#define SM_ATTR_BOLD 1u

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

/* ------------------------------------------------------------------ */
/* Value types                                                         */
/* ------------------------------------------------------------------ */

class DiskInfo {
public:
    int64_t total;
    int64_t used;
    int64_t avail;

    DiskInfo() {
        this->total = 0;
        this->used = 0;
        this->avail = 0;
    }
};

class ProcInfo {
public:
    int64_t pid;
    int64_t rss;
    int64_t threads;
    int64_t cpu_ms;

    ProcInfo() {
        this->pid = 0;
        this->rss = 0;
        this->threads = 0;
        this->cpu_ms = 0;
    }
};

class Rect {
public:
    int x;
    int y;
    int w;
    int h;

    Rect(int x, int y, int w, int h) {
        this->x = x;
        this->y = y;
        this->w = w;
        this->h = h;
    }

    void inset(int n, Rect *out) {
        out->x = this->x + n;
        out->y = this->y + n;
        out->w = this->w - n * 2;
        out->h = this->h - n * 2;
    }
};

class Style {
public:
    uint32_t fg;
    uint32_t bg;
    uint16_t attr;

    Style() {
        this->fg = 0;
        this->bg = 0;
        this->attr = 0;
    }

    Style(uint32_t fg, uint32_t bg) {
        this->fg = fg;
        this->bg = bg;
        this->attr = 0;
    }

    Style(uint32_t fg, uint32_t bg, uint16_t attr) {
        this->fg = fg;
        this->bg = bg;
        this->attr = attr;
    }

    void make_bold(void) { this->attr = (uint16_t)(this->attr | SM_ATTR_BOLD); }
};

class Cell {
public:
    uint32_t ch;
    uint32_t fg;
    uint32_t bg;
    uint16_t attr;

    Cell() {
        this->ch = ' ';
        this->fg = 0;
        this->bg = 0;
        this->attr = 0;
    }

    bool equals(Cell *other) {
        return this->ch == other->ch && this->fg == other->fg && this->bg == other->bg &&
               this->attr == other->attr;
    }
};

class Theme {
    uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) {
        return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }

public:
    uint32_t fg;
    uint32_t bg;
    uint32_t dim;
    uint32_t accent;
    uint32_t border;
    uint32_t border_focus;
    uint32_t sel_fg;
    uint32_t sel_bg;
    uint32_t title;
    uint32_t ok;
    uint32_t warn;
    uint32_t err;
    uint32_t panel_bg;

    Theme() {
        this->fg = 0;
        this->bg = 0;
        this->dim = 0;
        this->accent = 0;
        this->border = 0;
        this->border_focus = 0;
        this->sel_fg = 0;
        this->sel_bg = 0;
        this->title = 0;
        this->ok = 0;
        this->warn = 0;
        this->err = 0;
        this->panel_bg = 0;
    }

    void set_dark(void) {
        this->fg = this->rgb(214, 222, 235);
        this->bg = this->rgb(11, 14, 22);
        this->dim = this->rgb(120, 130, 150);
        this->accent = this->rgb(56, 189, 248);
        this->border = this->rgb(52, 74, 112);
        this->border_focus = this->rgb(86, 182, 246);
        this->sel_fg = this->rgb(16, 20, 28);
        this->sel_bg = this->rgb(130, 190, 255);
        this->title = this->rgb(125, 211, 252);
        this->ok = this->rgb(52, 211, 153);
        this->warn = this->rgb(251, 191, 36);
        this->err = this->rgb(248, 113, 113);
        this->panel_bg = this->rgb(17, 22, 34);
    }

    void set_nord(void) {
        this->fg = this->rgb(216, 222, 233);
        this->bg = this->rgb(46, 52, 64);
        this->dim = this->rgb(129, 138, 158);
        this->accent = this->rgb(136, 192, 208);
        this->border = this->rgb(76, 86, 106);
        this->border_focus = this->rgb(136, 192, 208);
        this->sel_fg = this->rgb(46, 52, 64);
        this->sel_bg = this->rgb(136, 192, 208);
        this->title = this->rgb(236, 239, 244);
        this->ok = this->rgb(163, 190, 140);
        this->warn = this->rgb(235, 203, 139);
        this->err = this->rgb(191, 97, 106);
        this->panel_bg = this->rgb(59, 66, 82);
    }

    uint32_t thermal(double pct) {
        if (pct >= 80.0) return this->err;
        if (pct >= 55.0) return this->warn;
        return this->ok;
    }
};

/* ------------------------------------------------------------------ */
/* Native telemetry probe                                              */
/* ------------------------------------------------------------------ */

class SystemProbe {
    int64_t sim_calls;
    int64_t sim_ticks[128];
    string<arena> host_text;
    string<arena> os_text;
    string<arena> model_text;
    string<arena> disk_names;
    string<arena> proc_names;

    void put_slot(string<arena> *buf, int64_t idx, const char *src) {
        char *raw = (char *)(void *)buf->c_str();
        char *dst = raw + idx * 32;
        memset(dst, 0, 32);
        if (src == (const char *)0) return;
        size_t n = strlen(src);
        if (n > 31) n = 31;
        memcpy(dst, src, n);
    }

public:
    SystemProbe() {
        this->sim_calls = 0;
        for (int i = 0; i < 128; i++) this->sim_ticks[i] = 0;
    }

    void drop(void) {
        this->proc_names.drop();
        this->disk_names.drop();
        this->model_text.drop();
        this->os_text.drop();
        this->host_text.drop();
    }

    void init_buffers(void) {
        this->disk_names.clear();
        for (int64_t i = 0; i < MAX_DISKS * 32; i++) this->disk_names.push('\0');
        this->proc_names.clear();
        for (int64_t i = 0; i < MAX_PROCS * 32; i++) this->proc_names.push('\0');
    }

    const char *hostname(void) { return this->host_text.c_str(); }
    const char *os_name(void) { return this->os_text.c_str(); }
    const char *cpu_model(void) { return this->model_text.c_str(); }

    const char *disk_name(int64_t idx) {
        const char *raw = this->disk_names.c_str();
        return raw + idx * 32;
    }

    const char *proc_name(int64_t idx) {
        const char *raw = this->proc_names.c_str();
        return raw + idx * 32;
    }

    void put_disk_name(int64_t idx, const char *name) {
        this->put_slot(&this->disk_names, idx, name);
    }

    void put_proc_name(int64_t idx, const char *name) {
        this->put_slot(&this->proc_names, idx, name);
    }

    bool proc_before(const ProcInfo *a, const ProcInfo *b, int64_t sort_mode) {
        if (sort_mode == 1) {
            if (a->cpu_ms != b->cpu_ms) return a->cpu_ms > b->cpu_ms;
        } else if (sort_mode == 2) {
            return a->pid < b->pid;
        } else {
            if (a->rss != b->rss) return a->rss > b->rss;
            return a->pid < b->pid;
        }
        if (a->rss != b->rss) return a->rss > b->rss;
        return a->pid < b->pid;
    }

    void shift_name(int64_t dst_idx, int64_t src_idx) {
        char *raw = (char *)(void *)this->proc_names.c_str();
        memcpy(raw + dst_idx * 32, raw + src_idx * 32, 32);
    }

    void insert_proc(ProcInfo *out, int64_t *count, int64_t max_procs, const ProcInfo *rec,
                     const char *name, int64_t sort_mode) {
        int64_t cnt = *count;
        int64_t i = 0;
        while (i < cnt && i < max_procs) {
            if (this->proc_before(rec, &out[i], sort_mode)) break;
            i++;
        }
        if (i >= max_procs) return;
        int64_t last = cnt;
        if (last > max_procs) last = max_procs;
        if (last >= max_procs) last = max_procs - 1;
        for (int64_t k = last; k > i; k--) {
            out[k] = out[k - 1];
            this->shift_name(k, k - 1);
        }
        out[i] = *rec;
        this->put_proc_name(i, name);
        if (cnt < max_procs) *count = cnt + 1;
    }

    void probe_hostname(void) {
        char buf[128];
        memset(buf, 0, sizeof(buf));
#ifdef __wasm32__
        snprintf(buf, sizeof(buf), "wasm-sandbox");
#else
        if (gethostname(buf, sizeof(buf) - 1) != 0 || buf[0] == '\0') {
            snprintf(buf, sizeof(buf), "localhost");
        }
#endif
        this->host_text.clear();
        this->host_text.append(buf);
    }

    void probe_os_name(void) {
        char buf[128];
        memset(buf, 0, sizeof(buf));
#ifdef __wasm32__
        snprintf(buf, sizeof(buf), "WebAssembly (wasm32)");
#else
        struct utsname u;
        memset(&u, 0, sizeof(u));
        if (uname(&u) != 0) {
            this->os_text.clear();
            this->os_text.append("POSIX");
            return;
        }
#ifdef __APPLE__
        char prod[64];
        size_t plen = sizeof(prod);
        memset(prod, 0, sizeof(prod));
        if (sysctlbyname("kern.osproductversion", prod, &plen, NULL, 0) == 0 &&
            prod[0] != '\0') {
            snprintf(buf, sizeof(buf), "macOS %s (%s)", prod, u.machine);
        } else {
            snprintf(buf, sizeof(buf), "%s %s (%s)", u.sysname, u.release, u.machine);
        }
#else
        snprintf(buf, sizeof(buf), "%s %s (%s)", u.sysname, u.release, u.machine);
#endif
#endif
        this->os_text.clear();
        this->os_text.append(buf);
    }

    void probe_cpu_model(void) {
        char buf[128];
        memset(buf, 0, sizeof(buf));
#ifdef __wasm32__
        snprintf(buf, sizeof(buf), "Wasm Virtual CPU");
#elif defined(__APPLE__)
        size_t len = sizeof(buf) - 1;
        if (sysctlbyname("machdep.cpu.brand_string", buf, &len, NULL, 0) != 0 ||
            buf[0] == '\0') {
            len = sizeof(buf) - 1;
            if (sysctlbyname("hw.model", buf, &len, NULL, 0) != 0 || buf[0] == '\0') {
                snprintf(buf, sizeof(buf), "Apple Silicon");
            }
        }
#elif defined(__linux__)
        FILE *f = fopen("/proc/cpuinfo", "r");
        if (f != (FILE *)0) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "model name", 10) == 0 || strncmp(line, "Hardware", 8) == 0) {
                    char *colon = strchr(line, ':');
                    if (colon) {
                        colon++;
                        while (*colon == ' ' || *colon == '\t') colon++;
                        char *nl = strpbrk(colon, "\r\n");
                        if (nl) *nl = '\0';
                        snprintf(buf, sizeof(buf), "%s", colon);
                        break;
                    }
                }
            }
            fclose(f);
        }
        if (buf[0] == '\0') snprintf(buf, sizeof(buf), "Linux CPU");
#else
        snprintf(buf, sizeof(buf), "Generic CPU");
#endif
        this->model_text.clear();
        this->model_text.append(buf);
    }

    void sys_meta(int64_t *out) {
        for (int i = 0; i < 8; i++) out[i] = 0;
#ifdef __wasm32__
        struct timespec ts;
        memset(&ts, 0, sizeof(ts));
        clock_gettime(CLOCK_MONOTONIC, &ts);
        double t = (double)this->sim_calls;
        out[0] = 4;
        out[1] = 4;
        out[2] = 2LL * 3600 + 14LL * 60 + 5 + (int64_t)ts.tv_sec;
        out[3] = 8LL * 1024 * 1024 * 1024;
        out[4] = (int64_t)((1.35 + 0.45 * sin(t * 0.35)) * 100.0 + 0.5);
        out[5] = (int64_t)((1.10 + 0.30 * sin(t * 0.21 + 1.0)) * 100.0 + 0.5);
        out[6] = (int64_t)((0.95 + 0.20 * sin(t * 0.13 + 2.0)) * 100.0 + 0.5);
        out[7] = 8;
#else
        double loads0 = 0.0;
        double loads1 = 0.0;
        double loads2 = 0.0;
        double loads[3] = { 0.0, 0.0, 0.0 };
        if (getloadavg(loads, 3) < 0) {
            loads0 = 0.0;
            loads1 = 0.0;
            loads2 = 0.0;
        } else {
            loads0 = loads[0];
            loads1 = loads[1];
            loads2 = loads[2];
        }
        out[4] = (int64_t)(loads0 * 100.0 + 0.5);
        out[5] = (int64_t)(loads1 * 100.0 + 0.5);
        out[6] = (int64_t)(loads2 * 100.0 + 0.5);
#ifdef __APPLE__
        int32_t logical = 1;
        int32_t physical = 1;
        size_t lsz = sizeof(logical);
        if (sysctlbyname("hw.logicalcpu", &logical, &lsz, NULL, 0) != 0 || 1 > logical)
            logical = 1;
        lsz = sizeof(physical);
        if (sysctlbyname("hw.physicalcpu", &physical, &lsz, NULL, 0) != 0 || 1 > physical)
            physical = logical;

        struct timeval boottime;
        memset(&boottime, 0, sizeof(boottime));
        lsz = sizeof(boottime);
        int64_t uptime = 0;
        if (sysctlbyname("kern.boottime", &boottime, &lsz, NULL, 0) == 0 &&
            boottime.tv_sec > 0) {
            time_t now = time(NULL);
            if (now > boottime.tv_sec) uptime = (int64_t)(now - boottime.tv_sec);
        }

        uint64_t memsize = 0;
        lsz = sizeof(memsize);
        if (sysctlbyname("hw.memsize", &memsize, &lsz, NULL, 0) != 0) memsize = 0;

        int pid_bytes = proc_listallpids(NULL, 0);
        int64_t nprocs = pid_bytes > 0 ? (int64_t)(pid_bytes / (int)sizeof(pid_t)) : 0;

        out[0] = (int64_t)logical;
        out[1] = (int64_t)physical;
        out[2] = uptime;
        out[3] = (int64_t)memsize;
        out[7] = nprocs;
#elif defined(__linux__)
        long onl = sysconf(_SC_NPROCESSORS_ONLN);
        out[0] = onl > 0 ? (int64_t)onl : 1;
        out[1] = out[0];
        struct sysinfo si;
        if (sysinfo(&si) == 0) {
            out[2] = (int64_t)si.uptime;
            out[3] = (int64_t)si.totalram * (int64_t)si.mem_unit;
            out[7] = (int64_t)si.procs;
        }
#else
        out[0] = 1;
        out[1] = 1;
#endif
#endif
    }

    int64_t read_cpu_ticks(int64_t *out, int64_t max_cores) {
        if (out == (int64_t *)0 || max_cores <= 0) return 0;
#ifdef __wasm32__
        int64_t cores = 4;
        if (cores > max_cores) cores = max_cores;
        this->sim_calls++;
        double t = (double)this->sim_calls;
        for (int64_t i = 0; i < cores; i++) {
            double phase = t * 0.35 + (double)i * 1.7;
            double busy = 0.42 + 0.26 * sin(phase) + 0.12 * sin(phase * 2.3 + 1.0);
            if (busy < 0.06) busy = 0.06;
            if (busy > 0.92) busy = 0.92;
            int64_t dt = 10000;
            int64_t dbusy = (int64_t)(busy * (double)dt);
            int64_t dsys = dbusy / 4;
            int64_t duser = dbusy - dsys;
            int64_t didle = dt - dbusy;
            this->sim_ticks[i * 4 + 0] += duser;
            this->sim_ticks[i * 4 + 1] += dsys;
            this->sim_ticks[i * 4 + 2] += didle;
        }
        for (int64_t i = 0; i < cores; i++) {
            out[i * 4 + 0] = this->sim_ticks[i * 4 + 0];
            out[i * 4 + 1] = this->sim_ticks[i * 4 + 1];
            out[i * 4 + 2] = this->sim_ticks[i * 4 + 2];
            out[i * 4 + 3] = this->sim_ticks[i * 4 + 3];
        }
        return cores;
#elif defined(__APPLE__)
        natural_t num_cpu = 0;
        processor_info_array_t cpu_info = NULL;
        mach_msg_type_number_t info_cnt = 0;
        kern_return_t kr = host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO,
                                               &num_cpu, &cpu_info, &info_cnt);
        if (kr != KERN_SUCCESS || cpu_info == (processor_info_array_t)0) return 0;
        processor_cpu_load_info_t load = (processor_cpu_load_info_t)cpu_info;
        int64_t count = (int64_t)num_cpu;
        if (count > max_cores) count = max_cores;
        for (int64_t i = 0; i < count; i++) {
            out[i * 4 + 0] = (int64_t)load[i].cpu_ticks[CPU_STATE_USER];
            out[i * 4 + 1] = (int64_t)load[i].cpu_ticks[CPU_STATE_SYSTEM];
            out[i * 4 + 2] = (int64_t)load[i].cpu_ticks[CPU_STATE_IDLE];
            out[i * 4 + 3] = (int64_t)load[i].cpu_ticks[CPU_STATE_NICE];
        }
        vm_deallocate(mach_task_self(), (vm_address_t)cpu_info,
                      (vm_size_t)(info_cnt * sizeof(integer_t)));
        return count;
#elif defined(__linux__)
        FILE *f = fopen("/proc/stat", "r");
        if (f == (FILE *)0) return 0;
        char line[512];
        int64_t count = 0;
        while (fgets(line, sizeof(line), f) != (char *)0 && count < max_cores) {
            if (strncmp(line, "cpu", 3) == 0 && isdigit((unsigned char)line[3])) {
                unsigned long long u = 0, n = 0, s = 0, id = 0, io = 0, irq = 0, sirq = 0,
                                   st = 0;
                char tag[32];
                int parsed = sscanf(line, "%31s %llu %llu %llu %llu %llu %llu %llu %llu", tag,
                                    &u, &n, &s, &id, &io, &irq, &sirq, &st);
                if (parsed >= 5) {
                    out[count * 4 + 0] = (int64_t)u;
                    out[count * 4 + 1] = (int64_t)(s + irq + sirq + st);
                    out[count * 4 + 2] = (int64_t)(id + io);
                    out[count * 4 + 3] = (int64_t)n;
                    count++;
                }
            }
        }
        fclose(f);
        return count;
#else
        return 0;
#endif
    }

    void memory(int64_t *out) {
        for (int i = 0; i < 9; i++) out[i] = 0;
#ifdef __wasm32__
        double t = (double)this->sim_calls;
        const int64_t mib = 1024LL * 1024LL;
        int64_t total = 8192LL * mib;
        int64_t app = (int64_t)((2200.0 + 260.0 * sin(t * 0.5)) * (double)mib);
        int64_t wired = 760LL * mib;
        int64_t comp = (int64_t)((420.0 + 90.0 * sin(t * 0.3 + 1.0)) * (double)mib);
        int64_t cached = (int64_t)((1050.0 + 150.0 * sin(t * 0.2 + 2.0)) * (double)mib);
        int64_t used = app + wired + comp;
        if (used > total) used = total;
        out[0] = total;
        out[1] = used;
        out[2] = app;
        out[3] = wired;
        out[4] = comp;
        out[5] = cached;
        out[6] = total > used ? total - used : 0;
        out[7] = 2048LL * mib;
        out[8] = (int64_t)((320.0 + 60.0 * sin(t * 0.4)) * (double)mib);
#elif defined(__APPLE__)
        uint64_t memsize = 0;
        size_t sz = sizeof(memsize);
        if (sysctlbyname("hw.memsize", &memsize, &sz, NULL, 0) != 0) memsize = 0;

        vm_size_t ps = 0;
        if (host_page_size(mach_host_self(), &ps) != KERN_SUCCESS || ps == 0) ps = 16384;

        vm_statistics64_data_t vm;
        memset(&vm, 0, sizeof(vm));
        mach_msg_type_number_t cnt = HOST_VM_INFO64_COUNT;
        if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vm, &cnt) ==
            KERN_SUCCESS) {
            int64_t internal_sub =
                (int64_t)vm.internal_page_count - (int64_t)vm.purgeable_count;
            if (internal_sub < 0) internal_sub = 0;
            int64_t app_b = internal_sub * (int64_t)ps;
            int64_t wired_b = (int64_t)vm.wire_count * (int64_t)ps;
            int64_t comp_b = (int64_t)vm.compressor_page_count * (int64_t)ps;
            int64_t cached_b =
                ((int64_t)vm.external_page_count + (int64_t)vm.purgeable_count) * (int64_t)ps;
            int64_t used_b = app_b + wired_b + comp_b;
            if ((int64_t)memsize > 0 && used_b > (int64_t)memsize) used_b = (int64_t)memsize;
            int64_t free_b = (int64_t)memsize > used_b ? (int64_t)memsize - used_b : 0;

            out[0] = (int64_t)memsize;
            out[1] = used_b;
            out[2] = app_b;
            out[3] = wired_b;
            out[4] = comp_b;
            out[5] = cached_b;
            out[6] = free_b;
        } else {
            out[0] = (int64_t)memsize;
        }

        struct xsw_usage xsw;
        memset(&xsw, 0, sizeof(xsw));
        sz = sizeof(xsw);
        if (sysctlbyname("vm.swapusage", &xsw, &sz, NULL, 0) == 0) {
            out[7] = (int64_t)xsw.xsu_total;
            out[8] = (int64_t)xsw.xsu_used;
        }
#elif defined(__linux__)
        FILE *f = fopen("/proc/meminfo", "r");
        if (f == (FILE *)0) return;
        int64_t mem_tot = 0, mem_avail = -1, mem_free = 0, buffers = 0, cached = 0,
                active = 0;
        int64_t swap_tot = 0, swap_free = 0;
        char line[256];
        while (fgets(line, sizeof(line), f) != (char *)0) {
            long long v = 0;
            if (sscanf(line, "MemTotal: %lld kB", &v) == 1) mem_tot = (int64_t)v * 1024;
            else if (sscanf(line, "MemAvailable: %lld kB", &v) == 1)
                mem_avail = (int64_t)v * 1024;
            else if (sscanf(line, "MemFree: %lld kB", &v) == 1) mem_free = (int64_t)v * 1024;
            else if (sscanf(line, "Buffers: %lld kB", &v) == 1) buffers = (int64_t)v * 1024;
            else if (sscanf(line, "Cached: %lld kB", &v) == 1) cached = (int64_t)v * 1024;
            else if (sscanf(line, "Active: %lld kB", &v) == 1) active = (int64_t)v * 1024;
            else if (sscanf(line, "SwapTotal: %lld kB", &v) == 1)
                swap_tot = (int64_t)v * 1024;
            else if (sscanf(line, "SwapFree: %lld kB", &v) == 1) swap_free = (int64_t)v * 1024;
        }
        fclose(f);
        if (mem_avail < 0) mem_avail = mem_free + buffers + cached;
        int64_t used_b = mem_tot > mem_avail ? mem_tot - mem_avail : 0;
        out[0] = mem_tot;
        out[1] = used_b;
        out[2] = active > 0 ? active : used_b;
        out[3] = 0;
        out[4] = 0;
        out[5] = buffers + cached;
        out[6] = mem_avail;
        out[7] = swap_tot;
        out[8] = swap_tot > swap_free ? swap_tot - swap_free : 0;
#endif
    }

    int64_t disks(DiskInfo *out, int64_t max_disks) {
        if (out == (DiskInfo *)0 || max_disks <= 0) return 0;
        int64_t n = 0;
#ifdef __wasm32__
        const int64_t gib = 1024LL * 1024LL * 1024LL;
        double t = (double)this->sim_calls;
        int64_t total = 64LL * gib;
        int64_t used0 = (int64_t)((40.0 + 0.6 * sin(t * 0.25)) * (double)gib);
        if (used0 > total) used0 = total;
        DiskInfo *slot0 = &out[n];
        this->put_disk_name(n, "/");
        slot0->total = total;
        slot0->used = used0;
        slot0->avail = total - used0;
        n++;
        if (n < max_disks) {
            int64_t used1 = (int64_t)((1.20 + 0.08 * sin(t * 0.4 + 1.0)) * (double)gib);
            DiskInfo *slot1 = &out[n];
            this->put_disk_name(n, "/work");
            slot1->total = total;
            slot1->used = used1;
            slot1->avail = total - used1;
            n++;
        }
        return n;
#elif defined(__APPLE__)
        struct statvfs sv;
        const char *root_probe =
            (statvfs("/System/Volumes/Data", &sv) == 0) ? "/System/Volumes/Data" : "/";
        if (statvfs(root_probe, &sv) == 0 && sv.f_blocks > 0) {
            uint64_t fsz = sv.f_frsize ? sv.f_frsize : sv.f_bsize;
            int64_t tot = (int64_t)((uint64_t)sv.f_blocks * fsz);
            int64_t avail = (int64_t)((uint64_t)sv.f_bavail * fsz);
            int64_t used = tot > avail ? tot - avail : 0;
            DiskInfo *slot = &out[n];
            this->put_disk_name(n, "/");
            slot->total = tot;
            slot->used = used;
            slot->avail = avail;
            n++;
        }

        int fs_cnt = getfsstat(NULL, 0, MNT_NOWAIT);
        if (fs_cnt > 0 && n < max_disks) {
            string<arena> fs_raw;
            size_t fsz_bytes = (size_t)fs_cnt * sizeof(struct statfs);
            for (size_t k = 0; k < fsz_bytes; k++) fs_raw.push('\0');
            struct statfs *fs = (struct statfs *)(void *)fs_raw.c_str();
            int got = getfsstat(fs, fs_cnt * (int)sizeof(struct statfs), MNT_NOWAIT);
            for (int i = 0; i < got && n < max_disks; i++) {
                const char *mp = fs[i].f_mntonname;
                const char *ft = fs[i].f_fstypename;
                if (mp == (const char *)0 || strcmp(mp, "/") == 0) continue;
                if (strncmp(mp, "/dev", 4) == 0) continue;
                if (strncmp(mp, "/System/Volumes/", 16) == 0) continue;
                if (strcmp(mp, "/Volumes/Recovery") == 0) continue;
                if (strcmp(ft, "devfs") == 0 || strcmp(ft, "autofs") == 0) continue;
                if (strncmp(fs[i].f_mntfromname, "map ", 4) == 0) continue;
                if (fs[i].f_blocks == 0) continue;
                struct statvfs s2;
                if (statvfs(mp, &s2) == 0 && s2.f_blocks > 0) {
                    uint64_t fsz2 = s2.f_frsize ? s2.f_frsize : s2.f_bsize;
                    int64_t tot2 = (int64_t)((uint64_t)s2.f_blocks * fsz2);
                    int64_t avail2 = (int64_t)((uint64_t)s2.f_bavail * fsz2);
                    int64_t used2 = (s2.f_blocks > s2.f_bfree)
                                        ? (int64_t)((uint64_t)(s2.f_blocks - s2.f_bfree) *
                                                    fsz2)
                                        : 0;
                    struct attrlist al;
                    memset(&al, 0, sizeof(al));
                    al.bitmapcount = ATTR_BIT_MAP_COUNT;
                    al.volattr = ATTR_VOL_INFO | ATTR_VOL_SPACEUSED;
                    typedef struct __attribute__((aligned(4), packed)) {
                        uint32_t length;
                        off_t spaceused;
                    } sm_vol_used_attr;
                    sm_vol_used_attr vbuf;
                    memset(&vbuf, 0, sizeof(vbuf));
                    if (getattrlist(mp, &al, &vbuf, sizeof(vbuf), 0) == 0 &&
                        vbuf.length >= sizeof(vbuf) && vbuf.spaceused >= 0 &&
                        (int64_t)vbuf.spaceused <= tot2) {
                        used2 = (int64_t)vbuf.spaceused;
                    }
                    DiskInfo *slot = &out[n];
                    this->put_disk_name(n, mp);
                    slot->total = tot2;
                    slot->used = used2;
                    slot->avail = avail2;
                    n++;
                }
            }
            fs_raw.drop();
        }
#elif defined(__linux__)
        FILE *f = fopen("/proc/mounts", "r");
        if (f != (FILE *)0) {
            char dev[256], mp[256], fst[64];
            char line[1024];
            while (fgets(line, sizeof(line), f) != (char *)0 && n < max_disks) {
                if (sscanf(line, "%255s %255s %63s", dev, mp, fst) == 3) {
                    if (strcmp(fst, "proc") == 0 || strcmp(fst, "sysfs") == 0 ||
                        strcmp(fst, "tmpfs") == 0 || strcmp(fst, "devtmpfs") == 0 ||
                        strcmp(fst, "devpts") == 0 || strcmp(fst, "cgroup2") == 0 ||
                        strcmp(fst, "squashfs") == 0 || strncmp(mp, "/sys", 4) == 0 ||
                        strncmp(mp, "/proc", 5) == 0 || strncmp(mp, "/dev", 4) == 0) {
                        continue;
                    }
                    struct statvfs sv;
                    if (statvfs(mp, &sv) == 0 && sv.f_blocks > 0) {
                        uint64_t fsz = sv.f_frsize ? sv.f_frsize : sv.f_bsize;
                        int64_t tot = (int64_t)((uint64_t)sv.f_blocks * fsz);
                        int64_t avail = (int64_t)((uint64_t)sv.f_bavail * fsz);
                        int64_t used = tot > avail ? tot - avail : 0;
                        DiskInfo *slot = &out[n];
                        this->put_disk_name(n, mp);
                        slot->total = tot;
                        slot->used = used;
                        slot->avail = avail;
                        n++;
                    }
                }
            }
            fclose(f);
        }
#endif
        return n;
    }

    int64_t top_procs(ProcInfo *out, int64_t max_procs, int64_t sort_mode) {
        if (out == (ProcInfo *)0 || max_procs <= 0) return 0;
        int64_t count = 0;
#ifdef __wasm32__
        char name[32];
        ProcInfo rec;
        rec.pid = 101; rec.rss = 48LL * 1024 * 1024; rec.threads = 2; rec.cpu_ms = 5300;
        snprintf(name, sizeof(name), "%s", "wasm-sysmon");
        this->insert_proc(out, &count, max_procs, &rec, name, sort_mode);
        rec.pid = 102; rec.rss = 22LL * 1024 * 1024; rec.threads = 1; rec.cpu_ms = 900;
        snprintf(name, sizeof(name), "%s", "wasm-devbox");
        this->insert_proc(out, &count, max_procs, &rec, name, sort_mode);
        rec.pid = 103; rec.rss = 96LL * 1024 * 1024; rec.threads = 4; rec.cpu_ms = 14000;
        snprintf(name, sizeof(name), "%s", "wasm-sysbench");
        this->insert_proc(out, &count, max_procs, &rec, name, sort_mode);
        rec.pid = 104; rec.rss = 310LL * 1024 * 1024; rec.threads = 6; rec.cpu_ms = 82000;
        snprintf(name, sizeof(name), "%s", "c-plus");
        this->insert_proc(out, &count, max_procs, &rec, name, sort_mode);
        rec.pid = 105; rec.rss = 180LL * 1024 * 1024; rec.threads = 8; rec.cpu_ms = 24000;
        snprintf(name, sizeof(name), "%s", "wasm-runtime");
        this->insert_proc(out, &count, max_procs, &rec, name, sort_mode);
        rec.pid = 106; rec.rss = 140LL * 1024 * 1024; rec.threads = 3; rec.cpu_ms = 31000;
        snprintf(name, sizeof(name), "%s", "v8-gc");
        this->insert_proc(out, &count, max_procs, &rec, name, sort_mode);
        rec.pid = 107; rec.rss = 64LL * 1024 * 1024; rec.threads = 2; rec.cpu_ms = 4000;
        snprintf(name, sizeof(name), "%s", "http-server");
        this->insert_proc(out, &count, max_procs, &rec, name, sort_mode);
        rec.pid = 108; rec.rss = 420LL * 1024 * 1024; rec.threads = 5; rec.cpu_ms = 61000;
        snprintf(name, sizeof(name), "%s", "wasm-compiler");
        this->insert_proc(out, &count, max_procs, &rec, name, sort_mode);
        return count;
#else
#ifdef __APPLE__
        mach_timebase_info_data_t tb = { 1, 1 };
        mach_timebase_info(&tb);
        if (tb.denom == 0) tb.denom = 1;

        int est = proc_listallpids(NULL, 0);
        if (est <= 0) return 0;
        int pid_cap = (est / (int)sizeof(pid_t)) * 2 + 64;
        string<arena> pids_raw;
        size_t pbytes = (size_t)pid_cap * sizeof(pid_t);
        for (size_t k = 0; k < pbytes; k++) pids_raw.push('\0');
        pid_t *pids = (pid_t *)(void *)pids_raw.c_str();

        int bytes_got = proc_listallpids(pids, pid_cap * (int)sizeof(pid_t));
        int n_pids = bytes_got > 0 ? bytes_got / (int)sizeof(pid_t) : 0;

        for (int i = 0; i < n_pids; i++) {
            pid_t pid = pids[i];
            if (pid <= 0) continue;
            struct proc_taskinfo ti;
            memset(&ti, 0, sizeof(ti));
            if (proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &ti, (int)sizeof(ti)) <= 0) continue;
            ProcInfo rec;
            rec.pid = (int64_t)pid;
            rec.rss = (int64_t)ti.pti_resident_size;
            rec.threads = (int64_t)ti.pti_threadnum;
            uint64_t ticks = (uint64_t)ti.pti_total_user + (uint64_t)ti.pti_total_system;
            uint64_t ns =
                (ticks / tb.denom) * tb.numer + ((ticks % tb.denom) * tb.numer) / tb.denom;
            rec.cpu_ms = (int64_t)(ns / 1000000ULL);
            char pname[64];
            memset(pname, 0, sizeof(pname));
            int pn = proc_name(pid, pname, (uint32_t)(sizeof(pname) - 1));
            if (pn <= 0 || pname[0] == '\0') snprintf(pname, sizeof(pname), "pid-%d", (int)pid);
            this->insert_proc(out, &count, max_procs, &rec, pname, sort_mode);
        }
        pids_raw.drop();
#elif defined(__linux__)
        DIR *d = opendir("/proc");
        if (d == (DIR *)0) return 0;
        long ps = sysconf(_SC_PAGESIZE);
        long hz = sysconf(_SC_CLK_TCK);
        if (ps <= 0) ps = 4096;
        if (hz <= 0) hz = 100;

        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!isdigit((unsigned char)de->d_name[0])) continue;
            long pid = strtol(de->d_name, NULL, 10);
            if (pid <= 0) continue;

            char spath[64];
            snprintf(spath, sizeof(spath), "/proc/%ld/stat", pid);
            FILE *sf = fopen(spath, "r");
            if (sf == (FILE *)0) continue;
            char line[1024];
            bool read_ok = fgets(line, sizeof(line), sf) != (char *)0;
            fclose(sf);
            if (!read_ok) continue;

            char *lp = strchr(line, '(');
            char *rp = strrchr(line, ')');
            if (lp == (char *)0 || rp == (char *)0 || rp <= lp) continue;

            ProcInfo rec;
            rec.pid = (int64_t)pid;
            char pname[64];
            memset(pname, 0, sizeof(pname));
            size_t nlen = (size_t)(rp - lp - 1);
            if (nlen > 31) nlen = 31;
            memcpy(pname, lp + 1, nlen);

            char state = '?';
            unsigned long long ut = 0, st = 0;
            long thr = 0, rss_p = 0;
            long long dummy = 0;
            unsigned long long udummy = 0;
            int got = sscanf(rp + 2,
                             "%c %lld %lld %lld %lld %lld %llu %llu %llu %llu %llu %llu %llu "
                             "%lld %lld %lld %lld %ld %lld %llu %llu %ld",
                             &state, &dummy, &dummy, &dummy, &dummy, &dummy, &udummy,
                             &udummy, &udummy, &udummy, &udummy, &ut, &st, &dummy, &dummy,
                             &dummy, &dummy, &thr, &dummy, &udummy, &udummy, &rss_p);
            if (got >= 22) {
                rec.threads = (int64_t)thr;
                rec.rss = (int64_t)rss_p * (int64_t)ps;
                rec.cpu_ms = (int64_t)(((ut + st) * 1000ULL) / (unsigned long long)hz);
                this->insert_proc(out, &count, max_procs, &rec, pname, sort_mode);
            }
        }
        closedir(d);
#endif
        return count;
#endif
    }
};

/* ------------------------------------------------------------------ */
/* CPU delta math                                                      */
/* ------------------------------------------------------------------ */

class CpuMath {
public:
    CpuMath() {}

    double clamp_pct(double v) {
        if (v < 0.0) return 0.0;
        if (v > 100.0) return 100.0;
        return v;
    }

    void deltas(const int64_t *prev, const int64_t *cur, int64_t core_cnt, double *out_pct,
                double *out_tot, double *out_u, double *out_s) {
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
            out_pct[i] = dtot > 0 ? this->clamp_pct(((double)dbusy * 100.0) / (double)dtot)
                                  : 0.0;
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
        *out_u = this->clamp_pct(((double)sum_user * 100.0) / (double)sum_tot);
        *out_s = this->clamp_pct(((double)sum_sys * 100.0) / (double)sum_tot);
        *out_tot = this->clamp_pct(((double)(sum_tot - sum_idle) * 100.0) / (double)sum_tot);
    }
};

/* ------------------------------------------------------------------ */
/* Snapshot                                                            */
/* ------------------------------------------------------------------ */

class SysSnapshot {
    CpuMath math;

    void push_hist(double pct) {
        if (this->hist_len < MAX_HIST) {
            this->hist[this->hist_len] = pct;
            this->hist_len++;
        } else {
            for (int i = 0; i < MAX_HIST - 1; i++) this->hist[i] = this->hist[i + 1];
            this->hist[MAX_HIST - 1] = pct;
        }
    }

public:
    SystemProbe probe;
    string<arena> hostname;
    string<arena> os_name;
    string<arena> cpu_model;
    int64_t logical_cpus;
    int64_t physical_cpus;
    int64_t uptime_s;
    int64_t total_procs;
    double load1;
    double load5;
    double load15;
    int64_t core_count;
    int64_t prev_ticks[128];
    int64_t cur_ticks[128];
    double core_pct[32];
    double total_cpu_pct;
    double user_cpu_pct;
    double sys_cpu_pct;
    bool has_prev_ticks;
    double hist[MAX_HIST];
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
    DiskInfo disks[MAX_DISKS];
    int64_t proc_count;
    ProcInfo procs[MAX_PROCS];

    SysSnapshot() {
        this->math = CpuMath();
        this->probe = SystemProbe();
        this->logical_cpus = 1;
        this->physical_cpus = 1;
        this->uptime_s = 0;
        this->total_procs = 0;
        this->load1 = 0.0;
        this->load5 = 0.0;
        this->load15 = 0.0;
        this->core_count = 0;
        this->total_cpu_pct = 0.0;
        this->user_cpu_pct = 0.0;
        this->sys_cpu_pct = 0.0;
        this->has_prev_ticks = false;
        this->hist_len = 0;
        this->ram_total = 0;
        this->ram_used = 0;
        this->ram_app = 0;
        this->ram_wired = 0;
        this->ram_compressed = 0;
        this->ram_cached = 0;
        this->ram_free = 0;
        this->swap_total = 0;
        this->swap_used = 0;
        this->disk_count = 0;
        this->proc_count = 0;
        for (int i = 0; i < 128; i++) {
            this->prev_ticks[i] = 0;
            this->cur_ticks[i] = 0;
        }
        for (int i = 0; i < 32; i++) this->core_pct[i] = 0.0;
        for (int i = 0; i < MAX_HIST; i++) this->hist[i] = 0.0;
    }

    void drop(void) {
        this->probe.drop();
        this->cpu_model.drop();
        this->os_name.drop();
        this->hostname.drop();
    }

    double core_pct_at(int64_t i) { return this->core_pct[i]; }
    double hist_at(int64_t i) { return this->hist[i]; }
    const char *disk_mount(int64_t i) { return this->probe.disk_name(i); }
    const char *proc_name(int64_t i) { return this->probe.proc_name(i); }

    void sample(int64_t sort_mode) {
        int64_t meta[8];
        this->probe.sys_meta(meta);
        this->logical_cpus = meta[0] > 1 ? meta[0] : 1;
        this->physical_cpus = meta[1] > 1 ? meta[1] : 1;
        this->uptime_s = meta[2];
        this->total_procs = meta[7];
        this->load1 = (double)meta[4] / 100.0;
        this->load5 = (double)meta[5] / 100.0;
        this->load15 = (double)meta[6] / 100.0;

        for (int i = 0; i < 128; i++) this->cur_ticks[i] = 0;
        int64_t nc = this->probe.read_cpu_ticks(this->cur_ticks, MAX_CORES);
        if (nc < 0) nc = 0;
        if (nc > MAX_CORES) nc = MAX_CORES;
        this->core_count = nc;
        if (!this->has_prev_ticks && nc > 0) {
            for (int64_t i = 0; i < nc * 4; i++) this->prev_ticks[i] = this->cur_ticks[i];
            usleep(60000);
            int64_t nc2 = this->probe.read_cpu_ticks(this->cur_ticks, MAX_CORES);
            if (nc2 < 0) nc2 = 0;
            if (nc2 > MAX_CORES) nc2 = MAX_CORES;
            this->core_count = nc2;
            this->has_prev_ticks = true;
        }
        if (this->core_count > 0 && this->has_prev_ticks) {
            double tot_p = 0.0;
            double u_p = 0.0;
            double sys_p = 0.0;
            this->math.deltas(this->prev_ticks, this->cur_ticks, this->core_count,
                              this->core_pct, &tot_p, &u_p, &sys_p);
            this->total_cpu_pct = tot_p;
            this->user_cpu_pct = u_p;
            this->sys_cpu_pct = sys_p;
            for (int64_t i = 0; i < this->core_count * 4; i++)
                this->prev_ticks[i] = this->cur_ticks[i];
            this->push_hist(tot_p);
        }

        int64_t mem[9];
        this->probe.memory(mem);
        this->ram_total = mem[0];
        this->ram_used = mem[1];
        this->ram_app = mem[2];
        this->ram_wired = mem[3];
        this->ram_compressed = mem[4];
        this->ram_cached = mem[5];
        this->ram_free = mem[6];
        this->swap_total = mem[7];
        this->swap_used = mem[8];

        int64_t dc = this->probe.disks(this->disks, MAX_DISKS);
        if (dc < 0) dc = 0;
        if (dc > MAX_DISKS) dc = MAX_DISKS;
        this->disk_count = dc;

        int64_t pc = this->probe.top_procs(this->procs, MAX_PROCS, sort_mode);
        if (pc < 0) pc = 0;
        if (pc > MAX_PROCS) pc = MAX_PROCS;
        this->proc_count = pc;
    }

    void init(void) {
        this->has_prev_ticks = false;
        this->hist_len = 0;
        this->core_count = 0;
        this->logical_cpus = 1;
        this->physical_cpus = 1;
        this->probe.init_buffers();
        this->probe.probe_hostname();
        this->probe.probe_os_name();
        this->probe.probe_cpu_model();
        this->hostname.clear();
        this->hostname.append(this->probe.hostname());
        this->os_name.clear();
        this->os_name.append(this->probe.os_name());
        this->cpu_model.clear();
        this->cpu_model.append(this->probe.cpu_model());
        this->sample(SORT_MEM);
    }

    void seed_history(double base_cpu) {
        this->hist_len = 0;
        for (int i = 0; i < 36; i++) {
            double wave = sin((double)i * 0.42) * 5.0 + cos((double)i * 0.19) * 3.0;
            this->push_hist(this->clamp_hist(base_cpu + wave, 2.0, 96.0));
        }
        this->push_hist(this->total_cpu_pct);
    }

    double clamp_hist(double v, double lo, double hi) {
        if (v < lo) return lo;
        if (v > hi) return hi;
        return v;
    }
};

/* ------------------------------------------------------------------ */
/* Formatting helpers                                                  */
/* ------------------------------------------------------------------ */

class Formatter {
public:
    Formatter() {}

    double clampd(double v, double lo, double hi) {
        if (v < lo) return lo;
        if (v > hi) return hi;
        return v;
    }

    void two(int64_t v, char *out) {
        int64_t clamped = v % 100;
        if (clamped < 0) clamped = 0;
        if (clamped < 10) snprintf(out, 8, "0%lld", (long long)clamped);
        else snprintf(out, 8, "%lld", (long long)clamped);
    }

    void fixed1(double val, char *out, size_t cap) {
        double v = val < 0.0 ? 0.0 : val;
        int64_t scaled = (int64_t)llround(v * 10.0);
        int64_t whole = scaled / 10;
        int64_t frac = scaled % 10;
        if (frac < 0) frac = -frac;
        snprintf(out, cap, "%lld.%lld", (long long)whole, (long long)frac);
    }

    void bytes(int64_t bytes, char *out, size_t cap) {
        int64_t b = bytes < 0 ? 0 : bytes;
        const int64_t kib = 1024LL;
        const int64_t mib = 1024LL * 1024LL;
        const int64_t gib = 1024LL * 1024LL * 1024LL;
        const int64_t tib = 1024LL * 1024LL * 1024LL * 1024LL;
        char num[32];
        if (b >= tib) {
            this->fixed1((double)b / (double)tib, num, sizeof(num));
            snprintf(out, cap, "%s TiB", num);
        } else if (b >= gib) {
            this->fixed1((double)b / (double)gib, num, sizeof(num));
            snprintf(out, cap, "%s GiB", num);
        } else if (b >= mib) {
            this->fixed1((double)b / (double)mib, num, sizeof(num));
            snprintf(out, cap, "%s MiB", num);
        } else if (b >= kib) {
            snprintf(out, cap, "%lld KiB", (long long)(b / kib));
        } else {
            snprintf(out, cap, "%lld B", (long long)b);
        }
    }

    void pct(double p, char *out, size_t cap) {
        double clamped = this->clampd(p, 0.0, 100.0);
        char num[32];
        this->fixed1(clamped, num, sizeof(num));
        snprintf(out, cap, "%s%%", num);
    }

    void uptime(int64_t sec, char *out, size_t cap) {
        int64_t s = sec < 0 ? 0 : sec;
        int64_t days = s / 86400;
        int64_t hrs = (s % 86400) / 3600;
        int64_t mins = (s % 3600) / 60;
        int64_t secs = s % 60;
        char hb[8], mb[8];
        this->two(hrs, hb);
        this->two(mins, mb);
        if (days > 0) {
            snprintf(out, cap, "%lldd %sh %sm", (long long)days, hb, mb);
        } else {
            char sb[8];
            this->two(secs, sb);
            snprintf(out, cap, "%s:%s:%s", hb, mb, sb);
        }
    }

    void cpu_time(int64_t ms, char *out, size_t cap) {
        int64_t total_ds = (ms < 0 ? 0 : ms) / 100;
        int64_t mins = total_ds / 600;
        int64_t secs = (total_ds / 10) % 60;
        int64_t ds = total_ds % 10;
        char mb[8], sb[8];
        this->two(mins % 60, mb);
        this->two(secs, sb);
        if (mins >= 60) {
            snprintf(out, cap, "%lldh %sm", (long long)(mins / 60), mb);
        } else {
            char mb2[8];
            this->two(mins, mb2);
            snprintf(out, cap, "%s:%s.%lld", mb2, sb, (long long)ds);
        }
    }
};

/* ------------------------------------------------------------------ */
/* MonState — sort / theme / scroll / key state                        */
/* ------------------------------------------------------------------ */

class MonState {
public:
    int64_t sort_mode;
    int64_t theme_idx;
    bool paused;
    int64_t rate_ms;
    int64_t last_poll_ms;
    int64_t sel;
    int64_t top;

    MonState() {
        this->sort_mode = SORT_MEM;
        this->theme_idx = 0;
        this->paused = false;
        this->rate_ms = 1000;
        this->last_poll_ms = 0;
        this->sel = 0;
        this->top = 0;
    }

    void sort_label(char *out) {
        if (this->sort_mode == SORT_CPU) snprintf(out, 8, "%s", "CPU");
        else if (this->sort_mode == SORT_PID) snprintf(out, 8, "%s", "PID");
        else snprintf(out, 8, "%s", "MEM");
    }

    int64_t wrap_i64(int64_t v, int64_t n) {
        if (n <= 0) return 0;
        int64_t r = v % n;
        if (r < 0) r += n;
        return r;
    }

    void table_key(int key, int64_t rows) {
        if (rows <= 0) return;
        bool moved = true;
        if (key == KEY_DOWN) this->sel += 1;
        else if (key == KEY_UP) this->sel -= 1;
        else if (key == KEY_HOME) this->sel = 0;
        else if (key == KEY_END) this->sel = rows - 1;
        else if (key == KEY_PGDN) this->sel += 10;
        else if (key == KEY_PGUP) this->sel -= 10;
        else moved = false;
        if (moved) this->sel = this->wrap_i64(this->sel, rows);
    }

    void list_scroll(int h, int64_t n) {
        if (n <= 0) {
            this->sel = 0;
            this->top = 0;
            return;
        }
        if (this->sel >= n) this->sel = n - 1;
        if (this->sel < 0) this->sel = 0;
        if (h <= 0) {
            this->top = 0;
            return;
        }
        if (this->sel < this->top) this->top = this->sel;
        if (this->sel >= this->top + h) this->top = this->sel - h + 1;
        if (this->top > n - h) this->top = n - h;
        if (this->top < 0) this->top = 0;
    }

    void handle_key(SysSnapshot *s, int key, bool *running, int64_t now_ms) {
        if (key == KEY_CTRL_C || key == 'q' || key == 'Q' || key == KEY_ESC) {
            *running = false;
            return;
        }
        if (key == 'p' || key == 'P' || key == ' ') {
            this->paused = !this->paused;
            return;
        }
        if (key == 'r' || key == 'R') {
            s->sample(this->sort_mode);
            this->last_poll_ms = now_ms;
            return;
        }
        if (key == 'm' || key == 'M') {
            this->sort_mode = SORT_MEM;
            s->sample(this->sort_mode);
            this->sel = 0;
            this->top = 0;
            return;
        }
        if (key == 'c' || key == 'C') {
            this->sort_mode = SORT_CPU;
            s->sample(this->sort_mode);
            this->sel = 0;
            this->top = 0;
            return;
        }
        if (key == 'i' || key == 'I') {
            this->sort_mode = SORT_PID;
            s->sample(this->sort_mode);
            this->sel = 0;
            this->top = 0;
            return;
        }
        if (key == 't' || key == 'T') {
            this->theme_idx = (this->theme_idx + 1) % 2;
            return;
        }
        if (key == '+' || key == '=') {
            this->rate_ms -= 500;
            if (this->rate_ms < 500) this->rate_ms = 500;
            return;
        }
        if (key == '-' || key == '_') {
            this->rate_ms += 500;
            if (this->rate_ms > 3000) this->rate_ms = 3000;
            return;
        }
        this->table_key(key, s->proc_count);
    }
};

/* ------------------------------------------------------------------ */
/* Cell canvas                                                         */
/* ------------------------------------------------------------------ */

class Canvas {
    int w;
    int h;
    string<arena> raw;

    size_t utf8_decode(const char *s, size_t len, size_t i, uint32_t *out_cp) {
        uint8_t b0 = (uint8_t)s[i];
        if (b0 < 0x80) {
            *out_cp = b0;
            return i + 1;
        }
        if ((b0 & 0xE0) == 0xC0 && i + 1 < len) {
            uint8_t b1 = (uint8_t)s[i + 1];
            if ((b1 & 0xC0) == 0x80) {
                *out_cp = (uint32_t)(((b0 & 0x1F) << 6) | (b1 & 0x3F));
                return i + 2;
            }
        }
        if ((b0 & 0xF0) == 0xE0 && i + 2 < len) {
            uint8_t b1 = (uint8_t)s[i + 1];
            uint8_t b2 = (uint8_t)s[i + 2];
            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
                *out_cp = (uint32_t)(((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F));
                return i + 3;
            }
        }
        if ((b0 & 0xF8) == 0xF0 && i + 3 < len) {
            uint8_t b1 = (uint8_t)s[i + 1];
            uint8_t b2 = (uint8_t)s[i + 2];
            uint8_t b3 = (uint8_t)s[i + 3];
            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                *out_cp = (uint32_t)(((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) |
                                     ((b2 & 0x3F) << 6) | (b3 & 0x3F));
                return i + 4;
            }
        }
        *out_cp = 0xFFFD;
        return i + 1;
    }

public:
    Canvas() {
        this->w = 0;
        this->h = 0;
    }

    void drop(void) { this->raw.drop(); }

    int width(void) { return this->w; }
    int height(void) { return this->h; }

    Cell *cells(void) { return (Cell *)(void *)this->raw.c_str(); }

    bool alloc(int w, int h) {
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        this->raw.clear();
        size_t total = (size_t)(w * h) * sizeof(Cell);
        for (size_t k = 0; k < total; k++) this->raw.push('\0');
        this->w = w;
        this->h = h;
        Cell *cs = this->cells();
        for (int i = 0; i < w * h; i++) {
            cs[i].ch = ' ';
            cs[i].fg = 0;
            cs[i].bg = 0;
            cs[i].attr = 0;
        }
        return true;
    }

    void resize(int w, int h) {
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (this->w == w && this->h == h && this->raw.length() > 0) return;
        this->alloc(w, h);
    }

    void clear(Style s) {
        Cell *cs = this->cells();
        int n = this->w * this->h;
        for (int i = 0; i < n; i++) {
            cs[i].ch = ' ';
            cs[i].fg = s.fg;
            cs[i].bg = s.bg;
            cs[i].attr = s.attr;
        }
    }

    void put(int x, int y, uint32_t ch, Style s) {
        if (x < 0 || y < 0 || x >= this->w || y >= this->h) return;
        Cell *cs = this->cells();
        Cell *cell = &cs[y * this->w + x];
        cell->ch = ch;
        cell->fg = s.fg;
        cell->bg = s.bg;
        cell->attr = s.attr;
    }

    int text_width(const char *s) {
        size_t len = strlen(s);
        int tw = 0;
        size_t i = 0;
        while (i < len) {
            uint32_t cp = 0;
            i = this->utf8_decode(s, len, i, &cp);
            if (cp >= 0x20) tw++;
        }
        return tw;
    }

    int draw_text(Rect r, int x, int y, const char *s, Style st) {
        if (y < r.y || y >= r.y + r.h) return x;
        int stop = r.x + r.w;
        if (x >= stop) return x;
        int cx = x;
        size_t len = strlen(s);
        size_t i = 0;
        while (i < len) {
            uint32_t cp = 0;
            i = this->utf8_decode(s, len, i, &cp);
            if (cp < 0x20) continue;
            if (cx + 1 > stop) return cx;
            this->put(cx, y, cp, st);
            cx++;
        }
        return cx;
    }

    int draw_text_right(Rect r, int y, const char *s, Style st) {
        int tw = this->text_width(s);
        int x = r.x + r.w - tw;
        if (x < r.x) x = r.x;
        return this->draw_text(r, x, y, s, st);
    }

    void ellipsis(Rect r, int x, int y, const char *s, Style st) {
        if (this->text_width(s) <= r.w - (x - r.x)) {
            this->draw_text(r, x, y, s, st);
            return;
        }
        int budget = r.x + r.w - x - 1;
        if (budget <= 0) return;
        int cx = x;
        size_t len = strlen(s);
        size_t i = 0;
        while (i < len) {
            uint32_t cp = 0;
            i = this->utf8_decode(s, len, i, &cp);
            if (cx + 1 > x + budget) break;
            this->put(cx, y, cp, st);
            cx++;
        }
        this->put(cx, y, 0x2026, st);
    }

    void fill_rect(Rect r, uint32_t ch, Style s) {
        int y1 = r.y + r.h;
        int x1 = r.x + r.w;
        for (int y = r.y; y < y1; y++) {
            for (int x = r.x; x < x1; x++) this->put(x, y, ch, s);
        }
    }

    void hr(Rect r, int y, Style st) {
        for (int x = r.x; x < r.x + r.w; x++) this->put(x, y, 0x2500, st);
    }

    void panel(Rect r, const char *title, Theme *t, Rect *out_inner) {
        if (r.w < 2 || r.h < 2) {
            out_inner->x = r.x;
            out_inner->y = r.y;
            out_inner->w = r.w;
            out_inner->h = r.h;
            return;
        }
        Style st = Style(t->border, t->bg);
        Style bg = Style(t->fg, t->bg);

        this->put(r.x, r.y, 0x250C, st);
        this->put(r.x + r.w - 1, r.y, 0x2510, st);
        this->put(r.x, r.y + r.h - 1, 0x2514, st);
        this->put(r.x + r.w - 1, r.y + r.h - 1, 0x2518, st);
        for (int x = r.x + 1; x < r.x + r.w - 1; x++) {
            this->put(x, r.y, 0x2500, st);
            this->put(x, r.y + r.h - 1, 0x2500, st);
        }
        for (int y = r.y + 1; y < r.y + r.h - 1; y++) {
            this->put(r.x, y, 0x2502, st);
            this->put(r.x + r.w - 1, y, 0x2502, st);
        }
        Rect inner = Rect(0, 0, 0, 0);
        r.inset(1, &inner);
        if (strlen(title) > 0 && inner.w > 4) {
            this->draw_text(r, r.x + 2, r.y, " ", bg);
            Style tst = Style(t->title, t->bg, (uint16_t)SM_ATTR_BOLD);
            Rect title_rect = Rect(r.x + 3, r.y, r.w - 4, 1);
            this->draw_text(title_rect, r.x + 3, r.y, title, tst);
            int tw = this->text_width(title);
            int px = r.x + 3 + tw;
            if (px < r.x + r.w - 1) this->draw_text(r, px, r.y, " ", bg);
        }
        out_inner->x = inner.x;
        out_inner->y = inner.y;
        out_inner->w = inner.w;
        out_inner->h = inner.h;
    }

    void table_cols(Rect r, const int *widths, int cols, Rect *out) {
        for (int i = 0; i < 16; i++) { out[i].x = 0; out[i].y = 0; out[i].w = 0; out[i].h = 0; }
        if (cols <= 0 || cols > 16) return;
        int fixed = 0;
        int flex = 0;
        for (int i = 0; i < cols; i++) {
            int w = widths[i];
            if (w > 0) fixed += w;
            else flex += 1;
        }
        int left = r.w - fixed;
        if (left < 0) left = 0;
        int each = flex > 0 ? left / flex : 0;
        int x = r.x;
        for (int i = 0; i < cols; i++) {
            int w = widths[i];
            if (w <= 0) {
                w = each;
                if (i == cols - 1) w = r.x + r.w - x;
            }
            out[i].x = x;
            out[i].y = r.y;
            out[i].w = w;
            out[i].h = r.h;
            x += w;
        }
    }

    void status(Rect r, const char *left, const char *right_s, Theme *t) {
        if (r.h <= 0) return;
        Style st = Style(t->sel_fg, t->sel_bg);
        this->fill_rect(r, ' ', st);
        int rw = this->text_width(right_s);
        int room = r.w - 2 - rw;
        if (room < 0) room = 0;
        Rect lr = Rect(r.x + 1, r.y, room, 1);
        this->draw_text(lr, r.x + 1, r.y, left, st);
        Rect rr = Rect(r.x, r.y, r.w - 1, 1);
        this->draw_text_right(rr, r.y, right_s, st);
    }
};

/* ------------------------------------------------------------------ */
/* Buffered ANSI emitter                                               */
/* ------------------------------------------------------------------ */

class AnsiOut {
    string<arena> data;

    void push_byte(uint8_t b) {
        size_t pos = this->data.length();
        this->data.push('\0');
        char *raw = (char *)(void *)this->data.c_str();
        memcpy(raw + pos, &b, 1);
    }

public:
    AnsiOut() {}

    void drop(void) { this->data.drop(); }
    void reset(void) { this->data.clear(); }
    size_t count(void) { return this->data.length(); }
    const char *text(void) { return this->data.c_str(); }

    void puts(const char *s) { this->data.append(s); }

    void put_int(int v) {
        char tmp[24];
        snprintf(tmp, sizeof(tmp), "%d", v);
        this->data.append(tmp);
    }

    void put_utf8(uint32_t cp) {
        if (cp < 0x80) {
            this->push_byte((uint8_t)cp);
        } else if (cp < 0x800) {
            this->push_byte((uint8_t)(0xC0 | (cp >> 6)));
            this->push_byte((uint8_t)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            this->push_byte((uint8_t)(0xE0 | (cp >> 12)));
            this->push_byte((uint8_t)(0x80 | ((cp >> 6) & 0x3F)));
            this->push_byte((uint8_t)(0x80 | (cp & 0x3F)));
        } else {
            this->push_byte((uint8_t)(0xF0 | (cp >> 18)));
            this->push_byte((uint8_t)(0x80 | ((cp >> 12) & 0x3F)));
            this->push_byte((uint8_t)(0x80 | ((cp >> 6) & 0x3F)));
            this->push_byte((uint8_t)(0x80 | (cp & 0x3F)));
        }
    }

    void emit_cup(int x, int y) {
        this->puts("\x1b[");
        this->put_int(y + 1);
        this->puts(";");
        this->put_int(x + 1);
        this->puts("H");
    }

    void emit_sgr(uint32_t fg, uint32_t bg, uint16_t attr) {
        this->puts("\x1b[0");
        if ((attr & SM_ATTR_BOLD) != 0) this->puts(";1");
        this->puts(";38;2;");
        this->put_int((int)((fg >> 16) & 0xFF));
        this->puts(";");
        this->put_int((int)((fg >> 8) & 0xFF));
        this->puts(";");
        this->put_int((int)(fg & 0xFF));
        this->puts(";48;2;");
        this->put_int((int)((bg >> 16) & 0xFF));
        this->puts(";");
        this->put_int((int)((bg >> 8) & 0xFF));
        this->puts(";");
        this->put_int((int)(bg & 0xFF));
        this->puts("m");
    }
};

/* ------------------------------------------------------------------ */
/* Front buffer + cell-diffing presenter                               */
/* ------------------------------------------------------------------ */

class ScreenFront {
    string<arena> raw;
    int n;

public:
    ScreenFront() { this->n = 0; }

    void drop(void) { this->raw.drop(); }

    Cell *cells(void) { return (Cell *)(void *)this->raw.c_str(); }

    int count(void) { return this->n; }

    void ensure(int n) {
        if (n == this->n && this->raw.length() == (size_t)n * sizeof(Cell)) return;
        this->raw.clear();
        size_t total = (size_t)n * sizeof(Cell);
        for (size_t k = 0; k < total; k++) this->raw.push('\0');
        this->n = n;
    }

    void invalidate(void) {
        Cell *cs = this->cells();
        for (int i = 0; i < this->n; i++) {
            cs[i].ch = 0xFFFFFFFFu;
            cs[i].fg = 0;
            cs[i].bg = 0;
            cs[i].attr = 0;
        }
    }
};

class Presenter {
public:
    Presenter() {}

    void present(AnsiOut *out, Canvas *c, ScreenFront *front) {
        int w = c->width();
        int h = c->height();
        int last_x = -1;
        int last_y = -1;
        uint32_t last_fg = 0;
        uint32_t last_bg = 0;
        uint16_t last_attr = 0;
        bool have_style = false;
        Cell *cells = c->cells();
        Cell *fs = front->cells();
        int front_n = front->count();

        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int i = y * w + x;
                Cell bc = cells[i];
                if (i < front_n && bc.equals(&fs[i])) continue;
                if (x != last_x || y != last_y) out->emit_cup(x, y);
                if (!have_style || bc.fg != last_fg || bc.bg != last_bg ||
                    bc.attr != last_attr) {
                    out->emit_sgr(bc.fg, bc.bg, bc.attr);
                    last_fg = bc.fg;
                    last_bg = bc.bg;
                    last_attr = bc.attr;
                    have_style = true;
                }
                out->put_utf8(bc.ch);
                if (i < front_n) fs[i] = bc;
                last_x = x + 1;
                last_y = y;
            }
        }
    }
};

/* ------------------------------------------------------------------ */
/* Screen layout                                                       */
/* ------------------------------------------------------------------ */

class SysmonView {
    Formatter fmt;

    void apply_theme(Theme *t, int64_t idx) {
        if (idx % 2 == 1) t->set_nord();
        else t->set_dark();
    }

    uint32_t thermal(Theme *t, double pct) { return t->thermal(pct); }

    void make_bold(Style *st) { st->make_bold(); }

    void short_host(const char *h, char *out, size_t cap) {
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

    void draw_bar(Canvas *cv, int x, int y, int w, double frac, uint32_t fill_col,
                  uint32_t bg, uint32_t dim_col) {
        if (w <= 0) return;
        double f = this->fmt.clampd(frac, 0.0, 1.0);
        int filled = (int)llround(f * (double)w);
        Style on_st = Style(fill_col, bg);
        Style off_st = Style(dim_col, bg);
        for (int i = 0; i < w; i++) {
            uint32_t ch = i < filled ? 0x2588 : 0x2591;
            if (i < filled) cv->put(x + i, y, ch, on_st);
            else cv->put(x + i, y, ch, off_st);
        }
    }

    void spark(Canvas *cv, Rect r, SysSnapshot *s, int n, Theme *t) {
        if (r.h <= 0 || r.w <= 0 || n <= 0) return;
        double lo = s->hist_at(0);
        double hi = s->hist_at(0);
        for (int i = 0; i < n; i++) {
            if (s->hist_at(i) < lo) lo = s->hist_at(i);
            if (s->hist_at(i) > hi) hi = s->hist_at(i);
        }
        double span = hi - lo;
        int col = 0;
        int start = 0;
        if (n > r.w) start = n - r.w;
        int y = r.y + r.h - 1;
        Style st = Style(t->accent, t->bg);
        for (int i = start; i < n && col < r.w; i++) {
            double f = 0.5;
            if (span > 0.0) f = (s->hist_at(i) - lo) / span;
            int level = (int)(f * 7.0);
            if (level < 0) level = 0;
            if (level > 7) level = 7;
            cv->put(r.x + col, y, (uint32_t)(0x2581 + level), st);
            col++;
        }
    }

public:
    SysmonView() { this->fmt = Formatter(); }

    void draw(SysSnapshot *s, MonState *mon, Canvas *cv) {
        Theme th = Theme();
        this->apply_theme(&th, mon->theme_idx);
        uint32_t bg = th.panel_bg;
        Style st_txt = Style(th.fg, bg);
        Style st_dim = Style(th.dim, bg);
        Style st_bold_txt = Style(th.fg, bg);
        this->make_bold(&st_bold_txt);
        Style st_acc = Style(th.accent, bg);
        this->make_bold(&st_acc);

        Style bg_st = Style(th.fg, th.bg);
        cv->fill_rect(Rect(0, 0, cv->width(), cv->height()), ' ', bg_st);

        int full_h = cv->height() - 1;
        if (full_h < 1) full_h = 1;
        int top_h = full_h < 3 ? full_h : 3;
        Rect top_r = Rect(0, 0, cv->width(), top_h);
        Rect rest1 = Rect(0, top_h, cv->width(), full_h - top_h);
        int mid_h = rest1.h / 2 - 1;
        if (mid_h < 6) mid_h = 6;
        if (mid_h > 10) mid_h = 10;
        if (mid_h > rest1.h) mid_h = rest1.h;
        Rect cpu_mem_r = Rect(0, rest1.y, cv->width(), mid_h);
        Rect rest2 = Rect(0, rest1.y + mid_h, cv->width(), rest1.h - mid_h);
        int want_disk_h = (int)(s->disk_count + 2);
        if (want_disk_h < 3) want_disk_h = 3;
        if (want_disk_h > 5) want_disk_h = 5;
        int disk_h = rest2.h - 5;
        if (disk_h < 3) disk_h = 3;
        if (want_disk_h < disk_h) disk_h = want_disk_h;
        if (disk_h > rest2.h) disk_h = rest2.h;
        if (disk_h < 0) disk_h = 0;
        Rect disk_r = Rect(0, rest2.y, cv->width(), disk_h);
        Rect proc_r = Rect(0, rest2.y + disk_h, cv->width(), rest2.h - disk_h);

        /* 1. Header Banner */
        Rect hdr_in = Rect(0, 0, 0, 0);
        cv->panel(top_r, " HEAVEN SYSMON ", &th, &hdr_in);
        char host_sh[64];
        this->short_host(s->hostname.c_str(), host_sh, sizeof(host_sh));
        char left_hdr[192];
        snprintf(left_hdr, sizeof(left_hdr), "%s · %s", host_sh, s->os_name.c_str());
        char up_s[64], l1[32], l5[32], l15[32], right_hdr[256];
        this->fmt.uptime(s->uptime_s, up_s, sizeof(up_s));
        this->fmt.fixed1(s->load1, l1, sizeof(l1));
        this->fmt.fixed1(s->load5, l5, sizeof(l5));
        this->fmt.fixed1(s->load15, l15, sizeof(l15));
        snprintf(right_hdr, sizeof(right_hdr), "Up %s · Load %s %s %s · %lld procs", up_s, l1,
                 l5, l15, (long long)s->total_procs);
        int rw = cv->text_width(right_hdr);
        int avail = hdr_in.w - rw - 3;
        if (avail < 1) avail = 1;
        cv->ellipsis(Rect(hdr_in.x + 1, hdr_in.y, avail, 1), hdr_in.x + 1, hdr_in.y, left_hdr,
                     st_acc);
        int rrw = hdr_in.w - 1;
        if (rrw < 1) rrw = 1;
        cv->draw_text_right(Rect(hdr_in.x, hdr_in.y, rrw, 1), hdr_in.y, right_hdr, st_txt);

        /* 2. Split CPU & Memory Panels */
        int cpu_w = (cpu_mem_r.w * 1) / 2;
        Rect cpu_box = Rect(cpu_mem_r.x, cpu_mem_r.y, cpu_w, cpu_mem_r.h);
        Rect mem_box = Rect(cpu_mem_r.x + cpu_w, cpu_mem_r.y, cpu_mem_r.w - cpu_w, cpu_mem_r.h);
        char cpu_title_full[192];
        snprintf(cpu_title_full, sizeof(cpu_title_full), " CPU: %s (%lldP/%lldL) ",
                 s->cpu_model.c_str(), (long long)s->physical_cpus,
                 (long long)s->logical_cpus);
        int max_tlen = cpu_box.w - 4;
        if (max_tlen < 12) max_tlen = 12;
        char cpu_title[192];
        size_t ctlen = strlen(cpu_title_full);
        if ((int)ctlen > max_tlen) ctlen = (size_t)max_tlen;
        memcpy(cpu_title, cpu_title_full, ctlen);
        cpu_title[ctlen] = '\0';
        Rect cpu_in = Rect(0, 0, 0, 0);
        cv->panel(cpu_box, cpu_title, &th, &cpu_in);

        if (cpu_in.h >= 3 && cpu_in.w >= 20) {
            uint32_t cpu_col = this->thermal(&th, s->total_cpu_pct);
            char t_pct[32];
            this->fmt.pct(s->total_cpu_pct, t_pct, sizeof(t_pct));
            char right_cpu[128];
            snprintf(right_cpu, sizeof(right_cpu), "%s  U:%lld%% S:%lld%%", t_pct,
                     (long long)llround(s->user_cpu_pct), (long long)llround(s->sys_cpu_pct));
            cv->draw_text(cpu_in, cpu_in.x + 1, cpu_in.y, "Total", st_bold_txt);
            int bw = cpu_in.w - 9 - cv->text_width(right_cpu);
            if (bw < 6) bw = 6;
            this->draw_bar(cv, cpu_in.x + 7, cpu_in.y, bw, s->total_cpu_pct / 100.0, cpu_col,
                           bg, th.border);
            Style st_cpu_col = Style(cpu_col, bg);
            this->make_bold(&st_cpu_col);
            cv->draw_text_right(Rect(cpu_in.x, cpu_in.y, cpu_in.w - 1, 1), cpu_in.y,
                                right_cpu, st_cpu_col);

            cv->draw_text(cpu_in, cpu_in.x + 1, cpu_in.y + 1, "Graph", st_dim);
            if (s->hist_len > 0 && cpu_in.w > 10) {
                int sp_w = cpu_in.w - 9;
                if (sp_w < 4) sp_w = 4;
                int hn = (int)(s->hist_len < MAX_HIST ? s->hist_len : MAX_HIST);
                this->spark(cv, Rect(cpu_in.x + 7, cpu_in.y + 1, sp_w, 1), s, hn, &th);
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
                double cpct = s->core_pct_at(ci);
                uint32_t cc = this->thermal(&th, cpct);
                char lbl[16];
                this->fmt.two(ci, lbl);
                char lbuf[16];
                snprintf(lbuf, sizeof(lbuf), "C%s", lbl);
                char pct_raw[16], pct_s[24];
                snprintf(pct_raw, sizeof(pct_raw), "%lld%%", (long long)llround(cpct));
                int pl = (int)strlen(pct_raw);
                int pad = 4 - pl;
                if (pad < 0) pad = 0;
                int pp = 0;
                for (int k = 0; k < pad && pp < 23; k++) pct_s[pp++] = ' ';
                for (size_t k = 0; k < strlen(pct_raw) && pp < 23; k++)
                    pct_s[pp++] = pct_raw[k];
                pct_s[pp] = '\0';
                cv->draw_text(cpu_in, cx, cy, lbuf, st_dim);
                int mb_w = col_w - 10;
                if (mb_w < 3) mb_w = 3;
                this->draw_bar(cv, cx + 4, cy, mb_w, cpct / 100.0, cc, bg, th.border);
                Style st_cc = Style(cc, bg);
                cv->draw_text(cpu_in, cx + 4 + mb_w + 1, cy, pct_s, st_cc);
            }
        }

        /* 3. Memory & Swap Panel */
        Rect mem_in = Rect(0, 0, 0, 0);
        cv->panel(mem_box, " Memory & Swap ", &th, &mem_in);
        if (mem_in.h >= 5 && mem_in.w >= 24) {
            double ram_pct = s->ram_total > 0
                                 ? ((double)s->ram_used * 100.0) / (double)s->ram_total
                                 : 0.0;
            uint32_t ram_col = this->thermal(&th, ram_pct);
            char used_s[32], total_s[32], ram_info[80], pct_s[32], free_s[32];
            this->fmt.bytes(s->ram_used, used_s, sizeof(used_s));
            this->fmt.bytes(s->ram_total, total_s, sizeof(total_s));
            snprintf(ram_info, sizeof(ram_info), "%s / %s", used_s, total_s);
            cv->draw_text(mem_in, mem_in.x + 1, mem_in.y, "RAM ", st_bold_txt);
            int rbar_w = mem_in.w - 8 - cv->text_width(ram_info);
            if (rbar_w < 6) rbar_w = 6;
            this->draw_bar(cv, mem_in.x + 6, mem_in.y, rbar_w, ram_pct / 100.0, ram_col, bg,
                           th.border);
            Style st_ram_col = Style(ram_col, bg);
            this->make_bold(&st_ram_col);
            cv->draw_text_right(Rect(mem_in.x, mem_in.y, mem_in.w - 1, 1), mem_in.y, ram_info,
                                st_ram_col);

            this->fmt.pct(ram_pct, pct_s, sizeof(pct_s));
            this->fmt.bytes(s->ram_free, free_s, sizeof(free_s));
            char row1[128];
            snprintf(row1, sizeof(row1), "Used: %s   Free: %s", pct_s, free_s);
            cv->draw_text(mem_in, mem_in.x + 1, mem_in.y + 1, row1, st_dim);

            char app_s[32], wired_s[32], comp_s[32], cached_s[32];
            this->fmt.bytes(s->ram_app, app_s, sizeof(app_s));
            this->fmt.bytes(s->ram_wired, wired_s, sizeof(wired_s));
            this->fmt.bytes(s->ram_compressed, comp_s, sizeof(comp_s));
            this->fmt.bytes(s->ram_cached, cached_s, sizeof(cached_s));
            char row2[128], row3[128];
            snprintf(row2, sizeof(row2), "App: %s  Wired: %s", app_s, wired_s);
            cv->draw_text(mem_in, mem_in.x + 1, mem_in.y + 2, row2, st_txt);
            snprintf(row3, sizeof(row3), "Comp: %s  Cached: %s", comp_s, cached_s);
            cv->draw_text(mem_in, mem_in.x + 1, mem_in.y + 3, row3, st_txt);

            Style st_border = Style(th.border, bg);
            cv->hr(mem_in, mem_in.y + 4, st_border);

            if (mem_in.h >= 6) {
                double sw_pct = s->swap_total > 0
                                    ? ((double)s->swap_used * 100.0) / (double)s->swap_total
                                    : 0.0;
                uint32_t sw_col = this->thermal(&th, sw_pct);
                char sw_info[96];
                if (s->swap_total > 0) {
                    char su[32], st2[32];
                    this->fmt.bytes(s->swap_used, su, sizeof(su));
                    this->fmt.bytes(s->swap_total, st2, sizeof(st2));
                    snprintf(sw_info, sizeof(sw_info), "%s / %s", su, st2);
                } else {
                    snprintf(sw_info, sizeof(sw_info), "0 B / 0 B (Inactive)");
                }
                cv->draw_text(mem_in, mem_in.x + 1, mem_in.y + 5, "Swap", st_bold_txt);
                int sbar_w = mem_in.w - 8 - cv->text_width(sw_info);
                if (sbar_w < 6) sbar_w = 6;
                this->draw_bar(cv, mem_in.x + 6, mem_in.y + 5, sbar_w, sw_pct / 100.0, sw_col,
                               bg, th.border);
                Style st_sw = Style(sw_col, bg);
                cv->draw_text_right(Rect(mem_in.x, mem_in.y + 5, mem_in.w - 1, 1),
                                    mem_in.y + 5, sw_info, st_sw);
            }

            if (mem_in.h >= 8) {
                char rate_s[32];
                this->fmt.fixed1((double)mon->rate_ms / 1000.0, rate_s, sizeof(rate_s));
                char meta_line[160];
                char slab[8];
                mon->sort_label(slab);
                snprintf(meta_line, sizeof(meta_line), "Sort: %s   Rate: %ss   Theme: %s",
                         slab, rate_s,
                         mon->theme_idx % 2 == 1 ? "Nord" : "Cyber Dark");
                cv->draw_text(mem_in, mem_in.x + 1, mem_in.y + 7, meta_line, st_acc);
            }
        }

        /* 4. Storage & Disks Panel */
        Rect disk_in = Rect(0, 0, 0, 0);
        cv->panel(disk_r, " Storage & Disks ", &th, &disk_in);
        int64_t show_disks = s->disk_count < disk_in.h ? s->disk_count : disk_in.h;
        for (int64_t di = 0; di < show_disks; di++) {
            DiskInfo d = s->disks[di];
            int dy = disk_in.y + (int)di;
            double dpct = d.total > 0 ? ((double)d.used * 100.0) / (double)d.total : 0.0;
            uint32_t dcol = this->thermal(&th, dpct);
            char dpct_s[32], dused_s[32], dtot_s[32], davail_s[32], right_d[160];
            this->fmt.pct(dpct, dpct_s, sizeof(dpct_s));
            this->fmt.bytes(d.used, dused_s, sizeof(dused_s));
            this->fmt.bytes(d.total, dtot_s, sizeof(dtot_s));
            this->fmt.bytes(d.avail, davail_s, sizeof(davail_s));
            snprintf(right_d, sizeof(right_d), " %s  %s / %s  (Free: %s)", dpct_s, dused_s,
                     dtot_s, davail_s);
            int mnt_w = disk_in.w / 5;
            if (mnt_w < 8) mnt_w = 8;
            if (mnt_w > 18) mnt_w = 18;
            cv->ellipsis(Rect(disk_in.x + 1, dy, mnt_w, 1), disk_in.x + 1, dy,
                         s->disk_mount(di), st_bold_txt);
            int dbar_x = disk_in.x + 1 + mnt_w + 1;
            int dbar_w = disk_in.w - mnt_w - 50;
            if (dbar_w < 8) dbar_w = 8;
            this->draw_bar(cv, dbar_x, dy, dbar_w, dpct / 100.0, dcol, bg, th.border);
            Style st_dcol = Style(dcol, bg);
            cv->draw_text_right(Rect(disk_in.x, dy, disk_in.w - 1, 1), dy, right_d, st_dcol);
        }

        /* 5. Top Processes Panel */
        char proc_title[96];
        char pslab[8];
        mon->sort_label(pslab);
        snprintf(proc_title, sizeof(proc_title), " Top Processes (Sort: %s) ", pslab);
        Rect proc_in = Rect(0, 0, 0, 0);
        cv->panel(proc_r, proc_title, &th, &proc_in);
        if (proc_in.h >= 3 && proc_in.w >= 40) {
            int widths[6] = { 8, 0, 12, 8, 6, 11 };
            Rect colr[16];
            for (int ci = 0; ci < 16; ci++) colr[ci] = Rect(0, 0, 0, 0);
            cv->table_cols(proc_in, widths, 6, colr);
            const char *h_pid = "PID";
            const char *h_name = "PROCESS NAME";
            const char *h_mem = "MEMORY";
            const char *h_pct = "MEM %";
            const char *h_thr = "THR";
            const char *h_cpu = "CPU TIME";
            Style hst = Style(th.title, bg);
            this->make_bold(&hst);
            cv->draw_text(colr[0], colr[0].x + 1, proc_in.y, h_pid, hst);
            cv->draw_text(colr[1], colr[1].x + 1, proc_in.y, h_name, hst);
            cv->draw_text(colr[2], colr[2].x + 1, proc_in.y, h_mem, hst);
            cv->draw_text(colr[3], colr[3].x + 1, proc_in.y, h_pct, hst);
            cv->draw_text(colr[4], colr[4].x + 1, proc_in.y, h_thr, hst);
            cv->draw_text(colr[5], colr[5].x + 1, proc_in.y, h_cpu, hst);
            Style st_border = Style(th.border, bg);
            cv->hr(proc_in, proc_in.y + 1, st_border);

            int body_h = proc_in.h - 2;
            mon->list_scroll(body_h, s->proc_count);

            for (int r_idx = 0; r_idx < body_h; r_idx++) {
                int64_t pidx = mon->top + r_idx;
                if (pidx >= s->proc_count) break;
                ProcInfo pr = s->procs[pidx];
                int ry = proc_in.y + 2 + r_idx;
                bool sel = (pidx == mon->sel);
                if (sel) {
                    Style st_sel = Style(th.sel_fg, th.sel_bg);
                    cv->fill_rect(Rect(proc_in.x, ry, proc_in.w, 1), ' ', st_sel);
                }
                uint32_t st_row_bg = sel ? th.sel_bg : bg;
                uint32_t st_row_fg = sel ? th.sel_fg : th.fg;
                Style st_pid = sel ? Style(th.sel_fg, th.sel_bg) : Style(th.dim, st_row_bg);
                Style st_name = sel ? Style(th.sel_fg, th.sel_bg) : Style(st_row_fg, st_row_bg);
                if (sel) this->make_bold(&st_name);
                double mem_pct = s->ram_total > 0
                                     ? ((double)pr.rss * 100.0) / (double)s->ram_total
                                     : 0.0;
                uint32_t mem_col = sel ? th.sel_fg : this->thermal(&th, mem_pct * 4.0);
                Style st_mem = Style(mem_col, st_row_bg);
                Style st_cpu = sel ? Style(th.sel_fg, th.sel_bg) : Style(th.accent, st_row_bg);

                char pid_s[32], rss_s[32], mp_s[32], thr_s[32], cpu_s[32];
                snprintf(pid_s, sizeof(pid_s), "%lld", (long long)pr.pid);
                this->fmt.bytes(pr.rss, rss_s, sizeof(rss_s));
                this->fmt.pct(mem_pct, mp_s, sizeof(mp_s));
                snprintf(thr_s, sizeof(thr_s), "%lld", (long long)pr.threads);
                this->fmt.cpu_time(pr.cpu_ms, cpu_s, sizeof(cpu_s));

                cv->draw_text(colr[0], colr[0].x + 1, ry, pid_s, st_pid);
                int c1w = colr[1].w - 1;
                if (c1w < 1) c1w = 1;
                cv->ellipsis(Rect(colr[1].x + 1, ry, c1w, 1), colr[1].x + 1, ry,
                             s->proc_name(pidx), st_name);
                cv->draw_text(colr[2], colr[2].x + 1, ry, rss_s, st_mem);
                cv->draw_text(colr[3], colr[3].x + 1, ry, mp_s, st_mem);
                cv->draw_text(colr[4], colr[4].x + 1, ry, thr_s, st_pid);
                cv->draw_text(colr[5], colr[5].x + 1, ry, cpu_s, st_cpu);
            }
        }

        /* 6. Bottom Status Bar */
        Rect bot_r = Rect(0, cv->height() - 1, cv->width(), 1);
        char mode_tag[32];
        if (mon->paused) {
            snprintf(mode_tag, sizeof(mode_tag), "PAUSED");
        } else {
            char rate_s[32];
            this->fmt.fixed1((double)mon->rate_ms / 1000.0, rate_s, sizeof(rate_s));
            snprintf(mode_tag, sizeof(mode_tag), "LIVE %ss", rate_s);
        }
        cv->status(bot_r,
                   "Q:Quit  R:Refresh  P:Pause  M/C/I:Sort(MEM/CPU/PID)  T:Theme  +/-:Rate  "
                   "Up/Dn:Nav",
                   mode_tag, &th);
    }
};

/* ------------------------------------------------------------------ */
/* Clock                                                               */
/* ------------------------------------------------------------------ */

class SysClock {
public:
    SysClock() {}

    int64_t now_ms(void) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000);
    }
};

/* ------------------------------------------------------------------ */
/* Application                                                         */
/* ------------------------------------------------------------------ */

class SysmonApp {
    Formatter fmt;
    SysmonView view;
    Presenter presenter;
    SysClock clock;
    string<arena> text_buf;

    void gp(const char *s) {
        fputs(s, stdout);
        fputc('\n', stdout);
    }

    bool check(bool ok, const char *msg) {
        if (!ok) {
            fprintf(stderr, "FAIL: %s\n", msg);
            return false;
        }
        return true;
    }

    void push_text_byte(uint8_t b) {
        size_t pos = this->text_buf.length();
        this->text_buf.push('\0');
        char *raw = (char *)(void *)this->text_buf.c_str();
        memcpy(raw + pos, &b, 1);
    }

    void push_text_cp(uint32_t cp) {
        if (cp < 0x80) {
            this->push_text_byte((uint8_t)cp);
        } else if (cp < 0x800) {
            this->push_text_byte((uint8_t)(0xC0 | (cp >> 6)));
            this->push_text_byte((uint8_t)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            this->push_text_byte((uint8_t)(0xE0 | (cp >> 12)));
            this->push_text_byte((uint8_t)(0x80 | ((cp >> 6) & 0x3F)));
            this->push_text_byte((uint8_t)(0x80 | (cp & 0x3F)));
        } else {
            this->push_text_byte((uint8_t)(0xF0 | (cp >> 18)));
            this->push_text_byte((uint8_t)(0x80 | ((cp >> 12) & 0x3F)));
            this->push_text_byte((uint8_t)(0x80 | ((cp >> 6) & 0x3F)));
            this->push_text_byte((uint8_t)(0x80 | (cp & 0x3F)));
        }
    }

    const char *screen_text(Canvas *c) {
        this->text_buf.clear();
        Cell *cs = c->cells();
        int w = c->width();
        int h = c->height();
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                uint32_t cp = cs[y * w + x].ch;
                if (cp == 0) cp = ' ';
                this->push_text_cp(cp);
            }
            this->push_text_byte('\n');
        }
        return this->text_buf.c_str();
    }

    void print_once(SysSnapshot *s) {
        char line[1024];
        snprintf(line, sizeof(line), "HEAVEN SYSMON — %s (%s)\n", s->hostname.c_str(),
                 s->os_name.c_str());
        this->gp(line);
        char pct[32], u[32], sy[32];
        this->fmt.pct(s->total_cpu_pct, pct, sizeof(pct));
        this->fmt.pct(s->user_cpu_pct, u, sizeof(u));
        this->fmt.pct(s->sys_cpu_pct, sy, sizeof(sy));
        snprintf(line, sizeof(line),
                 "CPU   : %s (%lldP / %lldL)  |  Usage: %s (User %s, Sys %s)\n",
                 s->cpu_model.c_str(), (long long)s->physical_cpus,
                 (long long)s->logical_cpus, pct, u, sy);
        this->gp(line);
        char up[32], l1[32], l5[32], l15[32];
        this->fmt.uptime(s->uptime_s, up, sizeof(up));
        this->fmt.fixed1(s->load1, l1, sizeof(l1));
        this->fmt.fixed1(s->load5, l5, sizeof(l5));
        this->fmt.fixed1(s->load15, l15, sizeof(l15));
        snprintf(line, sizeof(line), "Uptime: %s  |  Load: %s, %s, %s  |  Procs: %lld\n", up,
                 l1, l5, l15, (long long)s->total_procs);
        this->gp(line);
        char ru[32], rt[32], ra[32], rw[32], rc[32], rcm[32], rf[32];
        this->fmt.bytes(s->ram_used, ru, sizeof(ru));
        this->fmt.bytes(s->ram_total, rt, sizeof(rt));
        this->fmt.bytes(s->ram_app, ra, sizeof(ra));
        this->fmt.bytes(s->ram_wired, rw, sizeof(rw));
        this->fmt.bytes(s->ram_compressed, rcm, sizeof(rcm));
        this->fmt.bytes(s->ram_cached, rc, sizeof(rc));
        this->fmt.bytes(s->ram_free, rf, sizeof(rf));
        snprintf(line, sizeof(line),
                 "RAM   : %s / %s  (App %s, Wired %s, Compr %s, Cached %s, Free %s)\n", ru,
                 rt, ra, rw, rcm, rc, rf);
        this->gp(line);
        char su[32], st2[32];
        this->fmt.bytes(s->swap_used, su, sizeof(su));
        this->fmt.bytes(s->swap_total, st2, sizeof(st2));
        snprintf(line, sizeof(line), "Swap  : %s / %s\n", su, st2);
        this->gp(line);
        this->gp("Disks :\n");
        for (int64_t di = 0; di < s->disk_count; di++) {
            DiskInfo d = s->disks[di];
            double pct = d.total > 0 ? ((double)d.used * 100.0) / (double)d.total : 0.0;
            char du[32], dt[32], da[32], dp[32];
            this->fmt.bytes(d.used, du, sizeof(du));
            this->fmt.bytes(d.total, dt, sizeof(dt));
            this->fmt.bytes(d.avail, da, sizeof(da));
            this->fmt.pct(pct, dp, sizeof(dp));
            snprintf(line, sizeof(line), "  %s  %s / %s (%s, Free %s)\n", s->disk_mount(di),
                     du, dt, dp, da);
            this->gp(line);
        }
        this->gp("Top Processes:\n");
        int64_t limit = s->proc_count < 8 ? s->proc_count : 8;
        for (int64_t pi = 0; pi < limit; pi++) {
            ProcInfo p = s->procs[pi];
            char rss[32], cpu[32];
            this->fmt.bytes(p.rss, rss, sizeof(rss));
            this->fmt.cpu_time(p.cpu_ms, cpu, sizeof(cpu));
            snprintf(line, sizeof(line), "  %lld\t%s\t%s\tCPU %s\n", (long long)p.pid,
                     s->proc_name(pi), rss, cpu);
            this->gp(line);
        }
    }

    int dump_ansi_frame(void) {
        SysSnapshot snap = SysSnapshot();
        snap.init();
        double base_cpu = snap.total_cpu_pct > 6.0 ? snap.total_cpu_pct : 6.0;
        snap.seed_history(base_cpu);

        MonState mon = MonState();

        Canvas cv = Canvas();
        cv.alloc(96, 28);
        cv.clear(Style(0xD6DEEB, 0x0B0E16));
        this->view.draw(&snap, &mon, &cv);
        AnsiOut out = AnsiOut();
        ScreenFront front = ScreenFront();
        int n = cv.width() * cv.height();
        front.ensure(n);
        front.invalidate();
        this->presenter.present(&out, &cv, &front);
        if (out.count() > 0) fwrite(out.text(), 1, out.count(), stdout);
        fflush(stdout);
        front.drop();
        out.drop();
        cv.drop();
        snap.drop();
        return 0;
    }

    int run_tests(void) {
        char b[64];
        this->fmt.bytes(512, b, sizeof(b));
        if (!this->check(strcmp(b, "512 B") == 0, "format_bytes small failed")) return 1;
        this->fmt.bytes(1024 * 1024 * 16, b, sizeof(b));
        if (!this->check(strcmp(b, "16.0 MiB") == 0, "format_bytes MiB failed")) return 1;
        this->fmt.bytes(2LL * 1024 * 1024 * 1024, b, sizeof(b));
        if (!this->check(strcmp(b, "2.0 GiB") == 0, "format_bytes GiB failed")) return 1;
        this->fmt.uptime(3665, b, sizeof(b));
        if (!this->check(strcmp(b, "01:01:05") == 0, "format_uptime HH:MM:SS failed"))
            return 1;
        this->fmt.uptime(90060, b, sizeof(b));
        if (!this->check(strcmp(b, "1d 01h 01m") == 0, "format_uptime days failed")) return 1;
        this->fmt.cpu_time(123400, b, sizeof(b));
        if (!this->check(strcmp(b, "02:03.4") == 0, "format_cpu_time failed")) return 1;

        int64_t p_t[8] = { 100, 50, 1000, 0, 200, 0, 2000, 0 };
        int64_t c_t[8] = { 130, 70, 1050, 0, 215, 10, 2075, 0 };
        double out_c[32];
        double tot_p = 0.0;
        double u_p = 0.0;
        double s_p = 0.0;
        CpuMath math = CpuMath();
        math.deltas(p_t, c_t, 2, out_c, &tot_p, &u_p, &s_p);
        if (!this->check(fabs(out_c[0] - 50.0) < 0.01 && fabs(out_c[1] - 25.0) < 0.01,
                         "per-core delta math failed"))
            return 1;
        if (!this->check(fabs(tot_p - 37.5) < 0.01 && fabs(u_p - 22.5) < 0.01 &&
                             fabs(s_p - 15.0) < 0.01,
                         "aggregate CPU user/sys delta math failed"))
            return 1;

        SysSnapshot snap = SysSnapshot();
        snap.init();
        if (!this->check(snap.hostname.length() > 0 && snap.os_name.length() > 0 &&
                             snap.cpu_model.length() > 0,
                         "host/os/cpu metadata probe returned empty string")) {
            snap.drop();
            return 1;
        }
        if (!this->check(snap.core_count >= 1 && snap.logical_cpus >= 1,
                         "expected >= 1 CPU core")) {
            snap.drop();
            return 1;
        }
        if (!this->check(snap.ram_total > 0 && snap.ram_used >= 0 &&
                             snap.ram_used <= snap.ram_total,
                         "RAM telemetry values out of range")) {
            snap.drop();
            return 1;
        }
        if (!this->check(snap.disk_count >= 1 && snap.disks[0].total > 0,
                         "expected >= 1 mounted disk with total > 0")) {
            snap.drop();
            return 1;
        }
        if (!this->check(snap.proc_count >= 1 && snap.procs[0].pid > 0,
                         "expected >= 1 running process")) {
            snap.drop();
            return 1;
        }

        SysSnapshot snap_tui = SysSnapshot();
        snap_tui.init();
        MonState mon = MonState();
        bool running = true;
        Canvas cv = Canvas();
        cv.alloc(96, 28);
        const char *keys = "cmt";
        for (size_t i = 0; i < strlen(keys); i++) {
            cv.clear(Style(0xD6DEEB, 0x0B0E16));
            mon.handle_key(&snap_tui, (int)(unsigned char)keys[i], &running, 0);
            this->view.draw(&snap_tui, &mon, &cv);
        }
        bool ok = this->check(mon.sort_mode == SORT_MEM && mon.theme_idx == 1,
                              "hotkey sort/theme toggle state mismatch");
        const char *txt = this->screen_text(&cv);
        ok = this->check(strstr(txt, "HEAVEN SYSMON") != (const char *)0,
                         "sysmon screen missing header title") && ok;
        ok = this->check(strstr(txt, "CPU:") != (const char *)0 &&
                             strstr(txt, "Memory & Swap") != (const char *)0,
                         "sysmon screen missing CPU/Memory panels") && ok;
        ok = this->check(strstr(txt, "Storage & Disks") != (const char *)0 &&
                             strstr(txt, "Top Processes") != (const char *)0,
                         "sysmon screen missing Disks/Processes") && ok;
        cv.drop();
        snap_tui.drop();
        snap.drop();
        if (!ok) return 1;

        this->gp("PASS sysmon (native OS probes, CPU/RAM/Disk/Proc telemetry, formatting, "
                 "headless TUI)\n");
        return 0;
    }

    bool term_size(int *w, int *h) {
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

    void write_all(const uint8_t *data, size_t n) {
        size_t off = 0;
        while (off < n) {
            ssize_t got = write(STDOUT_FILENO, data + off, n - off);
            if (got <= 0) return;
            off += (size_t)got;
        }
    }

    int decode_keys(const uint8_t *buf, int n, int *keys, int max_keys) {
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

    int run_interactive(void) {
        if (isatty(STDIN_FILENO) != 1 || isatty(STDOUT_FILENO) != 1) {
            fputs("sysmon: open requires an interactive terminal (or run with --once / --test "
                  "/ --ansi-dump)\n",
                  stderr);
            return 1;
        }
        struct termios saved;
        if (tcgetattr(STDIN_FILENO, &saved) != 0) {
            fputs("sysmon: open requires an interactive terminal (or run with --once / --test "
                  "/ --ansi-dump)\n",
                  stderr);
            return 1;
        }
        struct termios raw = saved;
        cfmakeraw(&raw);
        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) return 1;
        const char *begin = "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[0m\x1b[2J\x1b[H";
        this->write_all((const uint8_t *)begin, strlen(begin));

        int tw = 80, th = 24;
        this->term_size(&tw, &th);
        Canvas cv = Canvas();
        cv.alloc(tw, th);
        ScreenFront front = ScreenFront();
        int front_n = tw * th;
        front.ensure(front_n);
        front.invalidate();
        AnsiOut out = AnsiOut();

        SysSnapshot snap = SysSnapshot();
        snap.init();
        MonState mon = MonState();
        mon.last_poll_ms = this->clock.now_ms();

        bool running = true;
        uint8_t inbuf[64];
        while (running) {
            int64_t now = this->clock.now_ms();
            int nw = tw, nh = th;
            this->term_size(&nw, &nh);
            if (nw != cv.width() || nh != cv.height()) {
                tw = nw;
                th = nh;
                cv.resize(tw, th);
                front_n = tw * th;
                front.ensure(front_n);
                front.invalidate();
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
                int kc = this->decode_keys(inbuf, (int)got, keys, 32);
                for (int i = 0; i < kc && running; i++) {
                    mon.handle_key(&snap, keys[i], &running, now);
                }
            }

            now = this->clock.now_ms();
            if (running && !mon.paused && (now - mon.last_poll_ms >= mon.rate_ms)) {
                snap.sample(mon.sort_mode);
                mon.last_poll_ms = now;
            }
            if (!running) break;

            Theme thm = Theme();
            if (mon.theme_idx % 2 == 1) thm.set_nord();
            else thm.set_dark();
            cv.clear(Style(thm.fg, thm.bg));
            this->view.draw(&snap, &mon, &cv);
            out.reset();
            this->presenter.present(&out, &cv, &front);
            if (out.count() > 0) this->write_all((const uint8_t *)out.text(), out.count());
        }

        const char *end = "\x1b[0m\x1b[?1000l\x1b[?1002l\x1b[?1006l\x1b[?7h\x1b[?25h\x1b[?1049l";
        this->write_all((const uint8_t *)end, strlen(end));
        tcsetattr(STDIN_FILENO, TCSANOW, &saved);
        front.drop();
        out.drop();
        cv.drop();
        snap.drop();
        return 0;
    }

public:
    SysmonApp() {
        this->fmt = Formatter();
        this->view = SysmonView();
        this->presenter = Presenter();
        this->clock = SysClock();
    }

    void drop(void) { this->text_buf.drop(); }

    int run(int argc, char **argv) {
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--test") == 0) return this->run_tests();
            if (strcmp(argv[i], "--once") == 0) {
                SysSnapshot s = SysSnapshot();
                s.init();
                this->print_once(&s);
                s.drop();
                return 0;
            }
            if (strcmp(argv[i], "--ansi-dump") == 0) return this->dump_ansi_frame();
        }
        return this->run_interactive();
    }
};

int main(int argc, char **argv) {
    SysmonApp app = SysmonApp();
    int rc = app.run(argc, argv);
    app.drop();
    return rc;
}
