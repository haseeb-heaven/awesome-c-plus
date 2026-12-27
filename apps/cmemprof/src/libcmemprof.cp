/* libcmemprof.cp — allocation interposer for cmemprof.
 *
 * Built as a shared library and loaded into a target with
 * DYLD_INSERT_LIBRARIES (macOS) or LD_PRELOAD (Linux). It interposes
 * malloc / calloc / realloc / free, records every allocation with its size,
 * backtrace and generation to the trace file named by CMEMPROF_OUT, keeps a
 * quarantine of recently freed blocks (to catch double frees and writes after
 * free), and appends an exit summary plus the surviving (leaked) allocations.
 *
 * Trace format (read by the cmemprof CLI):
 *   header: 512 bytes, magic "CMEMPROF", version 1
 *   events: fixed 192-byte records: kind, depth, seq, gen, ptr, size, new_ptr,
 *           time_ns and up to 16 frame addresses.
 */
#define _GNU_SOURCE 1
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <time.h>
#include <limits.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <cplus/cplus.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <malloc/malloc.h>
#else
#include <link.h>
extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t, size_t);
extern void *__libc_realloc(void *, size_t);
extern void __libc_free(void *);
#endif

#define CM_VERSION 1u
#define CM_MAX_FRAMES 16u
#define CM_HEADER_SIZE 512u
#define CM_BUF_BYTES (1u << 20)
#define CM_INIT_SLOTS (1u << 18)
#define CM_MAX_SLOTS (1u << 22)
#define CM_QUAR_DEFAULT 4096u
#define CM_QUAR_MAX 65536u
#define CM_PATTERN 0xDDu
#define CM_SCAN_BYTES 64u
#define CM_NOSLOT 0xFFFFFFFFFFFFFFFFULL

enum {
    CM_EV_ALLOC = 1,
    CM_EV_CALLOC = 2,
    CM_EV_FREE = 3,
    CM_EV_REALLOC = 4,
    CM_EV_VIOLATION = 5,
    CM_EV_EXIT = 6,
    CM_EV_LEAK = 7,
    CM_EV_UNKNOWN_FREE = 8
};

enum {
    CM_V_DOUBLE_FREE = 1,
    CM_V_INVALID_FREE = 2,
    CM_V_REALLOC_FREED = 3,
    CM_V_UAF_WRITE = 4
};

typedef struct CmEvent {
    uint32_t kind;
    uint32_t depth;
    uint64_t seq;
    uint64_t gen;
    uint64_t ptr;
    uint64_t size;
    uint64_t new_ptr;
    uint64_t time_ns;
    uint64_t frames[CM_MAX_FRAMES];
} CmEvent;

typedef struct CmHeader {
    char magic[8];
    uint32_t version;
    uint32_t header_size;
    uint64_t record_size;
    uint64_t image_base;
    uint64_t image_size;
    uint64_t start_ns;
    uint64_t pid;
    uint64_t pointer_size;
    uint64_t flags;
    char program[256];
    char args[184];
} CmHeader;

typedef struct CmSlot {
    uint64_t ptr;
    uint64_t size;
    uint64_t gen;
    uint32_t state; /* 0 empty, 1 live, 2 quarantined, 3 tombstone */
    uint32_t pad;
} CmSlot;

typedef struct CmQEntry {
    uint64_t ptr;
    uint64_t size;
    uint64_t gen;
} CmQEntry;

static int g_ready = 0;
static int g_enabled = 0;
static int g_fd = -1;

static void *(*g_rmalloc)(size_t) = NULL;
static void *(*g_rcalloc)(size_t, size_t) = NULL;
static void *(*g_rrealloc)(void *, size_t) = NULL;
static void (*g_rfree)(void *) = NULL;

static unsigned char g_boot[65536];
static size_t g_boot_used = 0;

static CPLUS_NULLABLE CmSlot *g_slots = NULL;
static uint64_t g_cap = 0;
static uint64_t g_count = 0;
static uint64_t g_filled = 0;

static CPLUS_NULLABLE CmQEntry *g_qring = NULL;
static uint64_t g_qcap = 0;
static uint64_t g_qhead = 0;
static uint64_t g_qtail = 0;
static uint64_t g_qcount = 0;

static CPLUS_NULLABLE unsigned char *g_buf = NULL;
static size_t g_buf_used = 0;

static uint64_t g_seq = 0;
static uint64_t g_live_blocks = 0;
static uint64_t g_live_bytes = 0;
static uint64_t g_total_allocs = 0;
static uint64_t g_total_frees = 0;
static uint64_t g_total_alloc_bytes = 0;
static uint64_t g_violations = 0;
static uint64_t g_own_base = 0;
static uint64_t g_own_end = 0;
static uint32_t g_depth_cfg = 6;
static uint64_t g_quar_limit = CM_QUAR_DEFAULT;
static uint64_t g_start_ns = 0;
static uint64_t g_quar_evicted = 0;
static char g_program[256];

static volatile int g_in_hook = 0;

static int cm_enter(void) {
    if (__sync_lock_test_and_set(&g_in_hook, 1) != 0)
        return 1;
    return 0;
}

static void cm_leave(void) {
    __sync_lock_release(&g_in_hook);
}

static uint64_t cm_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static CPLUS_NULLABLE void *cm_boot_alloc(size_t n) {
    size_t need = (n + 15u) & ~(size_t)15u;
    if (need == 0)
        need = 16u;
    if (g_boot_used + need > sizeof(g_boot))
        return NULL;
    void *p = (void *)(g_boot + g_boot_used);
    g_boot_used += need;
    return p;
}

static uint64_t cm_parse_u64(const char *s) {
    uint64_t v = 0;
    if (!s)
        return 0;
    while (*s == ' ' || *s == '\t')
        s++;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (uint64_t)(*s - '0');
        if (v > 100000000ULL)
            return 100000000ULL;
        s++;
    }
    return v;
}

static void cm_copy_str(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    if (!dst || cap == 0)
        return;
    if (src) {
        while (src[i] != 0 && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = 0;
}

static uint64_t cm_hash(uint64_t ptr, uint64_t cap) {
    uint64_t x = ptr >> 4;
    x *= 0x9E3779B97F4A7C15ULL;
    x ^= x >> 32;
    return x & (cap - 1u);
}

static uint64_t cm_find(uint64_t ptr) {
    uint64_t mask = g_cap - 1u;
    uint64_t i = cm_hash(ptr, g_cap);
    uint64_t probes = 0;
    while (probes < g_cap) {
        CmSlot *s = &g_slots[i];
        if (s->state == 0u)
            return CM_NOSLOT;
        if (s->state != 3u && s->ptr == ptr)
            return i;
        i = (i + 1u) & mask;
        probes++;
    }
    return CM_NOSLOT;
}

static void cm_slot_put_raw(CmSlot *table, uint64_t cap, uint64_t ptr,
                            uint64_t size, uint64_t gen, uint32_t state) {
    uint64_t mask = cap - 1u;
    uint64_t i = cm_hash(ptr, cap);
    while (table[i].state == 1u || table[i].state == 2u)
        i = (i + 1u) & mask;
    table[i].ptr = ptr;
    table[i].size = size;
    table[i].gen = gen;
    table[i].state = state;
}

static int cm_grow_table(void) {
    uint64_t ncap = g_cap == 0 ? CM_INIT_SLOTS : g_cap * 2u;
    uint64_t i = 0;
    uint64_t live = 0;
    size_t bytes = 0;
    CPLUS_NULLABLE CmSlot *next = NULL;
    if (ncap > CM_MAX_SLOTS)
        return -1;
    bytes = (size_t)ncap * sizeof(CmSlot);
    next = (CPLUS_NULLABLE CmSlot *)mmap((void *)0, bytes, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (next == (CPLUS_NULLABLE CmSlot *)(void *)MAP_FAILED)
        return -1;
    if (g_slots != NULL) {
        for (i = 0; i < g_cap; i++) {
            if (g_slots[i].state == 1u || g_slots[i].state == 2u) {
                cm_slot_put_raw(next, ncap, g_slots[i].ptr, g_slots[i].size,
                                g_slots[i].gen, g_slots[i].state);
                live++;
            }
        }
        munmap((void *)g_slots, (size_t)g_cap * sizeof(CmSlot));
    }
    g_slots = next;
    g_cap = ncap;
    g_filled = live;
    g_count = live;
    return 0;
}

static int cm_slot_insert(uint64_t ptr, uint64_t size, uint64_t gen, uint32_t state) {
    uint64_t mask = 0;
    uint64_t i = 0;
    uint64_t probes = 0;
    uint64_t first_tomb = CM_NOSLOT;
    if (g_cap == 0 || (g_filled + 1u) * 4u >= g_cap * 3u) {
        if (cm_grow_table() != 0)
            return -1;
    }
    mask = g_cap - 1u;
    i = cm_hash(ptr, g_cap);
    while (probes < g_cap) {
        CmSlot *s = &g_slots[i];
        if (s->state == 0u)
            break;
        if (s->state == 3u && first_tomb == CM_NOSLOT)
            first_tomb = i;
        i = (i + 1u) & mask;
        probes++;
    }
    if (first_tomb != CM_NOSLOT) {
        i = first_tomb;
        g_filled--;
    }
    g_slots[i].ptr = ptr;
    g_slots[i].size = size;
    g_slots[i].gen = gen;
    g_slots[i].state = state;
    g_count++;
    g_filled++;
    return 0;
}

static void cm_slot_drop(uint64_t idx) {
    g_slots[idx].state = 3u;
    g_count--;
}

static void cm_flush_locked(void) {
    size_t off = 0;
    if (g_fd < 0 || g_buf == NULL)
        return;
    while (off < g_buf_used) {
        ssize_t w = write(g_fd, g_buf + off, g_buf_used - off);
        if (w <= 0)
            break;
        off += (size_t)w;
    }
    g_buf_used = 0;
}

static void cm_emit_locked(const CmEvent *ev) {
    if (g_fd < 0 || g_buf == NULL)
        return;
    if (g_buf_used + sizeof(CmEvent) > CM_BUF_BYTES)
        cm_flush_locked();
    memcpy(g_buf + g_buf_used, ev, sizeof(CmEvent));
    g_buf_used += sizeof(CmEvent);
}

#ifdef __APPLE__
static CPLUS_NULLABLE const struct mach_header *cm_main_header(void) {
    char exe[PATH_MAX];
    char resolved[PATH_MAX];
    uint32_t sz = (uint32_t)sizeof(exe);
    uint32_t n = _dyld_image_count();
    uint32_t i = 0;
    if (_NSGetExecutablePath(exe, &sz) == 0) {
        if (realpath(exe, resolved) == NULL)
            snprintf(resolved, sizeof(resolved), "%s", exe);
        for (i = 0; i < n; i++) {
            const char *name = _dyld_get_image_name(i);
            if (name && strcmp(name, resolved) == 0)
                return _dyld_get_image_header(i);
        }
    }
    /* fall back to the first image whose name is not a dylib */
    for (i = 0; i < n; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && strlen(name) >= 6 && strcmp(name + strlen(name) - 6, ".dylib") != 0)
            return _dyld_get_image_header(i);
    }
    return _dyld_get_image_header(0);
}
#endif

#ifndef __APPLE__
static uint64_t cm_linux_base = 0;
static uint64_t cm_linux_size = 0;

static int cm_linux_image_cb(struct dl_phdr_info *info, size_t size, void *data) {
    uint64_t lo = 0;
    uint64_t hi = 0;
    int i;
    (void)size;
    (void)data;
    if (info->dlpi_name != NULL && info->dlpi_name[0] != '\0')
        return 0;
    lo = (uint64_t)info->dlpi_addr;
    hi = lo;
    for (i = 0; i < info->dlpi_phnum; i++) {
        if (info->dlpi_phdr[i].p_type == PT_LOAD) {
            uint64_t end = lo + (uint64_t)info->dlpi_phdr[i].p_vaddr +
                           (uint64_t)info->dlpi_phdr[i].p_memsz;
            if (end > hi)
                hi = end;
        }
    }
    cm_linux_base = lo;
    cm_linux_size = hi > lo ? hi - lo : 0;
    return 1;
}

static void cm_linux_image(void) {
    if (cm_linux_size != 0)
        return;
    dl_iterate_phdr(cm_linux_image_cb, NULL);
}
#endif

static uint64_t cm_image_base(void) {
#ifdef __APPLE__
    return (uint64_t)(uintptr_t)cm_main_header();
#else
    cm_linux_image();
    return cm_linux_base;
#endif
}

static uint64_t cm_image_size(void) {
#ifdef __APPLE__
    CPLUS_NULLABLE const struct mach_header_64 *h = (CPLUS_NULLABLE const struct mach_header_64 *)cm_main_header();
    const uint8_t *p = NULL;
    uint32_t i = 0;
    if (!h)
        return 0;
    p = (const uint8_t *)(h + 1);
    for (i = 0; i < h->ncmds; i++) {
        const struct load_command *lc = (const struct load_command *)p;
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *seg = (const struct segment_command_64 *)p;
            if (strncmp(seg->segname, "__TEXT", 16) == 0)
                return seg->vmsize;
        }
        if (lc->cmdsize < 8u)
            break;
        p += lc->cmdsize;
    }
    return 0;
#else
    cm_linux_image();
    return cm_linux_size;
#endif
}

static void cm_load_program_path(void) {
    const char *env = getenv("CMEMPROF_PROG");
    if (env && env[0] != 0) {
        cm_copy_str(g_program, sizeof(g_program), env);
        return;
    }
#ifdef __APPLE__
    {
        char tmp[512];
        uint32_t sz = (uint32_t)sizeof(tmp);
        if (_NSGetExecutablePath(tmp, &sz) == 0)
            cm_copy_str(g_program, sizeof(g_program), tmp);
    }
#else
    {
        char tmp[512];
        ssize_t n = readlink("/proc/self/exe", tmp, sizeof(tmp) - 1);
        if (n > 0) {
            tmp[n] = 0;
            cm_copy_str(g_program, sizeof(g_program), tmp);
        }
    }
#endif
}

static CPLUS_NULLABLE void *cm_pass_malloc(size_t n) {
#ifdef __APPLE__
    return malloc_zone_malloc(malloc_default_zone(), n);
#else
    return __libc_malloc(n);
#endif
}

static CPLUS_NULLABLE void *cm_pass_calloc(size_t n, size_t s) {
#ifdef __APPLE__
    return malloc_zone_calloc(malloc_default_zone(), n, s);
#else
    return __libc_calloc(n, s);
#endif
}

static CPLUS_NULLABLE void *cm_pass_realloc(void *p, size_t n) {
#ifdef __APPLE__
    return malloc_zone_realloc(malloc_default_zone(), p, n);
#else
    return __libc_realloc(p, n);
#endif
}

static void cm_pass_free(void *p) {
#ifdef __APPLE__
    malloc_zone_free(malloc_default_zone(), p);
#else
    __libc_free(p);
#endif
}

static void cm_ensure_init(void) {
    CPLUS_NULLABLE const char *out = NULL;
    if (g_ready)
        return;

#ifdef __APPLE__
    /* dlsym(RTLD_NEXT, "malloc") returns our own interposed hook here, so the
     * real allocator is reached through the malloc zone API instead. */
    g_rmalloc = cm_pass_malloc;
    g_rcalloc = cm_pass_calloc;
    g_rrealloc = cm_pass_realloc;
    g_rfree = cm_pass_free;
#else
    g_rmalloc = (void *(*)(size_t))dlsym(RTLD_NEXT, "malloc");
    g_rcalloc = (void *(*)(size_t, size_t))dlsym(RTLD_NEXT, "calloc");
    g_rrealloc = (void *(*)(void *, size_t))dlsym(RTLD_NEXT, "realloc");
    g_rfree = (void (*)(void *))dlsym(RTLD_NEXT, "free");
#endif
    if (!g_rmalloc || !g_rcalloc || !g_rrealloc || !g_rfree) {
        g_ready = 1;
        return;
    }

    out = getenv("CMEMPROF_OUT");
    if (!out || out[0] == 0) {
        g_ready = 1;
        return;
    }
    g_fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (g_fd < 0) {
        g_ready = 1;
        return;
    }
    {
        const char *d = getenv("CMEMPROF_DEPTH");
        uint64_t dv = d ? cm_parse_u64(d) : 6u;
        if (dv > CM_MAX_FRAMES)
            dv = CM_MAX_FRAMES;
        g_depth_cfg = (uint32_t)dv;
    }
    {
        const char *q = getenv("CMEMPROF_QUARANTINE");
        if (q && q[0] != 0) {
            uint64_t qv = cm_parse_u64(q);
            if (qv > CM_QUAR_MAX)
                qv = CM_QUAR_MAX;
            g_quar_limit = qv;
        }
        if (g_quar_limit > 0) {
            size_t qbytes = 0;
            g_qcap = g_quar_limit;
            qbytes = (size_t)g_qcap * sizeof(CmQEntry);
            g_qring = (CPLUS_NULLABLE CmQEntry *)mmap((void *)0, qbytes, PROT_READ | PROT_WRITE,
                                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (g_qring == (CPLUS_NULLABLE CmQEntry *)(void *)MAP_FAILED) {
                g_qring = NULL;
                g_qcap = 0;
                g_quar_limit = 0;
            }
        }
    }
    g_buf = (CPLUS_NULLABLE unsigned char *)mmap((void *)0, CM_BUF_BYTES, PROT_READ | PROT_WRITE,
                                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_buf == (CPLUS_NULLABLE unsigned char *)(void *)MAP_FAILED) {
        g_buf = NULL;
        close(g_fd);
        g_fd = -1;
        g_ready = 1;
        return;
    }
    g_buf_used = 0;
    {
        Dl_info self;
        if (dladdr((void *)(uintptr_t)&cm_ensure_init, &self) != 0) {
            g_own_base = (uint64_t)(uintptr_t)self.dli_fbase;
            g_own_end = g_own_base;
#ifdef __APPLE__
            {
                const struct mach_header_64 *oh = (const struct mach_header_64 *)(uintptr_t)g_own_base;
                const uint8_t *op = (const uint8_t *)(oh + 1);
                uint32_t oi = 0;
                for (oi = 0; oi < oh->ncmds; oi++) {
                    const struct load_command *olc = (const struct load_command *)op;
                    if (olc->cmd == LC_SEGMENT_64) {
                        const struct segment_command_64 *oseg = (const struct segment_command_64 *)op;
                        if (strncmp(oseg->segname, "__TEXT", 16) == 0) {
                            g_own_end = g_own_base + oseg->vmsize;
                            break;
                        }
                    }
                    if (olc->cmdsize < 8u)
                        break;
                    op += olc->cmdsize;
                }
            }
#endif
        }
    }
    g_start_ns = cm_now_ns();
    cm_load_program_path();
    if (cm_grow_table() != 0) {
        close(g_fd);
        g_fd = -1;
        g_ready = 1;
        return;
    }
    {
        CmHeader h;
        memset(&h, 0, sizeof(h));
        memcpy(h.magic, "CMEMPROF", 8);
        h.version = CM_VERSION;
        h.header_size = CM_HEADER_SIZE;
        h.record_size = (uint64_t)sizeof(CmEvent);
        h.image_base = cm_image_base();
        h.image_size = cm_image_size();
        h.start_ns = g_start_ns;
        h.pid = (uint64_t)getpid();
        h.pointer_size = (uint64_t)sizeof(void *);
        h.flags = 0;
        cm_copy_str(h.program, sizeof(h.program), g_program);
        cm_copy_str(h.args, sizeof(h.args), getenv("CMEMPROF_ARGS"));
        if (write(g_fd, &h, sizeof(h)) != (ssize_t)sizeof(h)) {
            close(g_fd);
            g_fd = -1;
            g_ready = 1;
            return;
        }
    }
    g_enabled = 1;
    g_ready = 1;
}

static uint32_t cm_capture(uint64_t *out, uint32_t want) {
    void *tmp[CM_MAX_FRAMES + 8];
    int n = 0;
    uint32_t i = 0;
    uint32_t start = 0;
    uint32_t kept = 0;
    if (want == 0 || g_depth_cfg == 0)
        return 0;
    if (want > CM_MAX_FRAMES)
        want = CM_MAX_FRAMES;
    n = backtrace(tmp, (int)(want + 6u));
    if (n <= 0)
        return 0;
    if (g_own_end > g_own_base) {
        while (start < (uint32_t)n) {
            uint64_t fa = (uint64_t)(uintptr_t)tmp[start];
            if (fa < g_own_base || fa >= g_own_end)
                break;
            start++;
        }
    } else {
        while (start < (uint32_t)n) {
            Dl_info info;
            if (dladdr(tmp[start], &info) == 0)
                break;
            if ((uint64_t)(uintptr_t)info.dli_fbase != g_own_base)
                break;
            start++;
        }
    }
    for (i = start; i < (uint32_t)n && kept < want; i++)
        out[kept++] = (uint64_t)(uintptr_t)tmp[i];
    return kept;
}

static void cm_fill_pattern(void *ptr, uint64_t size) {
    size_t n = (size_t)(size < CM_SCAN_BYTES ? size : CM_SCAN_BYTES);
    if (n > 0)
        memset(ptr, (int)CM_PATTERN, n);
}

static void cm_quarantine_evict_locked(void) {
    CmQEntry q;
    uint64_t idx = 0;
    if (g_qcount == 0 || g_qring == NULL || g_qcap == 0)
        return;
    q = g_qring[g_qhead];
    g_qhead = (g_qhead + 1u) % g_qcap;
    g_qcount--;
    g_quar_evicted++;
    idx = cm_find(q.ptr);
    if (idx != CM_NOSLOT && g_slots[idx].state == 2u)
        cm_slot_drop(idx);
    if (g_rfree)
        g_rfree((void *)(uintptr_t)q.ptr);
}

static void cm_on_alloc(void *ptr, uint64_t size, uint32_t kind) {
    CmEvent ev;
    uint64_t gen = 0;
    if (!g_enabled || !ptr)
        return;
    memset(&ev, 0, sizeof(ev));
    gen = ++g_seq;
    ev.kind = kind;
    ev.seq = gen;
    ev.gen = gen;
    ev.ptr = (uint64_t)(uintptr_t)ptr;
    ev.size = size;
    ev.time_ns = cm_now_ns();
    ev.depth = cm_capture(ev.frames, g_depth_cfg);
    g_live_blocks++;
    g_live_bytes += size;
    g_total_allocs++;
    g_total_alloc_bytes += size;
    if (cm_slot_insert((uint64_t)(uintptr_t)ptr, size, gen, 1u) != 0) {
        /* tracking table exhausted: the allocation is still logged */
    }
    cm_emit_locked(&ev);
}

static void cm_on_free(void *ptr) {
    CmEvent ev;
    uint64_t idx = cm_find((uint64_t)(uintptr_t)ptr);
    if (idx == CM_NOSLOT) {
        memset(&ev, 0, sizeof(ev));
        ev.kind = CM_EV_UNKNOWN_FREE;
        ev.ptr = (uint64_t)(uintptr_t)ptr;
        ev.time_ns = cm_now_ns();
        cm_emit_locked(&ev);
        if (g_rfree)
            g_rfree(ptr);
        return;
    }
    if (g_slots[idx].state == 2u) {
        memset(&ev, 0, sizeof(ev));
        ev.kind = CM_EV_VIOLATION;
        ev.seq = (uint64_t)CM_V_DOUBLE_FREE;
        ev.ptr = (uint64_t)(uintptr_t)ptr;
        ev.size = g_slots[idx].size;
        ev.gen = g_slots[idx].gen;
        ev.time_ns = cm_now_ns();
        ev.depth = cm_capture(ev.frames, g_depth_cfg);
        g_violations++;
        cm_emit_locked(&ev);
        return;
    }
    {
        uint64_t size = g_slots[idx].size;
        uint64_t gen = g_slots[idx].gen;
        memset(&ev, 0, sizeof(ev));
        ev.kind = CM_EV_FREE;
        ev.ptr = (uint64_t)(uintptr_t)ptr;
        ev.size = size;
        ev.gen = gen;
        ev.time_ns = cm_now_ns();
        if (g_live_blocks > 0)
            g_live_blocks--;
        g_live_bytes = g_live_bytes >= size ? g_live_bytes - size : 0;
        g_total_frees++;
        if (g_quar_limit > 0 && g_qring != NULL) {
            cm_fill_pattern(ptr, size);
            if (g_qcount == g_qcap)
                cm_quarantine_evict_locked();
            idx = cm_find((uint64_t)(uintptr_t)ptr);
            if (idx != CM_NOSLOT) {
                g_slots[idx].state = 2u;
                g_qring[g_qtail].ptr = (uint64_t)(uintptr_t)ptr;
                g_qring[g_qtail].size = size;
                g_qring[g_qtail].gen = gen;
                g_qtail = (g_qtail + 1u) % g_qcap;
                g_qcount++;
            } else if (g_rfree) {
                g_rfree(ptr);
            }
        } else {
            cm_slot_drop(idx);
            if (g_rfree)
                g_rfree(ptr);
        }
        cm_emit_locked(&ev);
    }
}

static void cm_finalize(void) {
    CmEvent ev;
    uint64_t i = 0;
    if (!g_enabled || g_fd < 0)
        return;

    /* use-after-free write check on quarantined blocks */
    if (g_qring != NULL && g_qcount > 0 && g_qcap > 0) {
        uint64_t k = 0;
        for (k = 0; k < g_qcount; k++) {
            uint64_t qi = (g_qhead + k) % g_qcap;
            CmQEntry q = g_qring[qi];
            uint64_t idx = cm_find(q.ptr);
            uint64_t n = 0;
            uint64_t off = 0;
            uint64_t bad = 0;
            CPLUS_NULLABLE unsigned char *bytes = (CPLUS_NULLABLE unsigned char *)(uintptr_t)q.ptr;
            if (idx == CM_NOSLOT || g_slots[idx].state != 2u)
                continue;
            n = q.size < CM_SCAN_BYTES ? q.size : CM_SCAN_BYTES;
            for (off = 0; off < n; off++) {
                if (bytes[off] != (unsigned char)CM_PATTERN)
                    bad++;
            }
            if (bad > 0) {
                memset(&ev, 0, sizeof(ev));
                ev.kind = CM_EV_VIOLATION;
                ev.seq = (uint64_t)CM_V_UAF_WRITE;
                ev.ptr = q.ptr;
                ev.size = q.size;
                ev.gen = g_slots[idx].gen;
                ev.new_ptr = bad;
                ev.time_ns = cm_now_ns();
                g_violations++;
                cm_emit_locked(&ev);
            }
        }
    }

    for (i = 0; i < g_cap; i++) {
        if (g_slots[i].state == 1u) {
            memset(&ev, 0, sizeof(ev));
            ev.kind = CM_EV_LEAK;
            ev.ptr = g_slots[i].ptr;
            ev.size = g_slots[i].size;
            ev.gen = g_slots[i].gen;
            ev.time_ns = cm_now_ns();
            cm_emit_locked(&ev);
        }
    }

    memset(&ev, 0, sizeof(ev));
    ev.kind = CM_EV_EXIT;
    ev.ptr = g_live_bytes;
    ev.size = g_live_blocks;
    ev.new_ptr = g_total_alloc_bytes;
    ev.gen = g_total_allocs;
    ev.seq = g_total_frees;
    ev.time_ns = cm_now_ns();
    ev.frames[0] = g_seq;
    ev.frames[1] = g_violations;
    ev.frames[2] = g_quar_evicted;
    ev.frames[3] = (uint64_t)g_quar_limit;
    cm_emit_locked(&ev);
    cm_flush_locked();
    close(g_fd);
    g_fd = -1;
    g_enabled = 0;
}

static CPLUS_NULLABLE void *cm_malloc_impl(size_t size) {
    CPLUS_NULLABLE void *p = NULL;
    if (!g_ready)
        return cm_pass_malloc(size);
    if (cm_enter()) {
        if (g_rmalloc)
            return g_rmalloc(size);
        return cm_pass_malloc(size);
    }
    p = g_rmalloc ? g_rmalloc(size) : cm_pass_malloc(size);
    if (g_enabled && p)
        cm_on_alloc(p, (uint64_t)size, CM_EV_ALLOC);
    cm_leave();
    return p;
}

static CPLUS_NULLABLE void *cm_calloc_impl(size_t n, size_t size) {
    CPLUS_NULLABLE void *p = NULL;
    if (!g_ready)
        return cm_pass_calloc(n, size);
    if (cm_enter()) {
        if (g_rcalloc)
            return g_rcalloc(n, size);
        return cm_pass_calloc(n, size);
    }
    if (size != 0 && n > (size_t)-1 / size) {
        cm_leave();
        return NULL;
    }
    p = g_rcalloc ? g_rcalloc(n, size) : cm_pass_calloc(n, size);
    if (g_enabled && p)
        cm_on_alloc(p, (uint64_t)(n * size), CM_EV_CALLOC);
    cm_leave();
    return p;
}

static CPLUS_NULLABLE void *cm_realloc_impl(void *ptr, size_t size) {
    CPLUS_NULLABLE void *np = NULL;
    uint64_t idx = 0;
    if (!g_ready)
        return cm_pass_realloc(ptr, size);
    if (cm_enter()) {
        if (g_rrealloc)
            return g_rrealloc(ptr, size);
        return cm_pass_realloc(ptr, size);
    }
    if (!ptr) {
        CPLUS_NULLABLE void *mp = NULL;
        mp = g_rmalloc ? g_rmalloc(size) : cm_pass_malloc(size);
        if (g_enabled && mp)
            cm_on_alloc(mp, (uint64_t)size, CM_EV_ALLOC);
        cm_leave();
        return mp;
    }
    if (size == 0) {
        if (g_enabled)
            cm_on_free(ptr);
        else if (g_rfree)
            g_rfree(ptr);
        else
            cm_pass_free(ptr);
        cm_leave();
        return NULL;
    }
    if (!g_enabled) {
        np = g_rrealloc ? g_rrealloc(ptr, size) : NULL;
        cm_leave();
        return np;
    }
    idx = cm_find((uint64_t)(uintptr_t)ptr);
    if (idx != CM_NOSLOT && g_slots[idx].state == 2u) {
        CmEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.kind = CM_EV_VIOLATION;
        ev.seq = (uint64_t)CM_V_REALLOC_FREED;
        ev.depth = cm_capture(ev.frames, g_depth_cfg);
        ev.ptr = (uint64_t)(uintptr_t)ptr;
        ev.size = g_slots[idx].size;
        ev.gen = g_slots[idx].gen;
        ev.time_ns = cm_now_ns();
        g_violations++;
        cm_emit_locked(&ev);
        cm_leave();
        return NULL;
    }
    if (idx == CM_NOSLOT) {
        np = g_rrealloc ? g_rrealloc(ptr, size) : cm_pass_realloc(ptr, size);
        cm_leave();
        return np;
    }
    {
        uint64_t old_size = g_slots[idx].size;
        uint64_t old_gen = g_slots[idx].gen;
        np = g_rrealloc ? g_rrealloc(ptr, size) : cm_pass_realloc(ptr, size);
        if (!np) {
            cm_leave();
            return NULL;
        }
        {
            CmEvent ev;
            uint64_t new_gen = ++g_seq;
            memset(&ev, 0, sizeof(ev));
            ev.kind = CM_EV_REALLOC;
            ev.seq = new_gen;
            ev.gen = new_gen;
            ev.ptr = (uint64_t)(uintptr_t)ptr;
            ev.new_ptr = (uint64_t)(uintptr_t)np;
            ev.size = (uint64_t)size;
            ev.time_ns = cm_now_ns();
            ev.depth = cm_capture(ev.frames, g_depth_cfg);
            cm_slot_drop(idx);
            cm_slot_insert((uint64_t)(uintptr_t)np, (uint64_t)size, new_gen, 1u);
            if (g_live_bytes >= old_size)
                g_live_bytes -= old_size;
            g_live_bytes += (uint64_t)size;
            g_total_allocs++;
            g_total_frees++;
            g_total_alloc_bytes += (uint64_t)size;
            if (old_gen == 0) { }
            cm_emit_locked(&ev);
        }
    }
    cm_leave();
    return np;
}

static void cm_free_impl(void *ptr) {
    if (!ptr)
        return;
    if (!g_ready) {
        cm_pass_free(ptr);
        return;
    }
    if (cm_enter()) {
        if (g_rfree)
            g_rfree(ptr);
        else
            cm_pass_free(ptr);
        return;
    }
    if (!g_enabled) {
        if (g_rfree)
            g_rfree(ptr);
        else
            cm_pass_free(ptr);
        cm_leave();
        return;
    }
    cm_on_free(ptr);
    cm_leave();
}

#ifdef __APPLE__
typedef struct CmInterpose {
    const void *replacement;
    const void *replacee;
} CmInterpose;

#define CM_INTERPOSE(rep, orig) \
    __attribute__((used, section("__DATA,__interpose"))) \
    static const CmInterpose cm_interpose_##orig = { \
        (const void *)(uintptr_t)&rep, (const void *)(uintptr_t)&orig }

static void *cm_hook_malloc(size_t size) { return cm_malloc_impl(size); }
static void *cm_hook_calloc(size_t n, size_t size) { return cm_calloc_impl(n, size); }
static void *cm_hook_realloc(void *ptr, size_t size) { return cm_realloc_impl(ptr, size); }
static void cm_hook_free(void *ptr) { cm_free_impl(ptr); }

CM_INTERPOSE(cm_hook_malloc, malloc);
CM_INTERPOSE(cm_hook_calloc, calloc);
CM_INTERPOSE(cm_hook_realloc, realloc);
CM_INTERPOSE(cm_hook_free, free);
#else
void *malloc(size_t size) { return cm_malloc_impl(size); }
void *calloc(size_t n, size_t size) { return cm_calloc_impl(n, size); }
void *realloc(void *ptr, size_t size) { return cm_realloc_impl(ptr, size); }
void free(void *ptr) { cm_free_impl(ptr); }
#endif

__attribute__((constructor))
static void cm_constructor(void) {
    cm_enter();
    cm_ensure_init();
    cm_leave();
}

__attribute__((destructor))
static void cm_destructor(void) {
    cm_enter();
    cm_finalize();
    cm_leave();
}
