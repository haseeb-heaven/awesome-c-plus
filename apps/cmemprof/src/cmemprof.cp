/* cmemprof — memory profiler and leak checker for C+ programs.
 *
 * `cmemprof run -- ./program [args]` loads the C+-built interposer
 * (libcmemprof.dylib / .so) into the program, records every malloc / calloc /
 * realloc / free with its backtrace and generation, then analyses the trace
 * and reports leaks, double frees, writes after free, peak heap and a heap
 * timeline (text, JSON or SVG).
 *
 * `cmemprof report trace` analyses a trace file written by a previous run.
 */
#define _GNU_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <cplus/cplus.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

/* ---- analyzer classes (formerly cm_analyze.hp) ---- */
/* cm_analyze.hp — trace reader, heap/lifetime analysis and report writers for
 * cmemprof. Included by cmemprof.cp.
 *
 * Modern C+: trace records, analysis maps and the report are classes whose
 * state and behaviour live together; dynamic collections use the C+ stdlib
 * map<size_t, T, arena> instead of hand-rolled realloc arrays.
 *
 * The trace format matches src/libcmemprof.cp: a 512-byte CMEMPROF header
 * followed by fixed 184-byte events (kind, depth, seq, gen, ptr, size,
 * new_ptr, time_ns, 16 frames).
 */
#ifndef CM_ANALYZE_HP
#define CM_ANALYZE_HP

#include <cplus/cplus.h>
#include <stdbool.h>
#include "stdlib/arena.hp"
#include "stdlib/ctl/map.hp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>

#define CM_FRAMES 16u
#define CM_HDR_SIZE 512u
#define CM_EV_SIZE 184u
#define CM_TIMELINE_MAX 512u
#define CM_MAX_SITES 8192u
#define CM_RESOLVE_MAX 2048u
#define CM_LEAK_KINDS 1u

#define CM_EV_ALLOC 1u
#define CM_EV_CALLOC 2u
#define CM_EV_FREE 3u
#define CM_EV_REALLOC 4u
#define CM_EV_VIOLATION 5u
#define CM_EV_EXIT 6u
#define CM_EV_LEAK 7u
#define CM_EV_UNKNOWN_FREE 8u

#define CM_V_DOUBLE_FREE 1u
#define CM_V_INVALID_FREE 2u
#define CM_V_REALLOC_FREED 3u
#define CM_V_UAF_WRITE 4u

class CmHdr {
public:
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
};

class CmEv {
public:
    uint32_t kind;
    uint32_t depth;
    uint64_t seq;
    uint64_t gen;
    uint64_t ptr;
    uint64_t size;
    uint64_t new_ptr;
    uint64_t time_ns;
    uint64_t frames[CM_FRAMES];

    uint32_t capped_depth(void) {
        return this->depth > CM_FRAMES ? CM_FRAMES : this->depth;
    }
};

class CmOpts {
public:
    int leaks_only;
    int include_external;
    int no_symbols;
    int format_json;
    int fail_on_leak;
    int keep_trace;
    int has_min_size;
    int has_max_size;
    uint64_t min_size;
    uint64_t max_size;
    int top_n;
    int depth_opt;
    int quarantine_opt;
    char filter_fn[128];
    char svg_path[1024];
    char out_path[1024];
    char trace_out[1024];
    char program_override[1024];

    void defaults(void);
    int parse_option(int argc, char **argv, int *idx, int run_mode,
                     int *want_help, int *want_version);
};


static int cm_parse_u64_arg(const char *s, uint64_t *out) {
    CPLUS_NULLABLE char *end = NULL;
    unsigned long long v = 0;
    if (!s || *s == 0 || *s == '-')
        return -1;
    errno = 0;
    v = strtoull(s, &end, 10);
    if (errno != 0 || end == s || *end != 0)
        return -1;
    *out = (uint64_t)v;
    return 0;
}

/* Returns 1 when consumed, 0 when not an option (argument), -1 on error. */
int CmOpts::parse_option(int argc, char **argv, int *idx, int run_mode,
                         int *want_help, int *want_version) {
    const char *a = argv[*idx];
    if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
        *want_help = 1;
        return 1;
    }
    if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) {
        *want_version = 1;
        return 1;
    }
    if (strcmp(a, "--leaks-only") == 0) {
        this->leaks_only = 1;
        return 1;
    }
    if (strcmp(a, "--include-external") == 0) {
        this->include_external = 1;
        return 1;
    }
    if (strcmp(a, "--no-symbols") == 0) {
        this->no_symbols = 1;
        return 1;
    }
    if (strcmp(a, "--fail-on-leak") == 0) {
        this->fail_on_leak = 1;
        return 1;
    }
    if (strcmp(a, "--keep-trace") == 0) {
        this->keep_trace = 1;
        return 1;
    }
    if (strcmp(a, "--format") == 0 || strcmp(a, "--filter-fn") == 0 ||
        strcmp(a, "--min-size") == 0 || strcmp(a, "--max-size") == 0 ||
        strcmp(a, "--top") == 0 || strcmp(a, "--svg") == 0 ||
        strcmp(a, "--output") == 0 || strcmp(a, "-o") == 0 ||
        strcmp(a, "--program") == 0 || strcmp(a, "--trace-out") == 0 ||
        strcmp(a, "--backtrace-depth") == 0 || strcmp(a, "--quarantine") == 0) {
        CPLUS_NULLABLE const char *val = NULL;
        uint64_t num = 0;
        if (*idx + 1 >= argc) {
            fprintf(stderr, "cmemprof: %s needs a value\n", a);
            return -1;
        }
        val = argv[++(*idx)];
        if (strcmp(a, "--format") == 0) {
            if (strcmp(val, "json") == 0)
                this->format_json = 1;
            else if (strcmp(val, "text") == 0)
                this->format_json = 0;
            else {
                fprintf(stderr, "cmemprof: unknown format '%s' (text or json)\n", val);
                return -1;
            }
        } else if (strcmp(a, "--filter-fn") == 0) {
            snprintf(this->filter_fn, sizeof(this->filter_fn), "%s", val);
        } else if (strcmp(a, "--min-size") == 0) {
            if (cm_parse_u64_arg(val, &num) != 0) {
                fprintf(stderr, "cmemprof: invalid --min-size '%s'\n", val);
                return -1;
            }
            this->min_size = num;
            this->has_min_size = 1;
        } else if (strcmp(a, "--max-size") == 0) {
            if (cm_parse_u64_arg(val, &num) != 0) {
                fprintf(stderr, "cmemprof: invalid --max-size '%s'\n", val);
                return -1;
            }
            this->max_size = num;
            this->has_max_size = 1;
        } else if (strcmp(a, "--top") == 0) {
            if (cm_parse_u64_arg(val, &num) != 0 || num > 100000u) {
                fprintf(stderr, "cmemprof: invalid --top '%s'\n", val);
                return -1;
            }
            this->top_n = (int)num;
        } else if (strcmp(a, "--svg") == 0) {
            snprintf(this->svg_path, sizeof(this->svg_path), "%s", val);
        } else if (strcmp(a, "--output") == 0 || strcmp(a, "-o") == 0) {
            snprintf(this->out_path, sizeof(this->out_path), "%s", val);
        } else if (strcmp(a, "--program") == 0) {
            snprintf(this->program_override, sizeof(this->program_override), "%s", val);
        } else if (strcmp(a, "--trace-out") == 0) {
            if (!run_mode) {
                fprintf(stderr, "cmemprof: --trace-out is only valid with 'run'\n");
                return -1;
            }
            snprintf(this->trace_out, sizeof(this->trace_out), "%s", val);
        } else if (strcmp(a, "--backtrace-depth") == 0) {
            if (!run_mode) {
                fprintf(stderr, "cmemprof: --backtrace-depth is only valid with 'run'\n");
                return -1;
            }
            if (cm_parse_u64_arg(val, &num) != 0 || num > CM_FRAMES) {
                fprintf(stderr, "cmemprof: --backtrace-depth must be 0..16\n");
                return -1;
            }
            this->depth_opt = (int)num;
        } else if (strcmp(a, "--quarantine") == 0) {
            if (!run_mode) {
                fprintf(stderr, "cmemprof: --quarantine is only valid with 'run'\n");
                return -1;
            }
            if (cm_parse_u64_arg(val, &num) != 0 || num > 65536u) {
                fprintf(stderr, "cmemprof: --quarantine must be 0..65536\n");
                return -1;
            }
            this->quarantine_opt = (int)num;
        }
        return 1;
    }
    return 0;
}

void CmOpts::defaults(void) {
    this->leaks_only = 0;
    this->include_external = 0;
    this->no_symbols = 0;
    this->format_json = 0;
    this->fail_on_leak = 0;
    this->keep_trace = 0;
    this->has_min_size = 0;
    this->has_max_size = 0;
    this->min_size = 0;
    this->max_size = 0;
    this->top_n = 10;
    this->depth_opt = -1;
    this->quarantine_opt = -1;
    this->filter_fn[0] = 0;
    this->svg_path[0] = 0;
    this->out_path[0] = 0;
    this->trace_out[0] = 0;
    this->program_override[0] = 0;
}

class CmLiveEntry {
public:
    uint64_t ptr;
    uint64_t size;
    uint64_t gen;
    int32_t site;
    int32_t state; /* 0 empty, 1 live, 2 tombstone */
};

class CmSite {
public:
    uint64_t frames[CM_FRAMES];
    uint32_t depth;
    uint64_t live_bytes;
    uint64_t live_blocks;
    uint64_t total_bytes;
    uint64_t total_blocks;
};

class CmLeak {
public:
    uint64_t ptr;
    uint64_t size;
    uint64_t gen;
    uint64_t frames[CM_FRAMES];
    uint32_t depth;
    int32_t external;
    int32_t visible;
};

class CmViol {
public:
    uint64_t subtype;
    uint64_t ptr;
    uint64_t size;
    uint64_t gen;
    uint64_t bad_bytes;
    uint64_t time_ns;
    uint64_t frames[CM_FRAMES];
    uint32_t depth;
    uint64_t alloc_frames[CM_FRAMES];
    uint32_t alloc_depth;
};

class CmSample {
public:
    uint64_t t_ns;
    uint64_t live_bytes;
    uint64_t live_blocks;
};

class CmSym {
public:
    uint64_t addr;
    uint32_t kind; /* 0 unknown, 1 resolved */
    char text[192];
};

class CmGenFrames {
public:
    uint64_t gen;
    uint32_t depth;
    int32_t used;
    uint64_t frames[CM_FRAMES];
};


/* Typed growable lists: state + growth behaviour in one class. */
class CmLiveEntryList {
public:
    CmLiveEntry *items;
    size_t n;
    size_t cap;

    CmLiveEntryList() { this->live_init(); }
    void live_init(void) { this->items = NULL; this->n = 0; this->cap = 0; }
    size_t live_size(void) { return this->n; }
    int live_ensure(size_t need) {
        CmLiveEntry *next;
        size_t ncap;
        if (need <= this->cap) return 1;
        ncap = this->cap ? this->cap : 64u;
        while (ncap < need) ncap *= 2u;
        next = (CmLiveEntry *)realloc(this->items, ncap * sizeof(CmLiveEntry));
        if (!next) return 0;
        this->items = next;
        this->cap = ncap;
        return 1;
    }
    CmLiveEntry live_get(size_t i) {
        CmLiveEntry blank;
        if (i >= this->n) { memset(&blank, 0, sizeof(blank)); return blank; }
        return this->items[i];
    }
    void live_set(size_t i, CmLiveEntry v) {
        if (!this->live_ensure(i + 1u)) return;
        this->items[i] = v;
        if (i + 1u > this->n) this->n = i + 1u;
    }
    void live_clear(void) { if (this->items != NULL) free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
};

class CmSiteList {
public:
    CmSite *items;
    size_t n;
    size_t cap;

    CmSiteList() { this->site_init(); }
    void site_init(void) { this->items = NULL; this->n = 0; this->cap = 0; }
    size_t site_size(void) { return this->n; }
    int site_ensure(size_t need) {
        CmSite *next;
        size_t ncap;
        if (need <= this->cap) return 1;
        ncap = this->cap ? this->cap : 64u;
        while (ncap < need) ncap *= 2u;
        next = (CmSite *)realloc(this->items, ncap * sizeof(CmSite));
        if (!next) return 0;
        this->items = next;
        this->cap = ncap;
        return 1;
    }
    CmSite site_get(size_t i) {
        CmSite blank;
        if (i >= this->n) { memset(&blank, 0, sizeof(blank)); return blank; }
        return this->items[i];
    }
    void site_set(size_t i, CmSite v) {
        if (!this->site_ensure(i + 1u)) return;
        this->items[i] = v;
        if (i + 1u > this->n) this->n = i + 1u;
    }
    void site_clear(void) { if (this->items != NULL) free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
};

class CmSymList {
public:
    CmSym *items;
    size_t n;
    size_t cap;

    CmSymList() { this->sym_init(); }
    void sym_init(void) { this->items = NULL; this->n = 0; this->cap = 0; }
    size_t sym_size(void) { return this->n; }
    int sym_ensure(size_t need) {
        CmSym *next;
        size_t ncap;
        if (need <= this->cap) return 1;
        ncap = this->cap ? this->cap : 64u;
        while (ncap < need) ncap *= 2u;
        next = (CmSym *)realloc(this->items, ncap * sizeof(CmSym));
        if (!next) return 0;
        this->items = next;
        this->cap = ncap;
        return 1;
    }
    CmSym sym_get(size_t i) {
        CmSym blank;
        if (i >= this->n) { memset(&blank, 0, sizeof(blank)); return blank; }
        return this->items[i];
    }
    void sym_set(size_t i, CmSym v) {
        if (!this->sym_ensure(i + 1u)) return;
        this->items[i] = v;
        if (i + 1u > this->n) this->n = i + 1u;
    }
    void sym_clear(void) { if (this->items != NULL) free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
};

class CmGenFramesList {
public:
    CmGenFrames *items;
    size_t n;
    size_t cap;

    CmGenFramesList() { this->gen_init(); }
    void gen_init(void) { this->items = NULL; this->n = 0; this->cap = 0; }
    size_t gen_size(void) { return this->n; }
    int gen_ensure(size_t need) {
        CmGenFrames *next;
        size_t ncap;
        if (need <= this->cap) return 1;
        ncap = this->cap ? this->cap : 64u;
        while (ncap < need) ncap *= 2u;
        next = (CmGenFrames *)realloc(this->items, ncap * sizeof(CmGenFrames));
        if (!next) return 0;
        this->items = next;
        this->cap = ncap;
        return 1;
    }
    CmGenFrames gen_get(size_t i) {
        CmGenFrames blank;
        if (i >= this->n) { memset(&blank, 0, sizeof(blank)); return blank; }
        return this->items[i];
    }
    void gen_set(size_t i, CmGenFrames v) {
        if (!this->gen_ensure(i + 1u)) return;
        this->items[i] = v;
        if (i + 1u > this->n) this->n = i + 1u;
    }
    void gen_clear(void) { if (this->items != NULL) free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
};

class CmLeakList {
public:
    CmLeak *items;
    size_t n;
    size_t cap;

    CmLeakList() { this->leak_init(); }
    void leak_init(void) { this->items = NULL; this->n = 0; this->cap = 0; }
    size_t leak_size(void) { return this->n; }
    int leak_ensure(size_t need) {
        CmLeak *next;
        size_t ncap;
        if (need <= this->cap) return 1;
        ncap = this->cap ? this->cap : 64u;
        while (ncap < need) ncap *= 2u;
        next = (CmLeak *)realloc(this->items, ncap * sizeof(CmLeak));
        if (!next) return 0;
        this->items = next;
        this->cap = ncap;
        return 1;
    }
    CmLeak leak_get(size_t i) {
        CmLeak blank;
        if (i >= this->n) { memset(&blank, 0, sizeof(blank)); return blank; }
        return this->items[i];
    }
    void leak_set(size_t i, CmLeak v) {
        if (!this->leak_ensure(i + 1u)) return;
        this->items[i] = v;
        if (i + 1u > this->n) this->n = i + 1u;
    }
    void leak_clear(void) { if (this->items != NULL) free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
    void leak_drop(void) { free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
};

class CmViolList {
public:
    CmViol *items;
    size_t n;
    size_t cap;

    CmViolList() { this->viol_init(); }
    void viol_init(void) { this->items = NULL; this->n = 0; this->cap = 0; }
    size_t viol_size(void) { return this->n; }
    int viol_ensure(size_t need) {
        CmViol *next;
        size_t ncap;
        if (need <= this->cap) return 1;
        ncap = this->cap ? this->cap : 64u;
        while (ncap < need) ncap *= 2u;
        next = (CmViol *)realloc(this->items, ncap * sizeof(CmViol));
        if (!next) return 0;
        this->items = next;
        this->cap = ncap;
        return 1;
    }
    CmViol viol_get(size_t i) {
        CmViol blank;
        if (i >= this->n) { memset(&blank, 0, sizeof(blank)); return blank; }
        return this->items[i];
    }
    void viol_set(size_t i, CmViol v) {
        if (!this->viol_ensure(i + 1u)) return;
        this->items[i] = v;
        if (i + 1u > this->n) this->n = i + 1u;
    }
    void viol_clear(void) { if (this->items != NULL) free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
    void viol_drop(void) { free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
};

class CmSampleList {
public:
    CmSample *items;
    size_t n;
    size_t cap;

    CmSampleList() { this->sample_init(); }
    void sample_init(void) { this->items = NULL; this->n = 0; this->cap = 0; }
    size_t sample_size(void) { return this->n; }
    int sample_ensure(size_t need) {
        CmSample *next;
        size_t ncap;
        if (need <= this->cap) return 1;
        ncap = this->cap ? this->cap : 64u;
        while (ncap < need) ncap *= 2u;
        next = (CmSample *)realloc(this->items, ncap * sizeof(CmSample));
        if (!next) return 0;
        this->items = next;
        this->cap = ncap;
        return 1;
    }
    CmSample sample_get(size_t i) {
        CmSample blank;
        if (i >= this->n) { memset(&blank, 0, sizeof(blank)); return blank; }
        return this->items[i];
    }
    void sample_set(size_t i, CmSample v) {
        if (!this->sample_ensure(i + 1u)) return;
        this->items[i] = v;
        if (i + 1u > this->n) this->n = i + 1u;
    }
    void sample_clear(void) { if (this->items != NULL) free(this->items); this->items = NULL; this->n = 0; this->cap = 0; }
};

class CmLiveMap {
public:
    CmLiveEntryList ents;
    uint64_t live;
    uint64_t filled;

    CmLiveMap() {
        this->live = 0;
        this->filled = 0;
    }

    int live_rehash(uint64_t ncap);
    int64_t live_find(uint64_t ptr);
    int live_put(uint64_t ptr, uint64_t size, uint64_t gen, int32_t site);
    void live_remove_at(int64_t idx);
    void live_clear(void);
    void live_reset(void);
};

class CmSiteMap {
public:
    CmSiteList items;

    int site_slots_grow(map<size_t, int32_t, arena> *slots);
    int32_t site_intern(map<size_t, int32_t, arena> *slots, const uint64_t *frames, uint32_t depth);
    void site_clear(void);
    void site_reset(void);
};

class CmSymMap {
public:
    CmSymList items;

    int sym_slots_grow(map<size_t, int32_t, arena> *slots);
    int64_t sym_find(map<size_t, int32_t, arena> *slots, uint64_t addr);
    int32_t sym_intern(map<size_t, int32_t, arena> *slots, uint64_t addr);
    void sym_clear(void);
    void sym_reset(void);
};

class CmGenMap {
public:
    CmGenFramesList items;
    map<size_t, int32_t, arena> slots;

    int gen_slots_grow(void);
    int64_t gen_find(uint64_t gen);
    int32_t gen_intern(uint64_t gen);
    void gen_clear(void);
    void gen_reset(void);
};

class CmReport {
public:
    CmHdr hdr;
    int has_exit;
    int have_header;
    uint64_t events_total;
    uint64_t total_allocs;
    uint64_t total_frees;
    uint64_t total_alloc_bytes;
    uint64_t total_freed_bytes;
    uint64_t live_bytes;
    uint64_t live_blocks;
    uint64_t peak_bytes;
    uint64_t peak_blocks;
    uint64_t peak_time_ns;
    uint64_t end_time_ns;
    uint64_t duration_ns;
    uint64_t unknown_frees;
    uint64_t exit_live_bytes;
    uint64_t exit_live_blocks;
    uint64_t exit_alloc_bytes;
    uint64_t exit_total_allocs;
    uint64_t exit_total_frees;
    uint64_t quar_limit;
    uint64_t quar_evicted;
    CmLeakList leaks;
    CmViolList viols;
    CmSampleList samples;
    CmSiteMap sites;
    CmSymMap syms;
    map<size_t, int32_t, arena> site_slots;
    map<size_t, int32_t, arena> sym_slots;
    uint64_t leaks_external_blocks;
    uint64_t leaks_external_bytes;

    void clear(void);
    void reset_for_analysis(void);
    int add_leak(uint64_t ptr, uint64_t size, uint64_t gen);
    int add_viol(const CmEv *ev);
    void sample_push(uint64_t t_ns, uint64_t bytes, uint64_t blocks);
    void replay_alloc(CmLiveMap *live, uint64_t t_rel, uint64_t ptr, uint64_t size,
                      uint64_t gen, const uint64_t *frames, uint32_t depth);
    void replay_free(CmLiveMap *live, uint64_t ptr);
    const char *sym_text(uint64_t addr);
    void sym_intern_frames(const uint64_t *frames, uint32_t depth);
    int resolve_symbols(const CmOpts *opts);
    int stack_in_main(const uint64_t *frames, uint32_t depth);
    int stack_matches(const uint64_t *frames, uint32_t depth, const char *needle);
    int leak_matches(const CmLeak *l, const CmOpts *opts);
    int site_matches(const CmSite *s, const CmOpts *opts);
    void print_stack(FILE *out, const uint64_t *frames, uint32_t depth,
                     const char *indent, int max_frames);
    void print_text(FILE *out, const CmOpts *opts, const char *trace_path);
    void print_json(FILE *out, const CmOpts *opts, const char *trace_path);
    int write_svg(const char *path, const CmOpts *opts);
    int analyze_trace(const char *path, const CmOpts *opts, char *errbuf, size_t errcap);
    int emit_report(const CmOpts *opts, const char *trace_path, char *errbuf, size_t errcap);
    int failed_gate(const CmOpts *opts);
};

static uint64_t cm_mix64(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return x;
}

static uint64_t cm_next_pow2(uint64_t v) {
    uint64_t p = 16u;
    while (p < v)
        p <<= 1;
    return p;
}

static uint64_t cm_stack_hash(const uint64_t *frames, uint32_t depth) {
    uint64_t h = 1469598103934665603ULL;
    uint32_t i = 0;
    h ^= (uint64_t)depth;
    h *= 1099511628211ULL;
    for (i = 0; i < depth; i++) {
        h ^= frames[i];
        h *= 1099511628211ULL;
    }
    return h;
}

/* ---------- live allocation map ---------- */

void CmLiveMap::live_reset(void) {
    this->ents.live_init();
    this->live = 0;
    this->filled = 0;
}

int CmLiveMap::live_rehash(uint64_t ncap) {
    CmLiveEntryList next;
    CmLiveEntry blank;
    uint64_t i = 0;
    uint64_t live_count = 0;
    memset(&blank, 0, sizeof(blank));
    for (i = 0; i < ncap; i++)
        next.live_set(next.live_size(), blank);
    for (size_t oi = 0; oi < this->ents.live_size(); oi++) {
        CmLiveEntry e = this->ents.live_get(oi);
        if (e.state == 1) {
            uint64_t x = (e.ptr >> 4) + 0x9E3779B97F4A7C15ULL;
            uint64_t j = cm_mix64(x) & (ncap - 1u);
            while (next.live_get((size_t)j).state == 1)
                j = (j + 1u) & (ncap - 1u);
            next.live_set((size_t)j, e);
            live_count++;
        }
    }
    this->ents.live_clear();
    for (i = 0; i < ncap; i++)
        this->ents.live_set(this->ents.live_size(), next.live_get((size_t)i));
    this->live = live_count;
    this->filled = live_count;
    return 0;
}

int64_t CmLiveMap::live_find(uint64_t ptr) {
    uint64_t mask = 0;
    uint64_t j = 0;
    uint64_t probes = 0;
    if (this->ents.live_size() == 0)
        return -1;
    mask = (uint64_t)this->ents.live_size() - 1u;
    j = cm_mix64((ptr >> 4) + 0x9E3779B97F4A7C15ULL) & mask;
    while (probes < (uint64_t)this->ents.live_size()) {
        CmLiveEntry e = this->ents.live_get((size_t)j);
        if (e.state == 0)
            return -1;
        if (e.state == 1 && e.ptr == ptr)
            return (int64_t)j;
        j = (j + 1u) & mask;
        probes++;
    }
    return -1;
}

int CmLiveMap::live_put(uint64_t ptr, uint64_t size, uint64_t gen, int32_t site) {
    uint64_t mask = 0;
    uint64_t j = 0;
    if (this->ents.live_size() == 0 ||
        (this->filled + 1u) * 10u >= (uint64_t)this->ents.live_size() * 6u) {
        uint64_t ncap = this->ents.live_size() == 0 ? 16384u : (uint64_t)this->ents.live_size();
        while ((this->live + 1u) * 10u >= ncap * 6u)
            ncap *= 2u;
        if (this->live_rehash(ncap) != 0)
            return -1;
    }
    mask = (uint64_t)this->ents.live_size() - 1u;
    j = cm_mix64((ptr >> 4) + 0x9E3779B97F4A7C15ULL) & mask;
    while (this->ents.live_get((size_t)j).state == 1)
        j = (j + 1u) & mask;
    {
        CmLiveEntry e = this->ents.live_get((size_t)j);
        if (e.state == 0)
            this->filled++;
        e.ptr = ptr;
        e.size = size;
        e.gen = gen;
        e.site = site;
        e.state = 1;
        this->ents.live_set((size_t)j, e);
    }
    this->live++;
    return 0;
}

void CmLiveMap::live_remove_at(int64_t idx) {
    if (idx < 0)
        return;
    {
        CmLiveEntry e = this->ents.live_get((size_t)idx);
        e.state = 2;
        this->ents.live_set((size_t)idx, e);
    }
    if (this->live > 0)
        this->live--;
}

void CmLiveMap::live_clear(void) {
    this->ents.live_clear();
    this->live = 0;
    this->filled = 0;
}

/* ---------- allocation site aggregation ---------- */

void CmSiteMap::site_reset(void) {
    this->items.site_init();
}

int CmSiteMap::site_slots_grow(map<size_t, int32_t, arena> *slots) {
    uint64_t ncap = slots->size() == 0 ? 1024u : (uint64_t)slots->size() * 2u;
    map<size_t, int32_t, arena> next;
    uint64_t j = 0;
    for (j = 0; j < ncap; j++)
        next.set(next.size(), -1);
    for (size_t i = 0; i < this->items.site_size(); i++) {
        CmSite it = this->items.site_get(i);
        uint64_t m = ncap - 1u;
        uint64_t k = cm_mix64(cm_stack_hash(it.frames, it.depth)) & m;
        while (next.get((size_t)k) != -1)
            k = (k + 1u) & m;
        next.set((size_t)k, (int32_t)i);
    }
    slots->clear();
    for (j = 0; j < ncap; j++)
        slots->set(slots->size(), next.get((size_t)j));
    return 0;
}

int32_t CmSiteMap::site_intern(map<size_t, int32_t, arena> *slots, const uint64_t *frames, uint32_t depth) {
    uint64_t mask = 0;
    uint64_t k = 0;
    uint32_t i = 0;
    if (depth > CM_FRAMES)
        depth = CM_FRAMES;
    if (slots->size() == 0 ||
        (this->items.site_size() + 1u) * 2u >= slots->size()) {
        if (this->site_slots_grow(slots) != 0)
            return -1;
    }
    mask = (uint64_t)slots->size() - 1u;
    k = cm_mix64(cm_stack_hash(frames, depth)) & mask;
    while (slots->get((size_t)k) != -1) {
        int32_t id = slots->get((size_t)k);
        CmSite it = this->items.site_get((size_t)id);
        if (it.depth == depth &&
            memcmp(it.frames, frames, (size_t)depth * sizeof(uint64_t)) == 0)
            return id;
        k = (k + 1u) & mask;
    }
    if (this->items.site_size() >= CM_MAX_SITES)
        return -1;
    {
        CmSite it;
        memset(&it, 0, sizeof(it));
        it.depth = depth;
        for (i = 0; i < depth; i++)
            it.frames[i] = frames[i];
        this->items.site_set(this->items.site_size(), it);
        slots->set((size_t)k, (int32_t)(this->items.site_size() - 1u));
        return (int32_t)(this->items.site_size() - 1u);
    }
}

void CmSiteMap::site_clear(void) {
    this->items.site_clear();
}

/* ---------- generational frame map (pass 2) ---------- */

void CmGenMap::gen_reset(void) {
    this->items.gen_init();
    this->slots.clear();
}

int CmGenMap::gen_slots_grow(void) {
    uint64_t ncap = this->slots.size() == 0 ? 1024u : (uint64_t)this->slots.size() * 2u;
    map<size_t, int32_t, arena> next;
    uint64_t j = 0;
    for (j = 0; j < ncap; j++)
        next.set(next.size(), -1);
    for (size_t i = 0; i < this->items.gen_size(); i++) {
        CmGenFrames it = this->items.gen_get(i);
        uint64_t m = ncap - 1u;
        uint64_t k = cm_mix64(it.gen) & m;
        while (next.get((size_t)k) != -1)
            k = (k + 1u) & m;
        next.set((size_t)k, (int32_t)i);
    }
    this->slots.clear();
    for (j = 0; j < ncap; j++)
        this->slots.set(this->slots.size(), next.get((size_t)j));
    return 0;
}

int64_t CmGenMap::gen_find(uint64_t gen) {
    uint64_t mask = 0;
    uint64_t k = 0;
    uint64_t probes = 0;
    if (this->slots.size() == 0)
        return -1;
    mask = (uint64_t)this->slots.size() - 1u;
    k = cm_mix64(gen) & mask;
    while (probes < (uint64_t)this->slots.size()) {
        int32_t slot = this->slots.get((size_t)k);
        if (slot == -1)
            return -1;
        if (this->items.gen_get((size_t)slot).gen == gen)
            return slot;
        k = (k + 1u) & mask;
        probes++;
    }
    return -1;
}

int32_t CmGenMap::gen_intern(uint64_t gen) {
    int64_t found = this->gen_find(gen);
    uint64_t mask = 0;
    uint64_t k = 0;
    if (found >= 0)
        return (int32_t)found;
    if (this->slots.size() == 0 ||
        (this->items.gen_size() + 1u) * 2u >= this->slots.size()) {
        if (this->gen_slots_grow() != 0)
            return -1;
    }
    mask = (uint64_t)this->slots.size() - 1u;
    k = cm_mix64(gen) & mask;
    while (this->slots.get((size_t)k) != -1)
        k = (k + 1u) & mask;
    {
        CmGenFrames it;
        memset(&it, 0, sizeof(it));
        it.gen = gen;
        this->items.gen_set(this->items.gen_size(), it);
        this->slots.set((size_t)k, (int32_t)(this->items.gen_size() - 1u));
        return (int32_t)(this->items.gen_size() - 1u);
    }
}

void CmGenMap::gen_clear(void) {
    this->items.gen_clear();
    this->slots.clear();
}

/* ---------- symbol map ---------- */

void CmSymMap::sym_reset(void) {
    this->items.sym_init();
}

int CmSymMap::sym_slots_grow(map<size_t, int32_t, arena> *slots) {
    uint64_t ncap = slots->size() == 0 ? 512u : (uint64_t)slots->size() * 2u;
    map<size_t, int32_t, arena> next;
    uint64_t j = 0;
    for (j = 0; j < ncap; j++)
        next.set(next.size(), -1);
    for (size_t i = 0; i < this->items.sym_size(); i++) {
        CmSym it = this->items.sym_get(i);
        uint64_t m = ncap - 1u;
        uint64_t k = cm_mix64(it.addr) & m;
        while (next.get((size_t)k) != -1)
            k = (k + 1u) & m;
        next.set((size_t)k, (int32_t)i);
    }
    slots->clear();
    for (j = 0; j < ncap; j++)
        slots->set(slots->size(), next.get((size_t)j));
    return 0;
}

int64_t CmSymMap::sym_find(map<size_t, int32_t, arena> *slots, uint64_t addr) {
    uint64_t mask = 0;
    uint64_t k = 0;
    uint64_t probes = 0;
    if (slots->size() == 0)
        return -1;
    mask = (uint64_t)slots->size() - 1u;
    k = cm_mix64(addr) & mask;
    while (probes < (uint64_t)slots->size()) {
        int32_t slot = slots->get((size_t)k);
        if (slot == -1)
            return -1;
        if (this->items.sym_get((size_t)slot).addr == addr)
            return slot;
        k = (k + 1u) & mask;
        probes++;
    }
    return -1;
}

int32_t CmSymMap::sym_intern(map<size_t, int32_t, arena> *slots, uint64_t addr) {
    int64_t found = this->sym_find(slots, addr);
    uint64_t mask = 0;
    uint64_t k = 0;
    if (found >= 0)
        return (int32_t)found;
    if (this->items.sym_size() >= 8192u)
        return -1;
    if (slots->size() == 0 ||
        (this->items.sym_size() + 1u) * 2u >= slots->size()) {
        if (this->sym_slots_grow(slots) != 0)
            return -1;
    }
    mask = (uint64_t)slots->size() - 1u;
    k = cm_mix64(addr) & mask;
    while (slots->get((size_t)k) != -1)
        k = (k + 1u) & mask;
    {
        CmSym it;
        memset(&it, 0, sizeof(it));
        it.addr = addr;
        it.kind = 0;
        snprintf(it.text, sizeof(it.text), "0x%llx", (unsigned long long)addr);
        this->items.sym_set(this->items.sym_size(), it);
        slots->set((size_t)k, (int32_t)(this->items.sym_size() - 1u));
        return (int32_t)(this->items.sym_size() - 1u);
    }
}

void CmSymMap::sym_clear(void) {
    this->items.sym_clear();
}

/* ---------- subprocess capture for symbolizers ---------- */

static int cm_capture_argv(char *const argv[], char *out, size_t cap) {
    int pfd[2];
    pid_t pid = 0;
    ssize_t n = 0;
    size_t used = 0;
    int status = 0;
    if (cap == 0)
        return -1;
    out[0] = 0;
    if (pipe(pfd) != 0)
        return -1;
    pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    while (used + 1 < cap) {
        n = read(pfd[0], out + used, cap - 1 - used);
        if (n <= 0)
            break;
        used += (size_t)n;
    }
    out[used] = 0;
    close(pfd[0]);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return -1;
    return 0;
}

static void cm_trim_line(char *s) {
    size_t n = 0;
    while (s[n] != 0)
        n++;
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[n - 1] = 0;
        n--;
    }
}

static void cm_clean_atos_line(const char *raw, uint64_t addr, char *out, size_t cap) {
    char buf[256];
    char func[128];
    char loc[128];
    size_t len = 0;
    size_t i = 0;
    size_t fl = 0;
    size_t open = 0;
    int found_loc = 0;
    snprintf(buf, sizeof(buf), "%s", raw);
    cm_trim_line(buf);
    len = strlen(buf);
    if (len == 0 || (buf[0] == '0' && buf[1] == 'x' && strchr(buf, ' ') == NULL)) {
        snprintf(out, cap, "0x%llx", (unsigned long long)addr);
        return;
    }
    while (fl < len && buf[fl] != ' ' && buf[fl] != '(')
        fl++;
    if (fl >= sizeof(func))
        fl = sizeof(func) - 1;
    memcpy(func, buf, fl);
    func[fl] = 0;
    if (fl == 0) {
        snprintf(func, sizeof(func), "0x%llx", (unsigned long long)addr);
    }
    loc[0] = 0;
    for (i = len; i > 0; i--) {
        if (buf[i - 1] == '(') {
            size_t close = 0;
            open = i - 1;
            close = open + 1;
            while (close < len && buf[close] != ')')
                close++;
            if (close < len && close > open + 1 && close - open - 1 < sizeof(loc)) {
                /* last parenthesised group that contains a colon is the location */
                size_t k = open + 1;
                int colon = 0;
                for (k = open + 1; k < close; k++) {
                    if (buf[k] == ':')
                        colon = 1;
                }
                if (colon) {
                    memcpy(loc, buf + open + 1, close - open - 1);
                    loc[close - open - 1] = 0;
                    found_loc = 1;
                }
            }
            break;
        }
    }
    if (found_loc && loc[0] != 0)
        snprintf(out, cap, "%s  %s", func, loc);
    else
        snprintf(out, cap, "%s", buf);
}

/* ---------- report: live state, symbols and symbolizer ---------- */

void CmReport::clear(void) {
    this->leaks.leak_clear();
    this->viols.viol_clear();
    this->samples.sample_clear();
    this->sites.site_reset();
    this->site_slots.clear();
    this->syms.sym_reset();
    this->sym_slots.clear();
    memset(&this->hdr, 0, sizeof(this->hdr));
    this->has_exit = 0;
    this->have_header = 0;
    this->events_total = 0;
    this->total_allocs = 0;
    this->total_frees = 0;
    this->total_alloc_bytes = 0;
    this->total_freed_bytes = 0;
    this->live_bytes = 0;
    this->live_blocks = 0;
    this->peak_bytes = 0;
    this->peak_blocks = 0;
    this->peak_time_ns = 0;
    this->end_time_ns = 0;
    this->duration_ns = 0;
    this->unknown_frees = 0;
    this->exit_live_bytes = 0;
    this->exit_live_blocks = 0;
    this->exit_alloc_bytes = 0;
    this->exit_total_allocs = 0;
    this->exit_total_frees = 0;
    this->quar_limit = 0;
    this->quar_evicted = 0;
    this->leaks_external_blocks = 0;
    this->leaks_external_bytes = 0;
}

void CmReport::reset_for_analysis(void) {
    this->leaks.leak_init();
    this->viols.viol_init();
    this->samples.sample_init();
    this->sites.site_reset();
    this->site_slots.clear();
    this->syms.sym_reset();
    this->sym_slots.clear();
    memset(&this->hdr, 0, sizeof(this->hdr));
    this->has_exit = 0;
    this->have_header = 0;
    this->events_total = 0;
    this->total_allocs = 0;
    this->total_frees = 0;
    this->total_alloc_bytes = 0;
    this->total_freed_bytes = 0;
    this->live_bytes = 0;
    this->live_blocks = 0;
    this->peak_bytes = 0;
    this->peak_blocks = 0;
    this->peak_time_ns = 0;
    this->end_time_ns = 0;
    this->duration_ns = 0;
    this->unknown_frees = 0;
    this->exit_live_bytes = 0;
    this->exit_live_blocks = 0;
    this->exit_alloc_bytes = 0;
    this->exit_total_allocs = 0;
    this->exit_total_frees = 0;
    this->quar_limit = 0;
    this->quar_evicted = 0;
    this->leaks_external_blocks = 0;
    this->leaks_external_bytes = 0;
}

int CmReport::add_leak(uint64_t ptr, uint64_t size, uint64_t gen) {
    CmLeak l;
    memset(&l, 0, sizeof(l));
    l.ptr = ptr;
    l.size = size;
    l.gen = gen;
    this->leaks.leak_set(this->leaks.leak_size(), l);
    return (int)(this->leaks.leak_size() - 1u);
}

int CmReport::add_viol(const CmEv *ev) {
    CmViol v;
    memset(&v, 0, sizeof(v));
    v.subtype = ev->seq;
    v.ptr = ev->ptr;
    v.size = ev->size;
    v.gen = ev->gen;
    v.bad_bytes = ev->new_ptr;
    v.time_ns = ev->time_ns;
    v.depth = ev->depth > CM_FRAMES ? CM_FRAMES : ev->depth;
    memcpy(v.frames, ev->frames, (size_t)v.depth * sizeof(uint64_t));
    this->viols.viol_set(this->viols.viol_size(), v);
    return (int)(this->viols.viol_size() - 1u);
}

const char *CmReport::sym_text(uint64_t addr) {
    static char out[192];
    CmSymList *sym_list = &this->syms.items;
    int64_t idx = this->syms.sym_find(&this->sym_slots, addr);
    CmSym sy;
    if (idx < 0) {
        int32_t added = this->syms.sym_intern(&this->sym_slots, addr);
        if (added < 0)
            return "?";
        idx = added;
    }
    sy = sym_list->sym_get((size_t)idx);
    snprintf(out, sizeof(out), "%s", sy.text);
    return out;
}

void CmReport::sym_intern_frames(const uint64_t *frames, uint32_t depth) {
    uint32_t i = 0;
    uint32_t n = depth > CM_FRAMES ? CM_FRAMES : depth;
    for (i = 0; i < n; i++) {
        if (frames[i] != 0)
            (void)this->syms.sym_intern(&this->sym_slots, frames[i]);
    }
}

int CmReport::resolve_symbols(const CmOpts *opts) {
    CmSiteList *site_list = &this->sites.items;
    CmSymList *sym_list = &this->syms.items;
    char program[1024];
    size_t addr_count = 0;
    size_t i = 0;
    uint64_t lo = 0;
    uint64_t hi = 0;
    map<size_t, uint64_t, arena> addrs;
    if (opts->no_symbols || !this->have_header)
        return 0;
    if (opts->program_override[0] != 0)
        snprintf(program, sizeof(program), "%s", opts->program_override);
    else
        snprintf(program, sizeof(program), "%s", this->hdr.program);
    if (program[0] == 0)
        return 0;
    if (access(program, R_OK) != 0)
        return 0;
    lo = this->hdr.image_base;
    hi = this->hdr.image_size > 0 ? lo + this->hdr.image_size : 0;
    /* intern every address used by the report and collect those to resolve */
    for (i = 0; i < this->leaks.leak_size(); i++) {
        CmLeak l = this->leaks.leak_get(i);
        this->sym_intern_frames(l.frames, l.depth);
    }
    for (i = 0; i < this->viols.viol_size(); i++) {
        CmViol v = this->viols.viol_get(i);
        this->sym_intern_frames(v.frames, v.depth);
        this->sym_intern_frames(v.alloc_frames, v.alloc_depth);
    }
    for (i = 0; i < site_list->site_size(); i++) {
        CmSite s = site_list->site_get(i);
        this->sym_intern_frames(s.frames, s.depth);
    }
    for (i = 0; i < sym_list->sym_size() && addr_count < CM_RESOLVE_MAX; i++) {
        CmSym sy = sym_list->sym_get(i);
        uint64_t a = sy.addr;
        if (a == 0)
            continue;
        if (hi > 0 && (a < lo || a >= hi)) {
            char tmp[192];
            snprintf(tmp, sizeof(tmp), "0x%llx  [external]", (unsigned long long)a);
            snprintf(sy.text, sizeof(sy.text), "%s", tmp);
            sym_list->sym_set(i, sy);
            continue;
        }
        addrs.set(addrs.size(), a);
        addr_count++;
    }
    if (addr_count == 0)
        return 0;
#ifdef __APPLE__
    {
        size_t argc = 0;
        char *argv[CM_RESOLVE_MAX + 8];
        char numbuf[CM_RESOLVE_MAX][24];
        char base[32];
        CPLUS_NULLABLE char *out = NULL;
        size_t outcap = addr_count * 256u + 256u;
        int rc = -1;
        if ((out = (char *)malloc(outcap)) != NULL) {
            snprintf(base, sizeof(base), "0x%llx", (unsigned long long)lo);
            argv[argc++] = (char *)"atos";
            argv[argc++] = (char *)"-o";
            argv[argc++] = program;
            argv[argc++] = (char *)"-l";
            argv[argc++] = base;
            for (i = 0; i < addr_count; i++) {
                snprintf(numbuf[i], 24, "0x%llx", (unsigned long long)addrs.get(i));
                argv[argc++] = numbuf[i];
            }
            argv[argc] = NULL;
            rc = cm_capture_argv(argv, out, outcap);
        }
        if (rc == 0 && out != NULL) {
            size_t off = 0;
            size_t li = 0;
            while (li < addr_count && off < outcap && out[off] != 0) {
                size_t end = off;
                char saved[512];
                size_t len = 0;
                while (out[end] != 0 && out[end] != '\n')
                    end++;
                len = end - off;
                if (len >= sizeof(saved))
                    len = sizeof(saved) - 1u;
                memcpy(saved, out + off, len);
                saved[len] = 0;
                {
                    int64_t idx = this->syms.sym_find(&this->sym_slots, addrs.get(li));
                    if (idx >= 0) {
                        char cleaned[192];
                        CmSym sy = sym_list->sym_get((size_t)idx);
                        cm_clean_atos_line(saved, addrs.get(li), cleaned, sizeof(cleaned));
                        snprintf(sy.text, sizeof(sy.text), "%s", cleaned);
                        sy.kind = 1;
                        sym_list->sym_set((size_t)idx, sy);
                    }
                }
                li++;
                off = end;
                if (out[off] == '\n')
                    off++;
            }
        }
        free(out);
    }
#else
    {
        size_t argc = 0;
        char *argv[CM_RESOLVE_MAX + 8];
        char numbuf[CM_RESOLVE_MAX][24];
        CPLUS_NULLABLE char *out = NULL;
        size_t outcap = addr_count * 256u + 256u;
        int rc = -1;
        if ((out = (char *)malloc(outcap)) != NULL) {
            argv[argc++] = (char *)"addr2line";
            argv[argc++] = (char *)"-f";
            argv[argc++] = (char *)"-C";
            argv[argc++] = (char *)"-e";
            argv[argc++] = program;
            for (i = 0; i < addr_count; i++) {
                snprintf(numbuf[i], 24, "0x%llx", (unsigned long long)(addrs.get(i) - lo));
                argv[argc++] = numbuf[i];
            }
            argv[argc] = NULL;
            rc = cm_capture_argv(argv, out, outcap);
        }
        if (rc == 0 && out != NULL) {
            size_t off = 0;
            size_t li = 0;
            while (li < addr_count && off < outcap && out[off] != 0) {
                size_t e1 = off;
                size_t e2 = 0;
                size_t l1 = 0;
                size_t l2 = 0;
                char func[128];
                char loc[128];
                while (out[e1] != 0 && out[e1] != '\n')
                    e1++;
                l1 = e1 - off;
                if (l1 >= sizeof(func))
                    l1 = sizeof(func) - 1u;
                memcpy(func, out + off, l1);
                func[l1] = 0;
                cm_trim_line(func);
                off = e1;
                if (out[off] == '\n')
                    off++;
                e2 = off;
                while (out[e2] != 0 && out[e2] != '\n')
                    e2++;
                l2 = e2 - off;
                if (l2 >= sizeof(loc))
                    l2 = sizeof(loc) - 1u;
                memcpy(loc, out + off, l2);
                loc[l2] = 0;
                cm_trim_line(loc);
                off = e2;
                if (out[off] == '\n')
                    off++;
                if (strcmp(func, "??") != 0) {
                    int64_t idx = this->syms.sym_find(&this->sym_slots, addrs.get(li));
                    if (idx >= 0) {
                        CmSym sy = sym_list->sym_get((size_t)idx);
                        snprintf(sy.text, sizeof(sy.text), "%s  %s", func, loc);
                        sy.kind = 1;
                        sym_list->sym_set((size_t)idx, sy);
                    }
                }
                li++;
            }
        }
        free(out);
    }
#endif
    return 0;
}

/* ---------- analysis ---------- */

void CmReport::sample_push(uint64_t t_ns, uint64_t bytes, uint64_t blocks) {
    CmSample s;
    if (this->samples.sample_size() >= CM_TIMELINE_MAX)
        return;
    s.t_ns = t_ns;
    s.live_bytes = bytes;
    s.live_blocks = blocks;
    this->samples.sample_set(this->samples.sample_size(), s);
}

void CmReport::replay_alloc(CmLiveMap *live, uint64_t t_rel, uint64_t ptr, uint64_t size,
                            uint64_t gen, const uint64_t *frames, uint32_t depth) {
    CmSiteList *site_list = &this->sites.items;
    int32_t site = this->sites.site_intern(&this->site_slots, frames, depth);
    live->live_put(ptr, size, gen, site);
    this->total_allocs++;
    this->total_alloc_bytes += size;
    this->live_bytes += size;
    this->live_blocks++;
    if (this->live_bytes > this->peak_bytes) {
        this->peak_bytes = this->live_bytes;
        this->peak_time_ns = t_rel;
    }
    if (this->live_blocks > this->peak_blocks)
        this->peak_blocks = this->live_blocks;
    if (site >= 0) {
        CmSite st = site_list->site_get((size_t)site);
        st.live_bytes += size;
        st.live_blocks++;
        st.total_bytes += size;
        st.total_blocks++;
        site_list->site_set((size_t)site, st);
    }
}

void CmReport::replay_free(CmLiveMap *live, uint64_t ptr) {
    CmSiteList *site_list = &this->sites.items;
    int64_t idx = live->live_find(ptr);
    if (idx < 0)
        return;
    {
        CmLiveEntry e = live->ents.live_get((size_t)idx);
        this->total_frees++;
        this->total_freed_bytes += e.size;
        if (this->live_bytes >= e.size)
            this->live_bytes -= e.size;
        else
            this->live_bytes = 0;
        if (this->live_blocks > 0)
            this->live_blocks--;
        if (e.site >= 0 && (size_t)e.site < site_list->site_size()) {
            CmSite st = site_list->site_get((size_t)e.site);
            if (st.live_bytes >= e.size)
                st.live_bytes -= e.size;
            else
                st.live_bytes = 0;
            if (st.live_blocks > 0)
                st.live_blocks--;
            site_list->site_set((size_t)e.site, st);
        }
        live->live_remove_at(idx);
    }
}

int CmReport::analyze_trace(const char *path, const CmOpts *opts, char *errbuf, size_t errcap) {
    FILE *f = NULL;
    long fsize = 0;
    uint64_t nevents = 0;
    uint64_t stride = 1;
    uint64_t i = 0;
    uint64_t start_ns = 0;
    uint64_t last_time = 0;
    CmLiveMap live;
    CmGenMap genmap;
    int ret = -1;

    this->reset_for_analysis();
    live.live_reset();
    genmap.gen_reset();
    f = fopen(path, "rb");
    if (!f) {
        snprintf(errbuf, errcap, "cannot open trace '%s': %s", path, strerror(errno));
        return -2;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        snprintf(errbuf, errcap, "cannot seek trace '%s'", path);
        fclose(f);
        return -2;
    }
    fsize = ftell(f);
    if (fsize < (long)CM_HDR_SIZE) {
        snprintf(errbuf, errcap, "trace '%s' is too short (%ld bytes)", path, fsize);
        fclose(f);
        return -2;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        snprintf(errbuf, errcap, "cannot seek trace '%s'", path);
        fclose(f);
        return -2;
    }
    if (fread(&this->hdr, 1, sizeof(CmHdr), f) != sizeof(CmHdr)) {
        snprintf(errbuf, errcap, "cannot read trace header");
        fclose(f);
        return -2;
    }
    if (memcmp(this->hdr.magic, "CMEMPROF", 8) != 0) {
        snprintf(errbuf, errcap, "not a cmemprof trace (bad magic)");
        fclose(f);
        return -2;
    }
    if (this->hdr.version != 1u || this->hdr.header_size != CM_HDR_SIZE ||
        this->hdr.record_size != CM_EV_SIZE) {
        snprintf(errbuf, errcap, "unsupported trace version %u or record size %llu",
                 this->hdr.version, (unsigned long long)this->hdr.record_size);
        fclose(f);
        return -2;
    }
    this->have_header = 1;
    start_ns = this->hdr.start_ns;
    nevents = (uint64_t)(fsize - (long)CM_HDR_SIZE) / CM_EV_SIZE;
    this->events_total = nevents;
    stride = nevents / 400u;
    if (stride < 1u)
        stride = 1u;
    this->sample_push(0, 0, 0);

    for (i = 0; i < nevents; i++) {
        CmEv ev;
        uint64_t t_rel = 0;
        if (fread(&ev, 1, sizeof(CmEv), f) != sizeof(CmEv))
            break;
        this->events_total = i + 1u;
        t_rel = ev.time_ns >= start_ns ? ev.time_ns - start_ns : 0;
        last_time = t_rel;
        if (ev.kind == CM_EV_ALLOC || ev.kind == CM_EV_CALLOC) {
            this->replay_alloc(&live, t_rel, ev.ptr, ev.size, ev.gen, ev.frames, ev.capped_depth());
        } else if (ev.kind == CM_EV_REALLOC) {
            this->replay_free(&live, ev.ptr);
            this->replay_alloc(&live, t_rel, ev.new_ptr, ev.size, ev.gen, ev.frames, ev.capped_depth());
        } else if (ev.kind == CM_EV_FREE) {
            this->replay_free(&live, ev.ptr);
        } else if (ev.kind == CM_EV_UNKNOWN_FREE) {
            this->unknown_frees++;
        } else if (ev.kind == CM_EV_VIOLATION) {
            (void)this->add_viol(&ev);
        } else if (ev.kind == CM_EV_LEAK) {
            (void)this->add_leak(ev.ptr, ev.size, ev.gen);
        } else if (ev.kind == CM_EV_EXIT) {
            this->has_exit = 1;
            this->exit_live_bytes = ev.ptr;
            this->exit_live_blocks = ev.size;
            this->exit_alloc_bytes = ev.new_ptr;
            this->exit_total_allocs = ev.gen;
            this->exit_total_frees = ev.seq;
            this->quar_evicted = ev.frames[2];
            this->quar_limit = ev.frames[3];
        }
        if ((i % stride) == 0 || i + 1u == nevents)
            this->sample_push(t_rel, this->live_bytes, this->live_blocks);
    }
    this->duration_ns = last_time;
    this->end_time_ns = last_time;

    /* pass 2: fetch allocation stacks for leaks and violations by generation */
    for (i = 0; i < this->leaks.leak_size(); i++) {
        CmLeak l = this->leaks.leak_get(i);
        (void)genmap.gen_intern(l.gen);
    }
    for (i = 0; i < this->viols.viol_size(); i++) {
        CmViol v = this->viols.viol_get(i);
        if (v.gen > 0 && v.subtype != CM_V_INVALID_FREE)
            (void)genmap.gen_intern(v.gen);
    }
    if (genmap.items.gen_size() > 0) {
        if (fseek(f, (long)CM_HDR_SIZE, SEEK_SET) != 0) {
            /* non-seekable file: leave stacks empty */
        } else {
            for (i = 0; i < nevents; i++) {
                CmEv ev;
                if (fread(&ev, 1, sizeof(CmEv), f) != sizeof(CmEv))
                    break;
                if ((ev.kind == CM_EV_ALLOC || ev.kind == CM_EV_CALLOC || ev.kind == CM_EV_REALLOC) &&
                    ev.gen != 0) {
                    int64_t g = genmap.gen_find(ev.gen);
                    if (g >= 0) {
                        CmGenFrames gf = genmap.items.gen_get((size_t)g);
                        if (gf.used == 0) {
                            uint32_t d = ev.depth > CM_FRAMES ? CM_FRAMES : ev.depth;
                            gf.depth = d;
                            memcpy(gf.frames, ev.frames, (size_t)d * sizeof(uint64_t));
                            gf.used = 1;
                            genmap.items.gen_set((size_t)g, gf);
                        }
                    }
                }
            }
        }
        for (i = 0; i < this->leaks.leak_size(); i++) {
            CmLeak l = this->leaks.leak_get(i);
            int64_t g = genmap.gen_find(l.gen);
            if (g >= 0) {
                CmGenFrames gf = genmap.items.gen_get((size_t)g);
                if (gf.used) {
                    l.depth = gf.depth;
                    memcpy(l.frames, gf.frames, (size_t)l.depth * sizeof(uint64_t));
                    this->leaks.leak_set(i, l);
                }
            }
        }
        for (i = 0; i < this->viols.viol_size(); i++) {
            CmViol v = this->viols.viol_get(i);
            int64_t g = genmap.gen_find(v.gen);
            if (g >= 0) {
                CmGenFrames gf = genmap.items.gen_get((size_t)g);
                if (gf.used) {
                    v.alloc_depth = gf.depth;
                    memcpy(v.alloc_frames, gf.frames, (size_t)v.alloc_depth * sizeof(uint64_t));
                    this->viols.viol_set(i, v);
                }
            }
        }
    }

    /* classify leaks as internal (any frame inside the main executable) or external */
    {
        uint64_t lo = this->hdr.image_base;
        uint64_t hi = this->hdr.image_size > 0 ? lo + this->hdr.image_size : 0;
        size_t li = 0;
        for (li = 0; li < this->leaks.leak_size(); li++) {
            CmLeak l = this->leaks.leak_get(li);
            uint32_t fi = 0;
            int internal = 0;
            if (hi == 0 || l.depth == 0) {
                internal = 1;
            } else {
                for (fi = 0; fi < l.depth; fi++) {
                    if (l.frames[fi] >= lo && l.frames[fi] < hi) {
                        internal = 1;
                        break;
                    }
                }
            }
            l.external = internal ? 0 : 1;
            if (l.external) {
                this->leaks_external_blocks++;
                this->leaks_external_bytes += l.size;
            }
            this->leaks.leak_set(li, l);
        }
    }

    ret = 0;
    (void)this->resolve_symbols(opts);
    live.live_clear();
    genmap.gen_clear();
    if (f)
        fclose(f);
    return ret;
}

int CmReport::emit_report(const CmOpts *opts, const char *trace_path, char *errbuf, size_t errcap) {
    FILE *out = stdout;
    if (opts->out_path[0] != 0) {
        out = fopen(opts->out_path, "w");
        if (!out) {
            snprintf(errbuf, errcap, "cannot write '%s': %s", opts->out_path, strerror(errno));
            return -1;
        }
    }
    if (opts->format_json)
        this->print_json(out, opts, trace_path);
    else
        this->print_text(out, opts, trace_path);
    if (opts->svg_path[0] != 0) {
        if (this->write_svg(opts->svg_path, opts) != 0) {
            snprintf(errbuf, errcap, "cannot write SVG '%s': %s", opts->svg_path, strerror(errno));
            if (out != stdout)
                fclose(out);
            return -1;
        }
        if (out == stdout)
            fprintf(stderr, "cmemprof: wrote SVG timeline to %s\n", opts->svg_path);
    }
    if (out != stdout)
        fclose(out);
    return 0;
}

int CmReport::failed_gate(const CmOpts *opts) {
    size_t i = 0;
    if (!opts->fail_on_leak)
        return 0;
    if (this->viols.viol_size() > 0)
        return 1;
    for (i = 0; i < this->leaks.leak_size(); i++) {
        CmLeak l = this->leaks.leak_get(i);
        if (this->leak_matches(&l, opts))
            return 1;
    }
    return 0;
}

/* ---------- filters and helpers ---------- */

int CmReport::stack_matches(const uint64_t *frames, uint32_t depth, const char *needle) {
    uint32_t i = 0;
    uint32_t n = depth > CM_FRAMES ? CM_FRAMES : depth;
    if (needle[0] == 0)
        return 1;
    for (i = 0; i < n; i++) {
        const char *t = this->sym_text(frames[i]);
        if (strstr(t, needle) != NULL)
            return 1;
    }
    return 0;
}

int CmReport::leak_matches(const CmLeak *l, const CmOpts *opts) {
    if (l->external && !opts->include_external)
        return 0;
    if (opts->has_min_size && l->size < opts->min_size)
        return 0;
    if (opts->has_max_size && l->size > opts->max_size)
        return 0;
    return this->stack_matches(l->frames, l->depth, opts->filter_fn);
}

int CmReport::stack_in_main(const uint64_t *frames, uint32_t depth) {
    uint64_t lo = this->hdr.image_base;
    uint64_t hi = this->hdr.image_size > 0 ? lo + this->hdr.image_size : 0;
    uint32_t i = 0;
    if (hi == 0 || depth == 0)
        return 1;
    for (i = 0; i < depth && i < CM_FRAMES; i++) {
        if (frames[i] >= lo && frames[i] < hi)
            return 1;
    }
    return 0;
}

int CmReport::site_matches(const CmSite *s, const CmOpts *opts) {
    if (!opts->include_external && !this->stack_in_main(s->frames, s->depth))
        return 0;
    return this->stack_matches(s->frames, s->depth, opts->filter_fn);
}

static const char *cm_viol_kind(uint64_t subtype) {
    switch (subtype) {
    case CM_V_DOUBLE_FREE: return "double-free";
    case CM_V_INVALID_FREE: return "invalid-free";
    case CM_V_REALLOC_FREED: return "realloc-after-free";
    case CM_V_UAF_WRITE: return "use-after-free";
    default: return "unknown";
    }
}

static void cm_fmt_commas(uint64_t v, char *out, size_t cap) {
    char tmp[32];
    size_t n = 0;
    size_t o = 0;
    if (cap == 0)
        return;
    snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);
    n = strlen(tmp);
    while (n > 0 && o + 2 < cap) {
        tmp[n - 1] = tmp[n - 1];
        out[o++] = tmp[0];
        memmove(tmp, tmp + 1, n);
        n--;
        if (n > 0 && n % 3 == 0 && o + 2 < cap)
            out[o++] = ',';
    }
    out[o] = 0;
}

static const char *cm_plural(uint64_t n, const char *sing, const char *plur) {
    return n == 1 ? sing : plur;
}

static void cm_fmt_ms(uint64_t ns, char *out, size_t cap) {
    double ms = (double)ns / 1000000.0;
    if (ms < 1.0)
        snprintf(out, cap, "%.3f ms", ms);
    else if (ms < 1000.0)
        snprintf(out, cap, "%.2f ms", ms);
    else
        snprintf(out, cap, "%.2f s", ms / 1000.0);
}

static void cm_json_escape(FILE *out, const char *s) {
    size_t i = 0;
    fputc('"', out);
    for (i = 0; s && s[i] != 0; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': fputs("\\\"", out); break;
        case '\\': fputs("\\\\", out); break;
        case '\n': fputs("\\n", out); break;
        case '\r': fputs("\\r", out); break;
        case '\t': fputs("\\t", out); break;
        default:
            if (c < 0x20)
                fprintf(out, "\\u%04x", (unsigned)c);
            else
                fputc((int)c, out);
        }
    }
    fputc('"', out);
}

/* ---------- text report ---------- */

void CmReport::print_stack(FILE *out, const uint64_t *frames, uint32_t depth,
                           const char *indent, int max_frames) {
    uint32_t i = 0;
    uint32_t n = depth > CM_FRAMES ? CM_FRAMES : depth;
    if (max_frames > 0 && (uint32_t)max_frames < n)
        n = (uint32_t)max_frames;
    for (i = 0; i < n; i++)
        fprintf(out, "%s#%u  %s\n", indent, i, this->sym_text(frames[i]));
}

void CmReport::print_text(FILE *out, const CmOpts *opts, const char *trace_path) {
    CmSiteList *site_list = &this->sites.items;
    CmReport *rep = this;
    char b1[32];
    char b2[32];
    char b3[32];
    char ms[32];
    size_t i = 0;
    size_t shown_leaks = 0;
    uint64_t shown_bytes = 0;
    size_t shown_sites = 0;

    fprintf(out, "cmemprof %s — memory report\n", "1.0.0");
    if (rep->hdr.program[0] != 0)
        fprintf(out, "program    %s\n", opts->program_override[0] ? opts->program_override : rep->hdr.program);
    cm_fmt_ms(rep->duration_ns, ms, sizeof(ms));
    if (trace_path != NULL)
        fprintf(out, "trace      %s (%llu events, %s)\n", trace_path,
                (unsigned long long)rep->events_total, ms);
    else
        fprintf(out, "events     %llu in %s\n", (unsigned long long)rep->events_total, ms);

    fprintf(out, "heap\n");
    cm_fmt_commas(rep->total_allocs, b1, sizeof(b1));
    cm_fmt_commas(rep->total_alloc_bytes, b2, sizeof(b2));
    fprintf(out, "  allocations    %s (%s B)\n", b1, b2);
    cm_fmt_commas(rep->total_frees, b1, sizeof(b1));
    cm_fmt_commas(rep->total_freed_bytes, b2, sizeof(b2));
    fprintf(out, "  frees          %s (%s B)\n", b1, b2);
    cm_fmt_commas(rep->live_blocks, b1, sizeof(b1));
    cm_fmt_commas(rep->live_bytes, b2, sizeof(b2));
    fprintf(out, "  live at end    %s blocks, %s B\n", b1, b2);
    cm_fmt_commas(rep->peak_blocks, b1, sizeof(b1));
    cm_fmt_commas(rep->peak_bytes, b2, sizeof(b2));
    cm_fmt_ms(rep->peak_time_ns, ms, sizeof(ms));
    fprintf(out, "  peak           %s blocks, %s B at %s\n", b1, b2, ms);
    if (rep->quar_limit > 0) {
        cm_fmt_commas(rep->quar_limit, b1, sizeof(b1));
        cm_fmt_commas(rep->quar_evicted, b2, sizeof(b2));
        fprintf(out, "  quarantine     %s slots, %s evicted\n", b1, b2);
    } else {
        fprintf(out, "  quarantine     disabled\n");
    }
    if (rep->unknown_frees > 0)
        fprintf(out, "  untracked frees %llu\n", (unsigned long long)rep->unknown_frees);

    /* leaks */
    for (i = 0; i < rep->leaks.leak_size(); i++) {
        CmLeak l = rep->leaks.leak_get(i);
        l.visible = rep->leak_matches(&l, opts);
        rep->leaks.leak_set(i, l);
        if (l.visible) {
            shown_leaks++;
            shown_bytes += l.size;
        }
    }
    cm_fmt_commas(shown_leaks, b1, sizeof(b1));
    cm_fmt_commas(shown_bytes, b2, sizeof(b2));
    if (!rep->has_exit)
        fprintf(out, "leaks      unknown (the program did not reach a normal exit)\n");
    else
        fprintf(out, "leaks      %s %s, %s B\n", b1, cm_plural(shown_leaks, "block", "blocks"), b2);
    {
        size_t idx = 0;
        size_t printed = 0;
        for (i = 0; i < rep->leaks.leak_size(); i++) {
            CmLeak l = rep->leaks.leak_get(i);
            if (!l.visible)
                continue;
            printed++;
            fprintf(out, "  #%zu  %llu B  gen #%llu  ptr 0x%llx\n", printed,
                    (unsigned long long)l.size, (unsigned long long)l.gen,
                    (unsigned long long)l.ptr);
            rep->print_stack(out, l.frames, l.depth, "      ", 8);
            if (printed >= 50 && opts->top_n > 0 && printed >= (size_t)opts->top_n * 5u) {
                break;
            }
            idx = idx;
        }
        if (printed == 0 && shown_leaks == 0)
            fprintf(out, "  (none)\n");
    }
    if (rep->leaks_external_blocks > 0 && !opts->include_external) {
        cm_fmt_commas(rep->leaks_external_blocks, b1, sizeof(b1));
        cm_fmt_commas(rep->leaks_external_bytes, b2, sizeof(b2));
        fprintf(out, "  note: %s external allocations (%s B, stack outside the main executable) hidden; use --include-external\n",
                b1, b2);
    }

    /* violations */
    cm_fmt_commas(rep->viols.viol_size(), b1, sizeof(b1));
    fprintf(out, "violations %s\n", b1);
    if (rep->viols.viol_size() == 0) {
        fprintf(out, "  (none)\n");
    }
    for (i = 0; i < rep->viols.viol_size(); i++) {
        CmViol v = rep->viols.viol_get(i);
        cm_fmt_ms(v.time_ns >= rep->hdr.start_ns ? v.time_ns - rep->hdr.start_ns : 0, ms, sizeof(ms));
        fprintf(out, "  #%zu  %s", i + 1u, cm_viol_kind(v.subtype));
        if (v.subtype == CM_V_UAF_WRITE)
            fprintf(out, " (write after free)");
        fprintf(out, "  %llu B  gen #%llu  ptr 0x%llx  at %s\n",
                (unsigned long long)v.size, (unsigned long long)v.gen,
                (unsigned long long)v.ptr, ms);
        if (v.subtype == CM_V_UAF_WRITE && v.bad_bytes > 0)
            fprintf(out, "      %llu byte(s) of the freed block were overwritten\n",
                    (unsigned long long)v.bad_bytes);
        if (v.alloc_depth > 0) {
            fprintf(out, "      allocated by:\n");
            rep->print_stack(out, v.alloc_frames, v.alloc_depth, "        ", 6);
        }
        if (v.depth > 0) {
            fprintf(out, "      detected at:\n");
            rep->print_stack(out, v.frames, v.depth, "        ", 6);
        }
    }

    if (!opts->leaks_only) {
        /* top allocation sites, sorted by total bytes descending */
        size_t nsites = site_list->site_size();
        map<size_t, int32_t, arena> order;
        size_t j = 0;
        fprintf(out, "top allocation sites (by total bytes)\n");
        {
            size_t k = 0;
            size_t limit = 0;
            for (j = 0; j < nsites; j++) {
                CmSite st = site_list->site_get(j);
                if (rep->site_matches(&st, opts))
                    order.set(order.size(), (int32_t)j);
                k = order.size();
            }
            limit = (opts->top_n > 0 && k > (size_t)opts->top_n) ? (size_t)opts->top_n : k;
            for (j = 0; j < limit; j++) {
                size_t best = j;
                size_t x = 0;
                for (x = j + 1u; x < k; x++) {
                    CmSite sc = site_list->site_get((size_t)order.get(x));
                    CmSite sb = site_list->site_get((size_t)order.get(best));
                    if (sc.total_bytes > sb.total_bytes)
                        best = x;
                }
                {
                    int32_t tmp = order.get(j);
                    order.set(j, order.get(best));
                    order.set(best, tmp);
                }
                {
                    CmSite st = site_list->site_get((size_t)order.get(j));
                    char sb[32];
                    char sc[32];
                    const char *top = st.depth > 0 ? rep->sym_text(st.frames[0]) : "(no stack)";
                    cm_fmt_commas(st.total_bytes, sb, sizeof(sb));
                    cm_fmt_commas(st.total_blocks, sc, sizeof(sc));
                    fprintf(out, "  %s B  %s blocks  %s\n", sb, sc, top);
                    shown_sites++;
                }
            }
            if (shown_sites == 0)
                fprintf(out, "  (none)\n");
        }

        /* text sparkline over sampled live bytes */
        if (rep->samples.sample_size() >= 2) {
            const char *ramp = "_.:-=+*#%@";
            char line[CM_TIMELINE_MAX + 1];
            size_t nsamples = rep->samples.sample_size();
            size_t cols = nsamples;
            size_t c = 0;
            uint64_t maxb = 1;
            for (c = 0; c < nsamples; c++) {
                CmSample s = rep->samples.sample_get(c);
                if (s.live_bytes > maxb)
                    maxb = s.live_bytes;
            }
            if (cols > 96)
                cols = 96;
            for (c = 0; c < cols; c++) {
                size_t sidx = (c * (nsamples - 1u)) / (cols > 1 ? cols - 1u : 1u);
                CmSample s = rep->samples.sample_get(sidx);
                uint64_t v = s.live_bytes;
                size_t ri = (size_t)((v * 9u) / maxb);
                if (ri > 9u)
                    ri = 9u;
                line[c] = ramp[ri];
            }
            line[cols] = 0;
            fprintf(out, "timeline (live bytes, %llu samples)\n  %s\n",
                    (unsigned long long)nsamples, line);
        }
        if (rep->has_exit) {
            cm_fmt_commas(rep->exit_alloc_bytes, b1, sizeof(b1));
            cm_fmt_commas(rep->exit_total_allocs, b2, sizeof(b2));
            cm_fmt_commas(rep->exit_total_frees, b3, sizeof(b3));
            fprintf(out, "interposer exit summary: %s allocations (%s B), %s frees\n", b2, b1, b3);
        }
    }
}

/* ---------- JSON report ---------- */

void CmReport::print_json(FILE *out, const CmOpts *opts, const char *trace_path) {
    CmSiteList *site_list = &this->sites.items;
    CmReport *rep = this;
    size_t i = 0;
    int first = 1;
    size_t shown_leaks = 0;
    uint64_t shown_bytes = 0;
    const char *program = opts->program_override[0] ? opts->program_override : rep->hdr.program;

    fprintf(out, "{\n");
    fprintf(out, "  \"tool\": \"cmemprof\",\n  \"version\": \"1.0.0\",\n");
    fprintf(out, "  \"trace\": "); cm_json_escape(out, trace_path ? trace_path : ""); fprintf(out, ",\n");
    fprintf(out, "  \"program\": "); cm_json_escape(out, program); fprintf(out, ",\n");
    fprintf(out, "  \"events\": %llu,\n", (unsigned long long)rep->events_total);
    fprintf(out, "  \"duration_ms\": %.6f,\n", (double)rep->duration_ns / 1000000.0);
    fprintf(out, "  \"exited\": %s,\n", rep->has_exit ? "true" : "false");
    fprintf(out, "  \"summary\": {\n");
    fprintf(out, "    \"allocations\": %llu,\n", (unsigned long long)rep->total_allocs);
    fprintf(out, "    \"frees\": %llu,\n", (unsigned long long)rep->total_frees);
    fprintf(out, "    \"alloc_bytes\": %llu,\n", (unsigned long long)rep->total_alloc_bytes);
    fprintf(out, "    \"freed_bytes\": %llu,\n", (unsigned long long)rep->total_freed_bytes);
    fprintf(out, "    \"live_blocks\": %llu,\n", (unsigned long long)rep->live_blocks);
    fprintf(out, "    \"live_bytes\": %llu,\n", (unsigned long long)rep->live_bytes);
    fprintf(out, "    \"peak_blocks\": %llu,\n", (unsigned long long)rep->peak_blocks);
    fprintf(out, "    \"peak_bytes\": %llu,\n", (unsigned long long)rep->peak_bytes);
    fprintf(out, "    \"peak_ms\": %.6f,\n", (double)rep->peak_time_ns / 1000000.0);
    fprintf(out, "    \"unknown_frees\": %llu,\n", (unsigned long long)rep->unknown_frees);
    fprintf(out, "    \"quarantine_limit\": %llu,\n", (unsigned long long)rep->quar_limit);
    fprintf(out, "    \"quarantine_evicted\": %llu\n", (unsigned long long)rep->quar_evicted);
    fprintf(out, "  },\n");

    fprintf(out, "  \"leaks\": [");
    for (i = 0; i < rep->leaks.leak_size(); i++) {
        CmLeak l = rep->leaks.leak_get(i);
        uint32_t fi = 0;
        l.visible = rep->leak_matches(&l, opts);
        rep->leaks.leak_set(i, l);
        if (!l.visible)
            continue;
        shown_leaks++;
        shown_bytes += l.size;
        fprintf(out, "%s\n    {\"ptr\": \"0x%llx\", \"size\": %llu, \"gen\": %llu, \"stack\": [",
                first ? "" : ",", (unsigned long long)l.ptr, (unsigned long long)l.size,
                (unsigned long long)l.gen);
        first = 0;
        for (fi = 0; fi < l.depth && fi < CM_FRAMES; fi++) {
            if (fi > 0)
                fprintf(out, ", ");
            cm_json_escape(out, rep->sym_text(l.frames[fi]));
        }
        fprintf(out, "]}");
    }
    fprintf(out, "%s],\n", shown_leaks > 0 ? "\n  " : "");

    fprintf(out, "  \"violations\": [");
    for (i = 0; i < rep->viols.viol_size(); i++) {
        CmViol v = rep->viols.viol_get(i);
        uint32_t fi = 0;
        fprintf(out, "%s\n    {\"kind\": \"%s\", \"ptr\": \"0x%llx\", \"size\": %llu, \"gen\": %llu, \"bad_bytes\": %llu, \"stack\": [",
                i == 0 ? "" : ",", cm_viol_kind(v.subtype), (unsigned long long)v.ptr,
                (unsigned long long)v.size, (unsigned long long)v.gen,
                (unsigned long long)v.bad_bytes);
        for (fi = 0; fi < v.depth && fi < CM_FRAMES; fi++) {
            if (fi > 0)
                fprintf(out, ", ");
            cm_json_escape(out, rep->sym_text(v.frames[fi]));
        }
        fprintf(out, "], \"alloc_stack\": [");
        for (fi = 0; fi < v.alloc_depth && fi < CM_FRAMES; fi++) {
            if (fi > 0)
                fprintf(out, ", ");
            cm_json_escape(out, rep->sym_text(v.alloc_frames[fi]));
        }
        fprintf(out, "]}");
    }
    fprintf(out, "%s],\n", rep->viols.viol_size() > 0 ? "\n  " : "");

    fprintf(out, "  \"top_sites\": [");
    if (!opts->leaks_only) {
        size_t nsites = site_list->site_size();
        map<size_t, int32_t, arena> order;
        {
            size_t k = 0;
            size_t j = 0;
            size_t limit = 0;
            for (j = 0; j < nsites; j++) {
                CmSite st = site_list->site_get(j);
                if (rep->site_matches(&st, opts))
                    order.set(order.size(), (int32_t)j);
                k = order.size();
            }
            limit = (opts->top_n > 0 && k > (size_t)opts->top_n) ? (size_t)opts->top_n : k;
            for (j = 0; j < limit; j++) {
                size_t best = j;
                size_t x = 0;
                uint32_t fi = 0;
                for (x = j + 1u; x < k; x++) {
                    CmSite sx = site_list->site_get((size_t)order.get(x));
                    CmSite sb = site_list->site_get((size_t)order.get(best));
                    if (sx.total_bytes > sb.total_bytes)
                        best = x;
                }
                {
                    int32_t tmp = order.get(j);
                    order.set(j, order.get(best));
                    order.set(best, tmp);
                }
                {
                    CmSite st = site_list->site_get((size_t)order.get(j));
                    fprintf(out, "%s\n    {\"function\": ", j == 0 ? "" : ",");
                    cm_json_escape(out, st.depth > 0 ? rep->sym_text(st.frames[0]) : "(no stack)");
                    fprintf(out, ", \"bytes\": %llu, \"blocks\": %llu, \"alloc_bytes\": %llu, \"alloc_blocks\": %llu, \"stack\": [",
                            (unsigned long long)st.live_bytes, (unsigned long long)st.live_blocks,
                            (unsigned long long)st.total_bytes, (unsigned long long)st.total_blocks);
                    for (fi = 0; fi < st.depth && fi < CM_FRAMES; fi++) {
                        if (fi > 0)
                            fprintf(out, ", ");
                        cm_json_escape(out, rep->sym_text(st.frames[fi]));
                    }
                    fprintf(out, "]}");
                }
            }
            if (limit > 0)
                fprintf(out, "\n  ");
        }
    }
    fprintf(out, "],\n");

    fprintf(out, "  \"timeline\": [");
    for (i = 0; i < rep->samples.sample_size(); i++) {
        CmSample s = rep->samples.sample_get(i);
        fprintf(out, "%s\n    {\"t_ms\": %.6f, \"live_bytes\": %llu, \"live_blocks\": %llu}",
                i == 0 ? "" : ",", (double)s.t_ns / 1000000.0,
                (unsigned long long)s.live_bytes,
                (unsigned long long)s.live_blocks);
    }
    fprintf(out, "%s],\n", rep->samples.sample_size() > 0 ? "\n  " : "");

    fprintf(out, "  \"excluded_external\": {\"blocks\": %llu, \"bytes\": %llu},\n",
            (unsigned long long)rep->leaks_external_blocks,
            (unsigned long long)rep->leaks_external_bytes);
    fprintf(out, "  \"shown_leaks\": {\"blocks\": %llu, \"bytes\": %llu},\n",
            (unsigned long long)shown_leaks, (unsigned long long)shown_bytes);
    fprintf(out, "  \"filters\": {\"leaks_only\": %s, \"include_external\": %s, \"min_size\": ",
            opts->leaks_only ? "true" : "false", opts->include_external ? "true" : "false");
    if (opts->has_min_size)
        fprintf(out, "%llu", (unsigned long long)opts->min_size);
    else
        fprintf(out, "null");
    fprintf(out, ", \"max_size\": ");
    if (opts->has_max_size)
        fprintf(out, "%llu", (unsigned long long)opts->max_size);
    else
        fprintf(out, "null");
    fprintf(out, ", \"filter_fn\": ");
    if (opts->filter_fn[0] != 0)
        cm_json_escape(out, opts->filter_fn);
    else
        fprintf(out, "null");
    fprintf(out, "}\n}\n");
}

/* ---------- SVG timeline ---------- */

static void cm_xml_escape(FILE *out, const char *s) {
    size_t i = 0;
    for (i = 0; s && s[i]; i++) {
        switch (s[i]) {
        case '&': fputs("&amp;", out); break;
        case '<': fputs("&lt;", out); break;
        case '>': fputs("&gt;", out); break;
        case '"': fputs("&quot;", out); break;
        default: fputc(s[i], out); break;
        }
    }
}

int CmReport::write_svg(const char *path, const CmOpts *opts) {
    FILE *f = fopen(path, "w");
    const double W = 860.0;
    const double H = 320.0;
    const double L = 78.0;
    const double R = 838.0;
    const double T = 54.0;
    const double B = 262.0;
    double maxb = 1.0;
    double dur_ms = (double)this->duration_ns / 1000000.0;
    size_t i = 0;
    const char *program = opts->program_override[0] ? opts->program_override : this->hdr.program;
    if (!f)
        return -1;
    if (dur_ms <= 0.0)
        dur_ms = 1.0;
    for (i = 0; i < this->samples.sample_size(); i++) {
        CmSample s = this->samples.sample_get(i);
        if ((double)s.live_bytes > maxb)
            maxb = (double)s.live_bytes;
    }
    if ((double)this->peak_bytes > maxb)
        maxb = (double)this->peak_bytes;
    maxb *= 1.15;
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\" font-family=\"-apple-system, Helvetica, Arial, sans-serif\">\n",
            (int)W, (int)H, (int)W, (int)H);
    fprintf(f, "<rect width=\"%d\" height=\"%d\" rx=\"10\" fill=\"#14161a\"/>\n", (int)W, (int)H);
    fprintf(f, "<text x=\"24\" y=\"30\" fill=\"#d8dee9\" font-size=\"16\" font-weight=\"600\">cmemprof heap timeline</text>\n");
    fprintf(f, "<text x=\"24\" y=\"46\" fill=\"#7b8494\" font-size=\"11\">");
    cm_xml_escape(f, program[0] ? program : "(no program)");
    fprintf(f, " — events: %llu, duration: %.3f ms, peak: %llu B</text>\n",
            (unsigned long long)this->events_total, dur_ms, (unsigned long long)this->peak_bytes);
    /* grid */
    {
        int g = 0;
        for (g = 0; g <= 4; g++) {
            double y = B - (B - T) * (double)g / 4.0;
            double val = maxb * (double)g / 4.0;
            fprintf(f, "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#2b303a\" stroke-width=\"1\"/>\n",
                    L, y, R, y);
            fprintf(f, "<text x=\"%.1f\" y=\"%.1f\" fill=\"#7b8494\" font-size=\"10\" text-anchor=\"end\">%s</text>\n",
                    L - 8.0, y + 3.0, "");
            /* label with bytes */
            fprintf(f, "<text x=\"%.1f\" y=\"%.1f\" fill=\"#9aa3b2\" font-size=\"10\" text-anchor=\"end\">%llu B</text>\n",
                    L - 8.0, y + 3.0, (unsigned long long)val);
        }
    }
    /* area + line */
    if (this->samples.sample_size() > 0) {
        char path[16384];
        size_t used = 0;
        char area[16384];
        size_t aused = 0;
        size_t nsamples = this->samples.sample_size();
        for (i = 0; i < nsamples && used + 60 < sizeof(path); i++) {
            CmSample s = this->samples.sample_get(i);
            double t_ms = (double)s.t_ns / 1000000.0;
            double x = L + (R - L) * (t_ms / dur_ms);
            double y = B - (B - T) * ((double)s.live_bytes / maxb);
            if (x > R)
                x = R;
            if (x < L)
                x = L;
            used += (size_t)snprintf(path + used, sizeof(path) - used, "%s%.1f,%.1f",
                                     i == 0 ? "" : " ", x, y);
            aused += (size_t)snprintf(area + aused, sizeof(area) - aused, "%s%.1f,%.1f",
                                      i == 0 ? "" : " ", x, y);
        }
        path[used] = 0;
        area[aused] = 0;
        fprintf(f, "<polygon points=\"%.1f,%.1f %s %.1f,%.1f\" fill=\"#5e9bff\" fill-opacity=\"0.18\"/>\n",
                L, B, area, R, B);
        fprintf(f, "<polyline points=\"%s\" fill=\"none\" stroke=\"#5e9bff\" stroke-width=\"2\"/>\n", path);
    }
    /* peak marker */
    if (this->peak_bytes > 0) {
        double t_ms = (double)this->peak_time_ns / 1000000.0;
        double x = L + (R - L) * (t_ms / dur_ms);
        double y = B - (B - T) * ((double)this->peak_bytes / maxb);
        if (x < L)
            x = L;
        if (x > R)
            x = R;
        fprintf(f, "<circle cx=\"%.1f\" cy=\"%.1f\" r=\"4\" fill=\"#ffd166\"/>\n", x, y);
        fprintf(f, "<text x=\"%.1f\" y=\"%.1f\" fill=\"#ffd166\" font-size=\"11\" text-anchor=\"%s\">peak %llu B</text>\n",
                x + (x > R - 90 ? -8 : 8), y - 6.0, x > R - 90 ? "end" : "start",
                (unsigned long long)this->peak_bytes);
    }
    /* violation ticks */
    for (i = 0; i < this->viols.viol_size(); i++) {
        CmViol v = this->viols.viol_get(i);
        double t_ms = (double)(v.time_ns >= this->hdr.start_ns ?
                               v.time_ns - this->hdr.start_ns : 0) / 1000000.0;
        double x = L + (R - L) * (t_ms / dur_ms);
        if (x < L)
            x = L;
        if (x > R)
            x = R;
        fprintf(f, "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#ff6b7a\" stroke-width=\"1.5\" stroke-dasharray=\"3,3\"/>\n",
                x, T, x, B);
        fprintf(f, "<circle cx=\"%.1f\" cy=\"%.1f\" r=\"3.5\" fill=\"#ff6b7a\"/>\n", x, T - 8.0);
    }
    if (this->viols.viol_size() > 0)
        fprintf(f, "<text x=\"%.1f\" y=\"%.1f\" fill=\"#ff6b7a\" font-size=\"11\" text-anchor=\"end\">%zu violation(s)</text>\n",
                R, T - 18.0, this->viols.viol_size());
    /* x axis */
    fprintf(f, "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"#3a4250\" stroke-width=\"1\"/>\n", L, B, R, B);
    fprintf(f, "<text x=\"%.1f\" y=\"%.1f\" fill=\"#9aa3b2\" font-size=\"10\" text-anchor=\"middle\">0 ms</text>\n", L, B + 16.0);
    fprintf(f, "<text x=\"%.1f\" y=\"%.1f\" fill=\"#9aa3b2\" font-size=\"10\" text-anchor=\"middle\">%.2f ms</text>\n", R, B + 16.0, dur_ms);
    fprintf(f, "<text x=\"%.1f\" y=\"%.1f\" fill=\"#9aa3b2\" font-size=\"10\" text-anchor=\"middle\">time</text>\n",
            (L + R) / 2.0, H - 12.0);
    fprintf(f, "<text x=\"16\" y=\"%.1f\" fill=\"#9aa3b2\" font-size=\"10\" transform=\"rotate(-90 16 %.1f)\" text-anchor=\"middle\">live bytes</text>\n",
            (T + B) / 2.0, (T + B) / 2.0);
    fprintf(f, "</svg>\n");
    fclose(f);
    return 0;
}

#endif


#define CMEMPROF_VERSION "1.0.0"

static const char *CM_HELP =
"cmemprof " CMEMPROF_VERSION " - memory profiler and leak checker for C+ programs\n"
"\n"
"Usage:\n"
"  cmemprof run [options] -- <program> [args...]   run under the interposer and report\n"
"  cmemprof report <trace> [options]               analyse an existing trace\n"
"  cmemprof --selftest                             run the built-in self-tests\n"
"  cmemprof --version | --help\n"
"\n"
"Reporting options:\n"
"      --format text|json      output format (default text)\n"
"      --leaks-only            show only the summary, leaks and violations\n"
"      --include-external      include leaks whose stack is outside the main executable\n"
"      --filter-fn PATTERN     only leaks / sites whose stack contains PATTERN\n"
"      --min-size BYTES        only leaks at least BYTES large\n"
"      --max-size BYTES        only leaks at most BYTES large\n"
"      --top N                 number of top allocation sites to show (default 10)\n"
"      --svg FILE              write an SVG heap timeline to FILE\n"
"      --output FILE           write the report to FILE instead of stdout\n"
"      --no-symbols            do not run atos / addr2line on recorded frames\n"
"      --program PATH          binary to symbolize with (default: recorded path)\n"
"      --fail-on-leak          exit 1 when any leak or violation is reported\n"
"\n"
"Run options:\n"
"      --backtrace-depth N     frames per event, 0..16 (default 6; 0 disables stacks)\n"
"      --quarantine N          freed blocks held for double-free / UAF checks\n"
"                              (default 4096; 0 disables quarantine)\n"
"      --trace-out FILE        write the raw trace to FILE\n"
"      --keep-trace            keep the generated trace file after reporting\n"
"\n"
"What is checked:\n"
"  * leaks at exit: every surviving allocation with byte total and stack trace\n"
"  * double free and realloc-after-free: freed blocks stay in a quarantine\n"
"  * use-after-free writes: quarantined blocks are filled with 0xDD and scanned\n"
"    at exit; modified bytes are reported against the original allocation\n"
"  * heap timeline: live bytes / blocks sampled over the run, peak bytes\n"
"  * top allocation sites aggregated by call stack\n"
"\n"
"Environment:\n"
"  CMEMPROF_LIB   path to libcmemprof.dylib / .so when it is not next to the binary\n"
"\n"
"Exit status:\n"
"  0  success\n"
"  1  --fail-on-leak triggered, or the profiled program exited non-zero (run)\n"
"  2  usage, I/O or trace format error\n"
"  128+signal  the profiled program was killed by a signal (run)\n";

static void cm_print_help(FILE *f) {
    fputs(CM_HELP, f);
}



/* ---------- library discovery ---------- */

static int cm_self_dir(char *out, size_t cap) {
    char buf[PATH_MAX];
    char resolved[PATH_MAX];
#ifdef __APPLE__
    uint32_t sz = (uint32_t)sizeof(buf);
    if (_NSGetExecutablePath(buf, &sz) != 0)
        return -1;
#else
    {
        ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (n <= 0)
            return -1;
        buf[n] = 0;
    }
#endif
    if (realpath(buf, resolved) == NULL)
        snprintf(resolved, sizeof(resolved), "%s", buf);
    {
        char *slash = strrchr(resolved, '/');
        if (!slash)
            return -1;
        *slash = 0;
    }
    snprintf(out, cap, "%s", resolved);
    return 0;
}

static int cm_find_lib(char *out, size_t cap) {
    const char *env = getenv("CMEMPROF_LIB");
    char dir[PATH_MAX];
#ifdef __APPLE__
    const char *libname = "libcmemprof.dylib";
#else
    const char *libname = "libcmemprof.so";
#endif
    if (env && env[0] != 0) {
        if (access(env, R_OK) == 0) {
            snprintf(out, cap, "%s", env);
            return 0;
        }
        fprintf(stderr, "cmemprof: CMEMPROF_LIB='%s' is not readable\n", env);
        return -1;
    }
    if (cm_self_dir(dir, sizeof(dir)) == 0) {
        const char *names[4];
        int ni = 0;
        names[0] = libname;
        names[1] = "libcmemprof";
        names[2] = "libcmemprof.dylib";
        names[3] = "libcmemprof.so";
        for (ni = 0; ni < 4; ni++) {
            snprintf(out, cap, "%s/%s", dir, names[ni]);
            if (access(out, R_OK) == 0)
                return 0;
        }
    }
    return -1;
}

/* ---------- run ---------- */

static int cm_cmd_run(int argc, char **argv) {
    CmOpts opts;
    char lib[PATH_MAX];
    char trace_path[PATH_MAX];
    char tmp_trace[PATH_MAX];
    char errbuf[512];
    char argbuf[2048];
#define CM_ARGBUF_SIZE 2048u
    CPLUS_NULLABLE char **prog_argv = NULL;
    int prog_argc = 0;
    int show_help = 0;
    int show_version = 0;
    int i = 0;
    int prog_index = -1;
    int use_tmp = 0;
    int status = 0;
    int child_rc = 0;
    pid_t pid = 0;
    CmReport rep;

    opts.defaults();
    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            prog_index = i + 1;
            break;
        }
        {
            int consumed = opts.parse_option(argc, argv, &i, 1, &show_help, &show_version);
            if (consumed < 0) {
                cm_print_help(stderr);
                return 2;
            }
            if (consumed == 0) {
                prog_index = i;
                break;
            }
        }
        if (show_help) {
            cm_print_help(stdout);
            return 0;
        }
        if (show_version) {
            printf("cmemprof %s\n", CMEMPROF_VERSION);
            return 0;
        }
    }
    if (prog_index < 0 || prog_index >= argc) {
        fprintf(stderr, "cmemprof: run needs a program (use: cmemprof run [options] -- <program> [args...])\n");
        return 2;
    }
    prog_argc = argc - prog_index;
    prog_argv = argv + prog_index;

    if (cm_find_lib(lib, sizeof(lib)) != 0) {
        fprintf(stderr, "cmemprof: cannot find libcmemprof next to the binary; build with apps/cmemprof/build.sh or set CMEMPROF_LIB\n");
        return 2;
    }
    if (opts.trace_out[0] != 0) {
        snprintf(trace_path, sizeof(trace_path), "%s", opts.trace_out);
    } else {
        snprintf(tmp_trace, sizeof(tmp_trace), "/tmp/cmemprof-%ld.trace", (long)getpid());
        snprintf(trace_path, sizeof(trace_path), "%s", tmp_trace);
        use_tmp = 1;
    }
    {
        size_t used = 0;
        size_t k = 0;
        argbuf[0] = 0;
        for (k = 1; k < (size_t)prog_argc && used + 2u < CM_ARGBUF_SIZE; k++) {
            size_t len = strlen(prog_argv[k]);
            if (used > 0 && used + 1u < CM_ARGBUF_SIZE)
                argbuf[used++] = ' ';
            if (used + len + 1u >= CM_ARGBUF_SIZE)
                len = CM_ARGBUF_SIZE - used - 1u;
            memcpy(argbuf + used, prog_argv[k], len);
            used += len;
            argbuf[used] = 0;
        }
    }
    pid = fork();
    if (pid < 0) {
        fprintf(stderr, "cmemprof: fork failed: %s\n", strerror(errno));
        return 2;
    }
    if (pid == 0) {
        char pre[PATH_MAX * 2];
        CPLUS_NULLABLE const char *existing = NULL;
#ifdef __APPLE__
        const char *var = "DYLD_INSERT_LIBRARIES";
#else
        const char *var = "LD_PRELOAD";
#endif
        setenv("CMEMPROF_OUT", trace_path, 1);
        setenv("CMEMPROF_PROG", prog_argv[0], 1);
        setenv("CMEMPROF_ARGS", argbuf, 1);
        if (opts.depth_opt >= 0) {
            char nb[16];
            snprintf(nb, sizeof(nb), "%d", opts.depth_opt);
            setenv("CMEMPROF_DEPTH", nb, 1);
        }
        if (opts.quarantine_opt >= 0) {
            char nb[16];
            snprintf(nb, sizeof(nb), "%d", opts.quarantine_opt);
            setenv("CMEMPROF_QUARANTINE", nb, 1);
        }
        existing = getenv(var);
        if (existing && existing[0] != 0)
            snprintf(pre, sizeof(pre), "%s:%s", lib, existing);
        else
            snprintf(pre, sizeof(pre), "%s", lib);
        setenv(var, pre, 1);
        if (opts.format_json && opts.out_path[0] == 0) {
            /* keep stdout clean for the JSON report; the program's stdout goes to stderr */
            dup2(STDERR_FILENO, STDOUT_FILENO);
        }
        execvp(prog_argv[0], prog_argv);
        fprintf(stderr, "cmemprof: cannot execute '%s': %s\n", prog_argv[0], strerror(errno));
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR)
            break;
    }
    if (WIFEXITED(status))
        child_rc = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        child_rc = 128 + WTERMSIG(status);
    else
        child_rc = 1;

    if (child_rc == 127 && access(trace_path, R_OK) != 0) {
        if (use_tmp && !opts.keep_trace)
            unlink(trace_path);
        return 127;
    }
    {
        int rc = rep.analyze_trace(trace_path, &opts, errbuf, sizeof(errbuf));
        if (rc != 0) {
            fprintf(stderr, "cmemprof: %s\n", errbuf);
            if (use_tmp && !opts.keep_trace)
                unlink(trace_path);
            return 2;
        }
    }
    if (rep.emit_report(&opts, trace_path, errbuf, sizeof(errbuf)) != 0) {
        fprintf(stderr, "cmemprof: %s\n", errbuf);
        rep.clear();
        if (use_tmp && !opts.keep_trace)
            unlink(trace_path);
        return 2;
    }
    if (opts.keep_trace && opts.trace_out[0] == 0)
        fprintf(stderr, "cmemprof: kept trace at %s\n", trace_path);
    {
        int gate = rep.failed_gate(&opts);
        rep.clear();
        if (use_tmp && !opts.keep_trace)
            unlink(trace_path);
        if (gate)
            return 1;
        return child_rc;
    }
}

/* ---------- report ---------- */

static int cm_cmd_report(int argc, char **argv) {
    CmOpts opts;
    CPLUS_NULLABLE const char *trace_path = NULL;
    char errbuf[512];
    int show_help = 0;
    int show_version = 0;
    int i = 0;
    int rc = 0;
    CmReport rep;

    opts.defaults();
    for (i = 0; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != 0) {
            int consumed = opts.parse_option(argc, argv, &i, 0, &show_help, &show_version);
            if (consumed < 0) {
                cm_print_help(stderr);
                return 2;
            }
            if (consumed == 0) {
                fprintf(stderr, "cmemprof: unknown option '%s'\n", argv[i]);
                return 2;
            }
        } else if (trace_path == NULL) {
            trace_path = argv[i];
        } else {
            fprintf(stderr, "cmemprof: unexpected argument '%s'\n", argv[i]);
            return 2;
        }
        if (show_help) {
            cm_print_help(stdout);
            return 0;
        }
        if (show_version) {
            printf("cmemprof %s\n", CMEMPROF_VERSION);
            return 0;
        }
    }
    if (!trace_path) {
        fprintf(stderr, "cmemprof: report needs a trace file\n");
        return 2;
    }
    rc = rep.analyze_trace(trace_path, &opts, errbuf, sizeof(errbuf));
    if (rc != 0) {
        fprintf(stderr, "cmemprof: %s\n", errbuf);
        return 2;
    }
    if (rep.emit_report(&opts, trace_path, errbuf, sizeof(errbuf)) != 0) {
        fprintf(stderr, "cmemprof: %s\n", errbuf);
        rep.clear();
        return 2;
    }
    {
        int gate = rep.failed_gate(&opts);
        rep.clear();
        return gate ? 1 : 0;
    }
}

/* ---------- selftest ---------- */

static int cm_write_event(FILE *f, uint32_t kind, uint32_t depth, uint64_t seq, uint64_t gen,
                          uint64_t ptr, uint64_t size, uint64_t new_ptr, uint64_t time_ns,
                          CPLUS_NULLABLE const uint64_t *frames, uint32_t nframes) {
    CmEv ev;
    uint32_t i = 0;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.depth = depth;
    ev.seq = seq;
    ev.gen = gen;
    ev.ptr = ptr;
    ev.size = size;
    ev.new_ptr = new_ptr;
    ev.time_ns = time_ns;
    if (frames != NULL) {
        for (i = 0; i < nframes && i < CM_FRAMES; i++)
            ev.frames[i] = frames[i];
    }
    {
        size_t got = fwrite(&ev, 1, sizeof(ev), f);
        return got == (size_t)sizeof(ev) ? 0 : -1;
    }
}

static CPLUS_NULLABLE char *cm_read_text_file(const char *path, CPLUS_NULLABLE size_t *out_len) {
    FILE *f = fopen(path, "rb");
    long sz = 0;
    CPLUS_NULLABLE char *buf = NULL;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0)
        sz = 0;
    buf = (char *)malloc((size_t)sz + 1u);
    if (!buf)
        return NULL;
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        buf[0] = 0;
    }
    buf[sz] = 0;
    fclose(f);
    if (out_len != NULL)
        *out_len = (size_t)sz;
    return buf;
}

static int cm_write_bytes_file(const char *path, const void *data, size_t len) {
    FILE *w = fopen(path, "wb");
    size_t got = 0;
    if (!w)
        return -1;
    got = fwrite(data, 1, len, w);
    fclose(w);
    return got == len ? 0 : -1;
}

static int cm_st_check(int cond, const char *name, int *n, int *failed) {
    (*n)++;
    if (cond) {
        printf("ok %d - %s\n", *n, name);
        return 1;
    }
    printf("not ok %d - %s\n", *n, name);
    (*failed)++;
    return 0;
}

static CPLUS_NULLABLE const char *cm_make_synthetic_trace(char *path, size_t cap) {
    FILE *f = NULL;
    CmHdr h;
    uint64_t fa[3];
    uint64_t fb[2];
    uint64_t fc[2];
    uint64_t fd[2];
    uint64_t fe[1];
    uint64_t fext[1];
    uint64_t tbase = 0;
    snprintf(path, cap, "/tmp/cmemprof-selftest-%ld.trace", (long)getpid());
    f = fopen(path, "wb");
    if (!f)
        return NULL;
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, "CMEMPROF", 8);
    h.version = 1;
    h.header_size = CM_HDR_SIZE;
    h.record_size = CM_EV_SIZE;
    h.image_base = 0x100000000ULL;
    h.image_size = 0x100000ULL;
    h.start_ns = 1000000000ULL;
    h.pid = 12345;
    h.pointer_size = 8;
    snprintf(h.program, sizeof(h.program), "%s", "/nonexistent/cmenprof-selftest");
    { size_t gw = fwrite(&h, 1, sizeof(h), f); (void)gw; }

    fa[0] = 0x100000100ULL; fa[1] = 0x100000200ULL; /* leaky_buffer <- main */
    fb[0] = 0x100000200ULL;                         /* main */
    fc[0] = 0x100000300ULL; fc[1] = 0x100000200ULL; /* big_leak <- main */
    fd[0] = 0x100000400ULL; fd[1] = 0x100000200ULL; /* double_free <- main */
    fe[0] = 0x100000100ULL;
    fext[0] = 0x7fff00001234ULL;                    /* an external frame */

    tbase = 1000000000ULL;
    cm_write_event(f, CM_EV_ALLOC, 2, 1, 1, 0x1000, 64, 0, tbase + 100000, fa, 2);
    cm_write_event(f, CM_EV_ALLOC, 1, 2, 2, 0x2000, 32, 0, tbase + 200000, fb, 1);
    cm_write_event(f, CM_EV_FREE, 0, 0, 2, 0x2000, 32, 0, tbase + 300000, fb, 0);
    cm_write_event(f, CM_EV_ALLOC, 2, 3, 3, 0x3000, 128, 0, tbase + 400000, fc, 2);
    cm_write_event(f, CM_EV_ALLOC, 2, 4, 4, 0x4000, 48, 0, tbase + 500000, fd, 2);
    cm_write_event(f, CM_EV_FREE, 0, 0, 4, 0x4000, 48, 0, tbase + 600000, fd, 0);
    cm_write_event(f, CM_EV_VIOLATION, 1, CM_V_DOUBLE_FREE, 4, 0x4000, 48, 0, tbase + 700000, fb, 1);
    cm_write_event(f, CM_EV_ALLOC, 1, 5, 5, 0x5000, 24, 0, tbase + 800000, fe, 1);
    cm_write_event(f, CM_EV_FREE, 0, 0, 5, 0x5000, 24, 0, tbase + 900000, fe, 0);
    cm_write_event(f, CM_EV_VIOLATION, 0, CM_V_UAF_WRITE, 5, 0x5000, 24, 2, tbase + 1000000, fe, 0);
    cm_write_event(f, CM_EV_ALLOC, 1, 6, 6, 0x6000, 16, 0, tbase + 1100000, fext, 1);
    cm_write_event(f, CM_EV_LEAK, 0, 0, 1, 0x1000, 64, 0, tbase + 1200000, fa, 0);
    cm_write_event(f, CM_EV_LEAK, 0, 0, 3, 0x3000, 128, 0, tbase + 1210000, fc, 0);
    cm_write_event(f, CM_EV_LEAK, 0, 0, 6, 0x6000, 16, 0, tbase + 1220000, fext, 0);
    cm_write_event(f, CM_EV_EXIT, 0, 3, 6, 208, 3, 312, tbase + 1300000, NULL, 0);
    fclose(f);
    return path;
}

static int cm_cmd_selftest(void) {
    int n = 0;
    int failed = 0;
    char trace_path[PATH_MAX];
    char out_text[PATH_MAX];
    char out_json[PATH_MAX];
    char out_svg[PATH_MAX];
    char out_leaks[PATH_MAX];
    char out_filt[PATH_MAX];
    char errbuf[512];
    CmOpts opts;
    CmReport rep;
    CPLUS_NULLABLE char *txt = NULL;
    CPLUS_NULLABLE char *js = NULL;
    CPLUS_NULLABLE char *svg = NULL;

    if (cm_make_synthetic_trace(trace_path, sizeof(trace_path)) == NULL) {
        printf("not ok 1 - cannot create synthetic trace\n");
        return 1;
    }
    opts.defaults();
    opts.no_symbols = 1;
    if (rep.analyze_trace(trace_path, &opts, errbuf, sizeof(errbuf)) != 0) {
        printf("not ok 1 - analyze synthetic trace (%s)\n", errbuf);
        unlink(trace_path);
        return 1;
    }
    /* install readable names for the fake addresses */
    {
        CmSymList *sym_list = &rep.syms.items;
        map<size_t, int32_t, arena> *sym_slots = &rep.sym_slots;
        int32_t s0 = rep.syms.sym_intern(sym_slots, 0x100000100ULL);
        int32_t s1 = rep.syms.sym_intern(sym_slots, 0x100000200ULL);
        int32_t s2 = rep.syms.sym_intern(sym_slots, 0x100000300ULL);
        int32_t s3 = rep.syms.sym_intern(sym_slots, 0x100000400ULL);
        if (s0 >= 0) { CmSym sy = sym_list->sym_get((size_t)s0); snprintf(sy.text, sizeof(sy.text), "leaky_buffer  fixtures/leaky.c:4"); sym_list->sym_set((size_t)s0, sy); }
        if (s1 >= 0) { CmSym sy = sym_list->sym_get((size_t)s1); snprintf(sy.text, sizeof(sy.text), "main  fixtures/leaky.c:30"); sym_list->sym_set((size_t)s1, sy); }
        if (s2 >= 0) { CmSym sy = sym_list->sym_get((size_t)s2); snprintf(sy.text, sizeof(sy.text), "big_leak  fixtures/leaky.c:9"); sym_list->sym_set((size_t)s2, sy); }
        if (s3 >= 0) { CmSym sy = sym_list->sym_get((size_t)s3); snprintf(sy.text, sizeof(sy.text), "double_free  fixtures/leaky.c:14"); sym_list->sym_set((size_t)s3, sy); }
    }

    cm_st_check(rep.have_header == 1, "parses the CMEMPROF header", &n, &failed);
    cm_st_check(rep.has_exit == 1, "sees the exit summary record", &n, &failed);
    cm_st_check(rep.total_allocs == 6, "replays 6 allocations", &n, &failed);
    cm_st_check(rep.total_frees == 3, "replays 3 frees (double-free not counted twice)", &n, &failed);
    cm_st_check(rep.total_alloc_bytes == 312, "sums allocated bytes (312)", &n, &failed);
    cm_st_check(rep.total_freed_bytes == 104, "sums freed bytes (104)", &n, &failed);
    cm_st_check(rep.peak_bytes == 240, "finds peak live bytes (240)", &n, &failed);
    cm_st_check(rep.peak_blocks == 3, "finds peak live blocks (3)", &n, &failed);
    cm_st_check(rep.live_bytes == 208 && rep.live_blocks == 3, "tracks live heap at end (208 B / 3)", &n, &failed);
    cm_st_check(rep.leaks.leak_size() == 3, "reads 3 leak records", &n, &failed);
    cm_st_check(rep.leaks_external_blocks == 1 && rep.leaks_external_bytes == 16,
                "classifies the external-stack leak", &n, &failed);
    cm_st_check(rep.viols.viol_size() == 2, "reads 2 violations", &n, &failed);
    cm_st_check(rep.viols.viol_size() >= 1 && rep.viols.viol_get(0).subtype == CM_V_DOUBLE_FREE,
                "identifies the double free", &n, &failed);
    cm_st_check(rep.viols.viol_size() >= 2 && rep.viols.viol_get(1).subtype == CM_V_UAF_WRITE && rep.viols.viol_get(1).bad_bytes == 2,
                "identifies the use-after-free write", &n, &failed);
    cm_st_check(rep.leaks.leak_get(0).depth == 2 && rep.leaks.leak_get(0).frames[0] == 0x100000100ULL,
                "attaches allocation stacks to leaks", &n, &failed);
    cm_st_check(rep.viols.viol_get(0).alloc_depth == 2 && rep.viols.viol_get(0).alloc_frames[0] == 0x100000400ULL,
                "attaches allocation stacks to violations", &n, &failed);
    cm_st_check(rep.samples.sample_size() >= 3, "samples the heap timeline", &n, &failed);
    {
        CmSiteList *site_list = &rep.sites.items;
        cm_st_check(site_list->site_size() >= 4, "aggregates allocation sites", &n, &failed);
    }

    snprintf(out_text, sizeof(out_text), "/tmp/cmemprof-selftest-%ld.txt", (long)getpid());
    snprintf(out_json, sizeof(out_json), "/tmp/cmemprof-selftest-%ld.json", (long)getpid());
    snprintf(out_svg, sizeof(out_svg), "/tmp/cmemprof-selftest-%ld.svg", (long)getpid());
    snprintf(out_leaks, sizeof(out_leaks), "/tmp/cmemprof-selftest-%ld.leaks.txt", (long)getpid());
    snprintf(out_filt, sizeof(out_filt), "/tmp/cmemprof-selftest-%ld.filt.txt", (long)getpid());

    {
        CmOpts o = opts;
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_text);
        rep.emit_report(&o, trace_path, errbuf, sizeof(errbuf));
        txt = cm_read_text_file(out_text, NULL);
        cm_st_check(txt != NULL && strstr(txt, "leaks      2 blocks, 192 B") != NULL,
                    "text report shows 2 internal leaks / 192 B", &n, &failed);
        cm_st_check(txt != NULL && strstr(txt, "double-free") != NULL &&
                    strstr(txt, "use-after-free") != NULL,
                    "text report lists both violation kinds", &n, &failed);
        cm_st_check(txt != NULL && strstr(txt, "top allocation sites") != NULL,
                    "text report includes top allocation sites", &n, &failed);
        cm_st_check(txt != NULL && strstr(txt, "external allocations") != NULL,
                    "text report notes hidden external allocations", &n, &failed);
        free(txt);
    }
    {
        CmOpts o = opts;
        o.format_json = 1;
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_json);
        snprintf(o.svg_path, sizeof(o.svg_path), "%s", out_svg);
        rep.emit_report(&o, trace_path, errbuf, sizeof(errbuf));
        js = cm_read_text_file(out_json, NULL);
        svg = cm_read_text_file(out_svg, NULL);
        cm_st_check(js != NULL && strstr(js, "\"peak_bytes\": 240") != NULL &&
                    strstr(js, "\"live_blocks\": 3") != NULL,
                    "JSON report carries peak and live totals", &n, &failed);
        cm_st_check(js != NULL && strstr(js, "\"kind\": \"double-free\"") != NULL &&
                    strstr(js, "\"kind\": \"use-after-free\"") != NULL,
                    "JSON report carries violation kinds", &n, &failed);
        cm_st_check(js != NULL && strstr(js, "\"excluded_external\": {\"blocks\": 1, \"bytes\": 16}") != NULL,
                    "JSON report carries the external leak summary", &n, &failed);
        cm_st_check(svg != NULL && strstr(svg, "<svg") != NULL && strstr(svg, "peak 240 B") != NULL &&
                    strstr(svg, "violation(s)") != NULL,
                    "SVG timeline draws the peak and violations", &n, &failed);
        free(js);
        free(svg);
    }
    {
        CmOpts o = opts;
        o.leaks_only = 1;
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_leaks);
        rep.emit_report(&o, trace_path, errbuf, sizeof(errbuf));
        txt = cm_read_text_file(out_leaks, NULL);
        cm_st_check(txt != NULL && strstr(txt, "top allocation sites") == NULL &&
                    strstr(txt, "double-free") != NULL,
                    "--leaks-only hides sites", &n, &failed);
        free(txt);
    }
    {
        CmOpts o = opts;
        snprintf(o.filter_fn, sizeof(o.filter_fn), "leaky_buffer");
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_filt);
        rep.emit_report(&o, trace_path, errbuf, sizeof(errbuf));
        txt = cm_read_text_file(out_filt, NULL);
        cm_st_check(txt != NULL && strstr(txt, "leaks      1 block, 64 B") != NULL,
                    "--filter-fn selects leaks by stack function", &n, &failed);
        free(txt);
    }
    {
        CmOpts o = opts;
        o.has_min_size = 1;
        o.min_size = 100;
        o.format_json = 1;
        snprintf(o.out_path, sizeof(o.out_path), "%s", out_filt);
        rep.emit_report(&o, trace_path, errbuf, sizeof(errbuf));
        txt = cm_read_text_file(out_filt, NULL);
        cm_st_check(txt != NULL && strstr(txt, "\"shown_leaks\": {\"blocks\": 1, \"bytes\": 128}") != NULL,
                    "--min-size filters leaks by size", &n, &failed);
        free(txt);
    }
    rep.clear();

    /* negative paths */
    {
        (void)cm_write_bytes_file(out_filt, "NOPE0000", 8u);
        opts.defaults();
        cm_st_check(rep.analyze_trace(out_filt, &opts, errbuf, sizeof(errbuf)) == -2,
                    "rejects a file with a bad magic", &n, &failed);
        rep.clear();
    }
    {
        (void)cm_write_bytes_file(out_filt, "CMEMPROF", 8u);
        opts.defaults();
        cm_st_check(rep.analyze_trace(out_filt, &opts, errbuf, sizeof(errbuf)) == -2,
                    "rejects a truncated trace", &n, &failed);
        rep.clear();
    }
    {
        /* trace with events but no exit record */
        size_t total = sizeof(CmHdr) + sizeof(CmEv);
        char *raw = (char *)malloc(total);
        if (raw != NULL) {
            memset(raw, 0, total);
            CmHdr h;
            CmEv ev;
            memset(&h, 0, sizeof(h));
            memcpy(h.magic, "CMEMPROF", 8);
            h.version = 1;
            h.header_size = CM_HDR_SIZE;
            h.record_size = CM_EV_SIZE;
            h.image_base = 0x100000000ULL;
            h.image_size = 0x100000ULL;
            memset(&ev, 0, sizeof(ev));
            ev.kind = CM_EV_ALLOC;
            ev.depth = 1;
            ev.seq = 1;
            ev.gen = 1;
            ev.ptr = 0x1000;
            ev.size = 64;
            ev.time_ns = 1000;
            ev.frames[0] = 0x100000200ULL;
            memcpy(raw, &h, sizeof(h));
            memcpy(raw + sizeof(h), &ev, sizeof(ev));
            (void)cm_write_bytes_file(out_filt, raw, total);
            free(raw);
        }
        opts.defaults();
        opts.no_symbols = 1;
        if (rep.analyze_trace(out_filt, &opts, errbuf, sizeof(errbuf)) == 0) {
            snprintf(opts.out_path, sizeof(opts.out_path), "%s", out_text);
            rep.emit_report(&opts, out_filt, errbuf, sizeof(errbuf));
            txt = cm_read_text_file(out_text, NULL);
            cm_st_check(rep.has_exit == 0 && txt != NULL && strstr(txt, "did not reach a normal exit") != NULL,
                        "handles a trace without an exit record", &n, &failed);
            free(txt);
        } else {
            cm_st_check(0, "handles a trace without an exit record", &n, &failed);
        }
        rep.clear();
    }
    unlink(out_text);
    unlink(out_json);
    unlink(out_svg);
    unlink(out_leaks);
    unlink(out_filt);
    unlink(trace_path);
    printf("%d checks, %d failed\n", n, failed);
    return failed == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        cm_print_help(stderr);
        return 2;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0) {
        cm_print_help(stdout);
        return 0;
    }
    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0 || strcmp(argv[1], "version") == 0) {
        printf("cmemprof %s\n", CMEMPROF_VERSION);
        return 0;
    }
    if (strcmp(argv[1], "--selftest") == 0 || strcmp(argv[1], "selftest") == 0)
        return cm_cmd_selftest();
    if (strcmp(argv[1], "run") == 0)
        return cm_cmd_run(argc - 2, argv + 2);
    if (strcmp(argv[1], "report") == 0)
        return cm_cmd_report(argc - 2, argv + 2);
    fprintf(stderr, "cmemprof: unknown command '%s'\n", argv[1]);
    cm_print_help(stderr);
    return 2;
}
