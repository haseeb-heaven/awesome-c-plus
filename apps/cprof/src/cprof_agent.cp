/*
 * cprof_agent — sampling agent injected into a profiled process by `cprof run`.
 *
 * Built as a shared library (libcprof_agent.dylib) and loaded with
 * DYLD_INSERT_LIBRARIES. A constructor starts a detached timer thread that
 * samples every thread in the process at a fixed interval:
 *
 *   - thread_get_state(ARM_THREAD_STATE64) yields pc / fp / lr
 *   - the frame-pointer chain is walked with mach_vm_read_overwrite
 *   - program counters inside the main executable are converted to offsets
 *     from the executable's Mach-O header and written to CPROF_AGENT_OUT
 *
 * The output is one line per sample:
 *
 *   S <leaf-offset-hex> <caller-offset-hex> ...
 *
 * Offsets (not absolute addresses) make the samples ASLR-independent and let
 * cprof symbolise them later against the target's Mach-O symbol table.
 *
 * This file is macOS-only; the host build script skips it on other systems.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <errno.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach-o/loader.h>
#include <mach/thread_act.h>
#include <mach/thread_info.h>
#include <mach/arm/thread_status.h>
#include <crt_externs.h>
#include <cplus/cplus.h>

#define AGENT_MAX_FRAMES 64
#define AGENT_LINE_MAX 2048

static int g_fd = -1;
static int g_interval_ms = 5;
static volatile int g_stop = 0;
static uintptr_t g_base = 0;
static uint64_t g_text_size = 0;

static int addr_in_main(uint64_t pc, uint64_t *out_off) {
    if (pc < (uint64_t)g_base) return 0;
    uint64_t off = pc - (uint64_t)g_base;
    if (off >= g_text_size) return 0;
    *out_off = off;
    return 1;
}

static int read_frame(uint64_t addr, uint64_t *out_fp, uint64_t *out_ret) {
    uint64_t frame[2];
    frame[0] = 0;
    frame[1] = 0;
    mach_vm_size_t got = 0;
    kern_return_t kr = mach_vm_read_overwrite(
        mach_task_self(), (mach_vm_address_t)addr, sizeof(frame),
        (mach_vm_address_t)frame, &got);
    if (kr != KERN_SUCCESS || got < sizeof(frame)) return 0;
    *out_fp = frame[0];
    *out_ret = frame[1];
    return 1;
}

static void sample_thread(thread_t th) {
    arm_thread_state64_t state;
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    state.__pc = 0;
    state.__fp = 0;
    state.__lr = 0;
    state.__sp = 0;
    if (thread_get_state(th, ARM_THREAD_STATE64, (thread_state_t)&state, &count) != KERN_SUCCESS) {
        return;
    }
    uint64_t pcs[AGENT_MAX_FRAMES];
    int np = 0;
    uint64_t pc = (uint64_t)arm_thread_state64_get_pc(state);
    uint64_t fp = (uint64_t)arm_thread_state64_get_fp(state);
    uint64_t lr = (uint64_t)arm_thread_state64_get_lr(state);
    uint64_t off = 0;
    if (addr_in_main(pc, &off) && np < AGENT_MAX_FRAMES) pcs[np++] = off;

    uint64_t cur = fp;
    for (int depth = 0; depth < AGENT_MAX_FRAMES && cur != 0; depth++) {
        uint64_t next_fp = 0;
        uint64_t ret = 0;
        if (!read_frame(cur, &next_fp, &ret)) break;
        if (addr_in_main(ret, &off) && np < AGENT_MAX_FRAMES) pcs[np++] = off;
        if (next_fp <= cur || next_fp - cur > (uint64_t)(16u * 1024u * 1024u)) {
            if (np < AGENT_MAX_FRAMES && addr_in_main(lr, &off)) pcs[np++] = off;
            break;
        }
        cur = next_fp;
    }
    if (np == 0) return;

    char line[AGENT_LINE_MAX];
    int len = 0;
    line[len++] = 'S';
    for (int i = 0; i < np; i++) {
        int wrote = snprintf(line + len, (size_t)AGENT_LINE_MAX - (size_t)len, " %llx",
                             (unsigned long long)pcs[i]);
        if (wrote <= 0) break;
        len += wrote;
        if (len >= AGENT_LINE_MAX - 2) break;
    }
    line[len++] = '\n';
    if (g_fd >= 0) {
        ssize_t ignored = write(g_fd, line, (size_t)len);
        (void)ignored;
    }
}

static void sample_once(void) {
    thread_act_array_t threads = NULL;
    mach_msg_type_number_t nthreads = 0;
    if (task_threads(mach_task_self(), &threads, &nthreads) != KERN_SUCCESS) return;
    if (threads == NULL) return;
    for (mach_msg_type_number_t t = 0; t < nthreads; t++) {
        sample_thread(threads[t]);
        mach_port_deallocate(mach_task_self(), threads[t]);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)threads,
                  (vm_size_t)nthreads * sizeof(thread_t));
}

static CPLUS_NULLABLE void *sampler_main(void *arg) {
    (void)arg;
    while (g_stop == 0) {
        sample_once();
        usleep((useconds_t)g_interval_ms * 1000u);
    }
    return NULL;
}

static void parse_text_segment(const struct mach_header_64 *mh) {
    const struct load_command *lc = (const struct load_command *)(mh + 1);
    for (uint32_t i = 0; i < mh->ncmds; i++) {
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
            if (strcmp(seg->segname, "__TEXT") == 0) {
                g_text_size = (uint64_t)seg->vmsize;
            }
        }
        if (lc->cmdsize == 0) break;
        lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
    }
}

__attribute__((constructor)) static void agent_init(void) {
    const char *path = getenv("CPROF_AGENT_OUT");
    if (path == NULL || path[0] == 0) return;
    const char *iv = getenv("CPROF_AGENT_MS");
    if (iv != NULL) {
        int v = atoi(iv);
        if (v >= 1 && v <= 1000) g_interval_ms = v;
    }
    const struct mach_header_64 *mh = (const struct mach_header_64 *)_NSGetMachExecuteHeader();
    if (mh == NULL) return;
    g_base = (uintptr_t)mh;
    parse_text_segment(mh);
    if (g_text_size == 0) return;
    g_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (g_fd < 0) return;
    char hdr[96];
    int n = snprintf(hdr, sizeof(hdr), "H cprof-agent 1 %d\n", g_interval_ms);
    if (n > 0) {
        ssize_t ignored = write(g_fd, hdr, (size_t)n);
        (void)ignored;
    }
    pthread_t th;
    th = (pthread_t)0;
    if (pthread_create(&th, NULL, sampler_main, NULL) == 0) {
        pthread_detach(th);
    }
}

__attribute__((destructor)) static void agent_fini(void) {
    g_stop = 1;
    if (g_fd >= 0) {
        close(g_fd);
        g_fd = -1;
    }
}
