/*
 * cprof — a sampling CPU profiler for C+ and native programs on macOS.
 *
 *   cprof run [options] [--] PROGRAM [ARGS...]
 *   cprof --selftest
 *   cprof --version
 *   cprof --help
 *
 * `cprof run` launches PROGRAM with the cprof sampling agent injected through
 * DYLD_INSERT_LIBRARIES. The agent wakes a timer thread every --sampling
 * milliseconds and records the program counter plus the frame-pointer chain of
 * every thread in the target, as offsets into the main executable. When the
 * target exits (or --duration elapses) cprof symbolises the samples against
 * the target's Mach-O symbol table and reports:
 *
 *   - inclusive and exclusive time per function (text table, --top N)
 *   - an aggregated call tree (--tree, and always in --json)
 *   - folded stacks for flamegraph tools (--folded)
 *   - a built-in SVG flame graph (--flamegraph FILE.svg)
 *   - a JSON summary (--json)
 *
 * Everything is Modern C+ (default safe mode, no --legacy-c) and has no
 * third-party dependencies.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/time.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <cplus/cplus.h>

#define CPROF_VERSION "0.1.0"
#define MACHO_BUF_CAP (32u * 1024u * 1024u)
#define MAX_FRAMES 64
#define NAME_CAP 192
#define FUNC_HASH_SIZE 8192

/* ------------------------------------------------------------------ */
/* small utilities                                                     */
/* ------------------------------------------------------------------ */

static double now_mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void cstr_copy(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static CPLUS_NULLABLE char *cstr_dup(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p == NULL) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

static CPLUS_NULLABLE char *read_file_all(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) return NULL;
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);
    int seek_ok = (size >= 0 && fseek(f, 0, SEEK_SET) == 0);
    CPLUS_NULLABLE char *buf = NULL;
    size_t got = 0;
    if (seek_ok) {
        buf = (char *)malloc((size_t)size + 1);
        if (buf != NULL) got = fread(buf, 1, (size_t)size, f);
    }
    fclose(f);
    if (buf == NULL) return NULL;
    buf[got] = 0;
    *out_len = got;
    return buf;
}

typedef struct SBuf {
    char *data;
    size_t len;
    size_t cap;
} SBuf;

static void sb_init(SBuf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void sb_free(SBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static int sb_reserve(SBuf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return 0;
    size_t next = b->cap ? b->cap : 256;
    while (next < b->len + extra + 1) next *= 2;
    char *grown = (char *)realloc(b->data, next);
    if (grown == NULL) return -1;
    b->data = grown;
    b->cap = next;
    return 0;
}

static int sb_append_n(SBuf *b, const char *s, size_t n) {
    if (sb_reserve(b, n) != 0) return -1;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = 0;
    return 0;
}

static int sb_append(SBuf *b, const char *s) { return sb_append_n(b, s, strlen(s)); }

static int sb_appendf(SBuf *b, const char *fmt, ...) {
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, 2048, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if (n >= 2048) n = 2047;
    return sb_append_n(b, tmp, (size_t)n);
}

static uint32_t fnv1a(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (unsigned char)*s;
        s++;
        h *= 16777619u;
    }
    return h;
}

/* ------------------------------------------------------------------ */
/* Mach-O symbol table (portable parser: works when cross-reading)     */
/* ------------------------------------------------------------------ */

typedef struct SymEntry {
    uint64_t addr;
    char name[NAME_CAP];
} SymEntry;

typedef struct SymTab {
    SymEntry *entries;
    int count;
    int cap;
    uint64_t text_vmaddr;
    uint64_t text_vmsize;
} SymTab;

static unsigned char g_macho_buf[MACHO_BUF_CAP];

static uint32_t rd_u32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rd_u64(const unsigned char *p) {
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}

static int sym_entry_cmp(const void *a, const void *b) {
    const SymEntry *x = (const SymEntry *)a;
    const SymEntry *y = (const SymEntry *)b;
    if (x->addr < y->addr) return -1;
    if (x->addr > y->addr) return 1;
    return strcmp(x->name, y->name);
}

static void symtab_free(SymTab *tab) {
    free(tab->entries);
    tab->entries = NULL;
    tab->count = 0;
    tab->cap = 0;
}

/* Returns 0 on success, -1 when the file is not a 64-bit little-endian Mach-O
 * binary or its symbol table cannot be parsed. */
static int symtab_load(const char *path, SymTab *tab) {
    memset(tab, 0, sizeof(SymTab));
    FILE *sf = fopen(path, "rb");
    if (sf == NULL) return -1;
    long fsize = -1;
    int valid = 0;
    if (fseek(sf, 0, SEEK_END) == 0) {
        fsize = ftell(sf);
        if (fsize >= 64 && fsize <= (long)(1024L * 1024L * 1024L) && fseek(sf, 0, SEEK_SET) == 0) {
            valid = 1;
        }
    }
    size_t size = 0;
    int loaded = 0;
    if (valid && fsize >= 64 && fsize <= (long)MACHO_BUF_CAP) {
        size = (size_t)fsize;
        if (fread(g_macho_buf, 1, size, sf) == size) loaded = 1;
    }
    fclose(sf);
    int ok = loaded ? 1 : 0;
    uint32_t magic = 0;
    if (ok) {
        magic = rd_u32(g_macho_buf);
        if (magic != 0xfeedfacf) ok = 0;
    }
    uint32_t ncmds = 0, sizeofcmds = 0;
    if (ok) {
        ncmds = rd_u32(g_macho_buf + 16);
        sizeofcmds = rd_u32(g_macho_buf + 20);
    }
    size_t lc_off = 32;
    size_t lc_end = lc_off + (size_t)sizeofcmds;
    if (lc_end > size) lc_end = size;
    uint32_t symoff = 0, nsyms = 0, stroff = 0, strsize = 0;
    int have_symtab = 0;
    if (ok) {
        for (uint32_t i = 0; i < ncmds && lc_off + 8 <= lc_end; i++) {
            uint32_t cmd = rd_u32(g_macho_buf + lc_off);
            uint32_t cmdsize = rd_u32(g_macho_buf + lc_off + 4);
            if (cmdsize < 8 || lc_off + cmdsize > lc_end) break;
            if (cmd == 0x19 && lc_off + 56 <= size) {
                const unsigned char *seg = g_macho_buf + lc_off;
                char segname[17];
                memset(segname, 0, 17);
                memcpy(segname, seg + 8, 16);
                if (strcmp(segname, "__TEXT") == 0) {
                    tab->text_vmaddr = rd_u64(seg + 24);
                    tab->text_vmsize = rd_u64(seg + 32);
                }
            } else if (cmd == 0x2 && lc_off + 24 <= size) {
                symoff = rd_u32(g_macho_buf + lc_off + 8);
                nsyms = rd_u32(g_macho_buf + lc_off + 12);
                stroff = rd_u32(g_macho_buf + lc_off + 16);
                strsize = rd_u32(g_macho_buf + lc_off + 20);
                have_symtab = 1;
            }
            lc_off += cmdsize;
        }
        if (!have_symtab || tab->text_vmsize == 0 || strsize == 0) ok = 0;
        if (ok && ((size_t)symoff + (size_t)nsyms * 16 > size ||
                   (size_t)stroff + (size_t)strsize > size)) ok = 0;
    }
    int failed = 0;
    if (ok) {
        const unsigned char *strtab = g_macho_buf + stroff;
        for (uint32_t i = 0; i < nsyms; i++) {
            const unsigned char *e = g_macho_buf + symoff + (size_t)i * 16;
            uint32_t strx = rd_u32(e);
            unsigned char ntype = e[4];
            unsigned char nsect = e[5];
            uint64_t value = rd_u64(e + 8);
            if ((ntype & 0xe0) != 0) continue;
            if ((ntype & 0x0e) != 0x0e) continue;
            if (nsect == 0) continue;
            if (strx >= strsize) continue;
            if (value < tab->text_vmaddr) continue;
            if (value >= tab->text_vmaddr + tab->text_vmsize) continue;
            const char *raw = (const char *)(strtab + strx);
            size_t maxlen = (size_t)strsize - (size_t)strx;
            size_t n = strnlen(raw, maxlen);
            if (n == 0) continue;
            char name[NAME_CAP];
            size_t src = 0;
            if (n > 0 && raw[0] == '_' && (n < 2 || raw[1] != '_')) src = 1;
            size_t m = 0;
            while (src < n && m + 1 < NAME_CAP) {
                char ch = raw[src];
                if (ch == ';' || ch == '|') ch = '_';
                name[m++] = ch;
                src++;
            }
            name[m] = 0;
            if (m == 0 || name[0] == '.') continue;
            if (tab->count == tab->cap) {
                int next = tab->cap ? tab->cap * 2 : 256;
                SymEntry *grown = (SymEntry *)realloc(tab->entries, (size_t)next * sizeof(SymEntry));
                if (grown == NULL) { failed = 1; break; }
                tab->entries = grown;
                tab->cap = next;
            }
            SymEntry *slot = &tab->entries[tab->count];
            slot->addr = value - tab->text_vmaddr;
            cstr_copy(slot->name, NAME_CAP, name);
            tab->count++;
        }
    }
    if (!ok || failed || tab->count == 0) {
        symtab_free(tab);
        return -1;
    }
    qsort(tab->entries, (size_t)tab->count, sizeof(SymEntry), sym_entry_cmp);
    int w = 0;
    for (int i = 0; i < tab->count; i++) {
        if (w > 0 && tab->entries[w - 1].addr == tab->entries[i].addr) continue;
        if (w != i) tab->entries[w] = tab->entries[i];
        w++;
    }
    tab->count = w;
    return 0;
}

static int symtab_lookup(const SymTab *tab, uint64_t off) {
    if (tab->count == 0) return -1;
    int lo = 0, hi = tab->count - 1, best = -1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (tab->entries[mid].addr <= off) {
            best = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return best;
}

/* ------------------------------------------------------------------ */
/* raw samples                                                         */
/* ------------------------------------------------------------------ */

typedef struct Sample {
    uint64_t pcs[MAX_FRAMES];
    int n;
} Sample;

typedef struct SampleSet {
    Sample *items;
    int count;
    int cap;
} SampleSet;

static void sampleset_free(SampleSet *ss) {
    free(ss->items);
    ss->items = NULL;
    ss->count = 0;
    ss->cap = 0;
}

static int sampleset_add(SampleSet *ss, const uint64_t *pcs, int n) {
    if (n <= 0) return 0;
    if (ss->count == ss->cap) {
        int next = ss->cap ? ss->cap * 2 : 512;
        Sample *grown = (Sample *)realloc(ss->items, (size_t)next * sizeof(Sample));
        if (grown == NULL) return -1;
        ss->items = grown;
        ss->cap = next;
    }
    Sample *s = &ss->items[ss->count];
    int m = n;
    if (m > MAX_FRAMES) m = MAX_FRAMES;
    for (int i = 0; i < m; i++) s->pcs[i] = pcs[i];
    s->n = m;
    ss->count++;
    return 0;
}

static int samples_load(const char *path, SampleSet *ss, int *out_interval_ms) {
    memset(ss, 0, sizeof(SampleSet));
    FILE *f = fopen(path, "r");
    if (f == NULL) return -1;
    char line[4096];
    while (fgets(line, 4096, f) != NULL) {
        if (line[0] == 'H') {
            int iv = 0;
            if (sscanf(line, "H cprof-agent %*s %d", &iv) == 1 && iv >= 1 && iv <= 1000) {
                if (out_interval_ms != NULL) *out_interval_ms = iv;
            }
            continue;
        }
        if (line[0] != 'S') continue;
        uint64_t pcs[MAX_FRAMES];
        int n = 0;
        const char *p = line + 1;
        while (*p && n < MAX_FRAMES) {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p == 0) break;
            CPLUS_NULLABLE char *end = NULL;
            unsigned long long v = strtoull(p, &end, 16);
            if (end == NULL || end == p) break;
            pcs[n++] = (uint64_t)v;
            p = end;
        }
        if (n > 0) {
            if (sampleset_add(ss, pcs, n) != 0) { fclose(f); return -1; }
        }
    }
    fclose(f);
    return 0;
}

/* ------------------------------------------------------------------ */
/* aggregation: functions, call tree, folded stacks                    */
/* ------------------------------------------------------------------ */

typedef struct FuncStat {
    char name[NAME_CAP];
    long incl;
    long excl;
    int next;
} FuncStat;

typedef struct FuncTable {
    FuncStat *items;
    int count;
    int cap;
    int *heads;
} FuncTable;

static int ft_init(FuncTable *ft) {
    memset(ft, 0, sizeof(FuncTable));
    ft->heads = (int *)malloc((size_t)FUNC_HASH_SIZE * sizeof(int));
    if (ft->heads == NULL) return -1;
    for (int i = 0; i < FUNC_HASH_SIZE; i++) ft->heads[i] = -1;
    return 0;
}

static void ft_free(FuncTable *ft) {
    free(ft->items);
    free(ft->heads);
    ft->items = NULL;
    ft->heads = NULL;
    ft->count = 0;
    ft->cap = 0;
}

static int ft_find(const FuncTable *ft, const char *name) {
    if (ft->heads == NULL) return -1;
    uint32_t slot = fnv1a(name) & (FUNC_HASH_SIZE - 1);
    for (int i = ft->heads[slot]; i >= 0; i = ft->items[i].next) {
        if (strcmp(ft->items[i].name, name) == 0) return i;
    }
    return -1;
}

static int ft_get(FuncTable *ft, const char *name) {
    int found = ft_find(ft, name);
    if (found >= 0) return found;
    if (ft->count == ft->cap) {
        int next = ft->cap ? ft->cap * 2 : 128;
        FuncStat *grown = (FuncStat *)realloc(ft->items, (size_t)next * sizeof(FuncStat));
        if (grown == NULL) return -1;
        ft->items = grown;
        ft->cap = next;
    }
    int id = ft->count;
    FuncStat *st = &ft->items[id];
    cstr_copy(st->name, NAME_CAP, name);
    st->incl = 0;
    st->excl = 0;
    uint32_t slot = fnv1a(st->name) & (FUNC_HASH_SIZE - 1);
    st->next = ft->heads[slot];
    ft->heads[slot] = id;
    ft->count++;
    return id;
}

typedef struct TNode {
    char name[NAME_CAP];
    long incl;
    long excl;
    int *children;
    int nchildren;
    int cchildren;
} TNode;

typedef struct CallTree {
    TNode *nodes;
    int count;
    int cap;
} CallTree;

static int ct_init(CallTree *ct) {
    memset(ct, 0, sizeof(CallTree));
    ct->cap = 64;
    ct->nodes = (TNode *)calloc((size_t)ct->cap, sizeof(TNode));
    if (ct->nodes == NULL) return -1;
    ct->count = 1;
    cstr_copy(ct->nodes[0].name, NAME_CAP, "<root>");
    return 0;
}

static void ct_free(CallTree *ct) {
    for (int i = 0; i < ct->count; i++) free(ct->nodes[i].children);
    free(ct->nodes);
    ct->nodes = NULL;
    ct->count = 0;
    ct->cap = 0;
}

static int ct_new_node(CallTree *ct) {
    if (ct->count == ct->cap) {
        int next = ct->cap * 2;
        TNode *grown = (TNode *)realloc(ct->nodes, (size_t)next * sizeof(TNode));
        if (grown == NULL) return -1;
        memset(grown + ct->cap, 0, (size_t)(next - ct->cap) * sizeof(TNode));
        ct->nodes = grown;
        ct->cap = next;
    }
    int id = ct->count;
    memset(&ct->nodes[id], 0, sizeof(TNode));
    ct->count++;
    return id;
}

static int ct_find_or_add_child(CallTree *ct, int parent, const char *name) {
    TNode *p = &ct->nodes[parent];
    for (int i = 0; i < p->nchildren; i++) {
        int c = p->children[i];
        if (strcmp(ct->nodes[c].name, name) == 0) return c;
    }
    int id = ct_new_node(ct);
    if (id < 0) return -1;
    cstr_copy(ct->nodes[id].name, NAME_CAP, name);
    p = &ct->nodes[parent];
    if (p->nchildren == p->cchildren) {
        int next = p->cchildren ? p->cchildren * 2 : 4;
        int *grown = (int *)realloc(p->children, (size_t)next * sizeof(int));
        if (grown == NULL) return -1;
        p->children = grown;
        p->cchildren = next;
    }
    p->children[p->nchildren++] = id;
    return id;
}

typedef struct IdStack {
    int ids[MAX_FRAMES];
    int n;
} IdStack;

typedef struct StackList {
    IdStack *items;
    int count;
    int cap;
} StackList;

static int stacklist_add(StackList *sl, const IdStack *st) {
    if (st->n <= 0) return 0;
    if (sl->count == sl->cap) {
        int next = sl->cap ? sl->cap * 2 : 512;
        IdStack *grown = (IdStack *)realloc(sl->items, (size_t)next * sizeof(IdStack));
        if (grown == NULL) return -1;
        sl->items = grown;
        sl->cap = next;
    }
    sl->items[sl->count] = *st;
    sl->count++;
    return 0;
}

static void stacklist_free(StackList *sl) {
    free(sl->items);
    sl->items = NULL;
    sl->count = 0;
    sl->cap = 0;
}

/* Convert raw leaf-first PC samples into root-to-leaf function-id stacks. */
static int symbolise_samples(const SampleSet *ss, const SymTab *tab,
                             FuncTable *ft, StackList *out) {
    memset(out, 0, sizeof(StackList));
    for (int i = 0; i < ss->count; i++) {
        const Sample *s = &ss->items[i];
        IdStack st;
        st.n = 0;
        for (int j = s->n - 1; j >= 0; j--) {
            int si = symtab_lookup(tab, s->pcs[j]);
            if (si < 0) continue;
            int fid = ft_get(ft, tab->entries[si].name);
            if (fid < 0) return -1;
            if (st.n < MAX_FRAMES) {
                /* collapse direct recursion repeats adjacent in the stack */
                if (st.n > 0 && st.ids[st.n - 1] == fid) continue;
                st.ids[st.n++] = fid;
            }
        }
        if (st.n == 0) continue;
        if (stacklist_add(out, &st) != 0) return -1;
    }
    return 0;
}

static long agg_ingest(FuncTable *ft, CallTree *ct, const StackList *sl) {
    long total = 0;
    int seen[MAX_FRAMES];
    for (int i = 0; i < sl->count; i++) {
        const IdStack *st = &sl->items[i];
        if (st->n <= 0) continue;
        total++;
        int nseen = 0;
        for (int j = 0; j < st->n; j++) {
            int id = st->ids[j];
            if (id < 0 || id >= ft->count) continue;
            int dup = 0;
            for (int k = 0; k < nseen; k++) {
                if (seen[k] == id) { dup = 1; break; }
            }
            if (!dup && nseen < MAX_FRAMES) {
                seen[nseen++] = id;
                ft->items[id].incl++;
            }
        }
        int leaf = st->ids[st->n - 1];
        if (leaf >= 0 && leaf < ft->count) ft->items[leaf].excl++;
        if (ct != NULL) {
            int cur = 0;
            for (int j = 0; j < st->n; j++) {
                int id = st->ids[j];
                if (id < 0 || id >= ft->count) continue;
                int child = ct_find_or_add_child(ct, cur, ft->items[id].name);
                if (child < 0) break;
                cur = child;
                ct->nodes[cur].incl++;
            }
            if (cur != 0) ct->nodes[cur].excl++;
        }
    }
    return total;
}

static CPLUS_NULLABLE const CallTree *g_sort_ct = NULL;

static int ct_child_cmp(const void *a, const void *b) {
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    const TNode *x = &g_sort_ct->nodes[ia];
    const TNode *y = &g_sort_ct->nodes[ib];
    if (x->incl != y->incl) return (x->incl < y->incl) ? 1 : -1;
    return strcmp(x->name, y->name);
}

static void ct_sort_rec(CallTree *ct, int idx) {
    TNode *n = &ct->nodes[idx];
    if (n->nchildren > 1) {
        g_sort_ct = ct;
        qsort(n->children, (size_t)n->nchildren, sizeof(int), ct_child_cmp);
    }
    for (int i = 0; i < n->nchildren; i++) ct_sort_rec(ct, n->children[i]);
}

static void ct_sort(CallTree *ct) {
    if (ct->count > 0) ct_sort_rec(ct, 0);
}

/* ------------------------------------------------------------------ */
/* folded stacks                                                       */
/* ------------------------------------------------------------------ */

typedef struct FoldedEntry {
    char *key;
    long count;
} FoldedEntry;

typedef struct FoldedList {
    FoldedEntry *items;
    int count;
    int cap;
} FoldedList;

static void folded_free(FoldedList *fl) {
    for (int i = 0; i < fl->count; i++) free(fl->items[i].key);
    free(fl->items);
    fl->items = NULL;
    fl->count = 0;
    fl->cap = 0;
}

static int folded_cmp_key(const void *a, const void *b) {
    const FoldedEntry *x = (const FoldedEntry *)a;
    const FoldedEntry *y = (const FoldedEntry *)b;
    return strcmp(x->key, y->key);
}

static int folded_cmp_count(const void *a, const void *b) {
    const FoldedEntry *x = (const FoldedEntry *)a;
    const FoldedEntry *y = (const FoldedEntry *)b;
    if (x->count != y->count) return (x->count < y->count) ? 1 : -1;
    return strcmp(x->key, y->key);
}

static int folded_build(const FuncTable *ft, const StackList *sl, FoldedList *out) {
    memset(out, 0, sizeof(FoldedList));
    SBuf tmp;
    sb_init(&tmp);
    for (int i = 0; i < sl->count; i++) {
        const IdStack *st = &sl->items[i];
        tmp.len = 0;
        if (tmp.data != NULL) tmp.data[0] = 0;
        for (int j = 0; j < st->n; j++) {
            int id = st->ids[j];
            if (id < 0 || id >= ft->count) continue;
            if (tmp.len > 0) sb_append(&tmp, ";");
            sb_append(&tmp, ft->items[id].name);
        }
        if (tmp.len == 0) continue;
        if (out->count == out->cap) {
            int next = out->cap ? out->cap * 2 : 128;
            FoldedEntry *grown = (FoldedEntry *)realloc(out->items, (size_t)next * sizeof(FoldedEntry));
            if (grown == NULL) { sb_free(&tmp); return -1; }
            out->items = grown;
            out->cap = next;
        }
        char *key = cstr_dup(tmp.data != NULL ? tmp.data : "");
        if (key == NULL) { sb_free(&tmp); return -1; }
        out->items[out->count].key = key;
        out->items[out->count].count = 1;
        out->count++;
    }
    sb_free(&tmp);
    if (out->count == 0) return 0;
    qsort(out->items, (size_t)out->count, sizeof(FoldedEntry), folded_cmp_key);
    int w = 0;
    for (int i = 0; i < out->count; i++) {
        if (w > 0 && strcmp(out->items[w - 1].key, out->items[i].key) == 0) {
            out->items[w - 1].count += out->items[i].count;
            free(out->items[i].key);
        } else {
            if (w != i) out->items[w] = out->items[i];
            w++;
        }
    }
    out->count = w;
    qsort(out->items, (size_t)out->count, sizeof(FoldedEntry), folded_cmp_count);
    return 0;
}

/* ------------------------------------------------------------------ */
/* text report                                                         */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE const FuncTable *g_sort_ft = NULL;

static int func_order_cmp(const void *a, const void *b) {
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    const FuncStat *x = &g_sort_ft->items[ia];
    const FuncStat *y = &g_sort_ft->items[ib];
    if (x->incl != y->incl) return (x->incl < y->incl) ? 1 : -1;
    if (x->excl != y->excl) return (x->excl < y->excl) ? 1 : -1;
    return strcmp(x->name, y->name);
}

static double pct(long part, long total) {
    if (total <= 0) return 0.0;
    return 100.0 * (double)part / (double)total;
}

static void sb_append_calltree(SBuf *b, const CallTree *ct, int idx, int depth,
                               long total, int max_children) {
    const TNode *n = &ct->nodes[idx];
    if (idx != 0) {
        for (int i = 0; i < depth; i++) sb_append(b, "  ");
        sb_appendf(b, "%s (%.1f%%, %ld)\n", n->name, pct(n->incl, total), n->incl);
    }
    int nchild = n->nchildren;
    int limit = nchild;
    if (max_children > 0 && nchild > max_children) limit = max_children;
    for (int i = 0; i < limit; i++) {
        int c = n->children[i];
        sb_append_calltree(b, ct, c, depth + 1, total, max_children);
    }
    if (limit < nchild) {
        for (int i = 0; i < depth + 1; i++) sb_append(b, "  ");
        sb_appendf(b, "... %d more callees\n", nchild - limit);
    }
}

static void render_text(SBuf *b, const FuncTable *ft, const CallTree *ct,
                        long total, const char *program, double duration_s,
                        int interval_ms, int top, int show_tree, int timed_out) {
    sb_appendf(b, "cprof %s — sampling CPU profile\n", CPROF_VERSION);
    sb_appendf(b, "Program:   %s\n", program);
    sb_appendf(b, "Duration:  %.3f s%s   Samples: %ld   Interval: %d ms (%.0f Hz)\n",
               duration_s, timed_out ? " (stopped by --duration)" : "", total, interval_ms,
               interval_ms > 0 ? 1000.0 / (double)interval_ms : 0.0);
    int shown = top;
    if (shown > ft->count) shown = ft->count;
    sb_appendf(b, "\nFunctions (top %d of %d, sorted by inclusive time):\n", shown, ft->count);
    sb_append(b, "  Function                      Incl%    Incl   Self%    Self\n");
    sb_append(b, "  ------------------------------------------------------------------\n");
    if (ft->count > 0) {
        int *order = (int *)malloc((size_t)ft->count * sizeof(int));
        if (order != NULL) {
            for (int i = 0; i < ft->count; i++) order[i] = i;
            g_sort_ft = ft;
            qsort(order, (size_t)ft->count, sizeof(int), func_order_cmp);
            for (int r = 0; r < shown; r++) {
                const FuncStat *st = &ft->items[order[r]];
                char name[29];
                cstr_copy(name, 29, st->name);
                sb_appendf(b, "  %-28s %6.1f%% %6ld  %5.1f%% %5ld\n", name,
                           pct(st->incl, total), st->incl, pct(st->excl, total), st->excl);
            }
            free(order);
        }
    }
    if (show_tree && ct != NULL) {
        sb_append(b, "\nCall tree (inclusive samples):\n");
        if (ct->count > 0) {
            for (int i = 0; i < ct->nodes[0].nchildren; i++) {
                int c = ct->nodes[0].children[i];
                sb_append_calltree(b, ct, c, 1, total, 12);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* JSON report                                                         */
/* ------------------------------------------------------------------ */

static void json_escape(SBuf *b, const char *s) {
    for (size_t i = 0; s[i] != 0; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': sb_append(b, "\\\""); break;
            case '\\': sb_append(b, "\\\\"); break;
            case '\n': sb_append(b, "\\n"); break;
            case '\r': sb_append(b, "\\r"); break;
            case '\t': sb_append(b, "\\t"); break;
            default:
                if (c < 0x20) sb_appendf(b, "\\u%04x", (unsigned)c);
                else sb_append_n(b, (const char *)&c, 1);
                break;
        }
    }
}

static void sb_append_tree_json(SBuf *b, const CallTree *ct, int idx, long total) {
    const TNode *n = &ct->nodes[idx];
    sb_append(b, "{");
    sb_append(b, "\"name\":\"");
    json_escape(b, n->name);
    sb_appendf(b, "\",\"inclusive\":%ld,\"exclusive\":%ld,\"inclusive_pct\":%.2f,\"children\":[",
               n->incl, n->excl, pct(n->incl, total));
    for (int i = 0; i < n->nchildren; i++) {
        if (i > 0) sb_append(b, ",");
        sb_append_tree_json(b, ct, n->children[i], total);
    }
    sb_append(b, "]}");
}

static void render_json(SBuf *b, const FuncTable *ft, const CallTree *ct,
                        long total, const char *program, double duration_s,
                        int interval_ms) {
    sb_append(b, "{\n");
    sb_append(b, "  \"tool\": \"cprof\",\n");
    sb_appendf(b, "  \"version\": \"%s\",\n", CPROF_VERSION);
    sb_append(b, "  \"program\": \"");
    json_escape(b, program);
    sb_append(b, "\",\n");
    sb_appendf(b, "  \"duration_s\": %.4f,\n", duration_s);
    sb_appendf(b, "  \"interval_ms\": %d,\n", interval_ms);
    sb_appendf(b, "  \"samples\": %ld,\n", total);
    sb_append(b, "  \"functions\": [\n");
    if (ft->count > 0) {
        int *order = (int *)malloc((size_t)ft->count * sizeof(int));
        if (order != NULL) {
            for (int i = 0; i < ft->count; i++) order[i] = i;
            g_sort_ft = ft;
            qsort(order, (size_t)ft->count, sizeof(int), func_order_cmp);
            for (int r = 0; r < ft->count; r++) {
                const FuncStat *st = &ft->items[order[r]];
                sb_append(b, "    {\"name\": \"");
                json_escape(b, st->name);
                sb_appendf(b,
                           "\", \"inclusive\": %ld, \"exclusive\": %ld, "
                           "\"inclusive_pct\": %.2f, \"exclusive_pct\": %.2f}%s\n",
                           st->incl, st->excl, pct(st->incl, total),
                           pct(st->excl, total), r + 1 < ft->count ? "," : "");
            }
            free(order);
        }
    }
    sb_append(b, "  ],\n");
    sb_append(b, "  \"call_tree\": [");
    if (ct != NULL && ct->count > 0) {
        for (int i = 0; i < ct->nodes[0].nchildren; i++) {
            if (i > 0) sb_append(b, ",");
            sb_append_tree_json(b, ct, ct->nodes[0].children[i], total);
        }
    }
    sb_append(b, "]\n}\n");
}

/* ------------------------------------------------------------------ */
/* SVG flame graph                                                     */
/* ------------------------------------------------------------------ */

typedef struct FNode {
    char name[NAME_CAP];
    long value;
    int *children;
    int nchildren;
    int cchildren;
} FNode;

typedef struct FTree {
    FNode *nodes;
    int count;
    int cap;
} FTree;

static void ftree_free(FTree *t) {
    for (int i = 0; i < t->count; i++) free(t->nodes[i].children);
    free(t->nodes);
    t->nodes = NULL;
    t->count = 0;
    t->cap = 0;
}

static int ftree_new(FTree *t, const char *name) {
    if (t->count == t->cap) {
        int next = t->cap ? t->cap * 2 : 64;
        FNode *grown = (FNode *)realloc(t->nodes, (size_t)next * sizeof(FNode));
        if (grown == NULL) return -1;
        memset(grown + t->cap, 0, (size_t)(next - t->cap) * sizeof(FNode));
        t->nodes = grown;
        t->cap = next;
    }
    int id = t->count;
    memset(&t->nodes[id], 0, sizeof(FNode));
    cstr_copy(t->nodes[id].name, NAME_CAP, name);
    t->count++;
    return id;
}

static int ftree_insert(FTree *t, const char *folded_key, long count) {
    int cur = 0;
    const char *p = folded_key;
    while (*p) {
        const char *semi = strchr(p, ';');
        size_t len = semi != NULL ? (size_t)(semi - p) : strlen(p);
        char part[NAME_CAP];
        if (len >= NAME_CAP) len = NAME_CAP - 1;
        memcpy(part, p, len);
        part[len] = 0;
        int found = -1;
        FNode *n = &t->nodes[cur];
        for (int i = 0; i < n->nchildren; i++) {
            if (strcmp(t->nodes[n->children[i]].name, part) == 0) {
                found = n->children[i];
                break;
            }
        }
        if (found < 0) {
            found = ftree_new(t, part);
            if (found < 0) return -1;
            n = &t->nodes[cur];
            if (n->nchildren == n->cchildren) {
                int next = n->cchildren ? n->cchildren * 2 : 4;
                int *grown = (int *)realloc(n->children, (size_t)next * sizeof(int));
                if (grown == NULL) return -1;
                n->children = grown;
                n->cchildren = next;
            }
            n->children[n->nchildren++] = found;
        }
        t->nodes[found].value += count;
        cur = found;
        if (semi == NULL) break;
        p = semi + 1;
    }
    return 0;
}

static CPLUS_NULLABLE const FTree *g_sort_ftree = NULL;

static int ftree_child_cmp(const void *a, const void *b) {
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    const FNode *x = &g_sort_ftree->nodes[ia];
    const FNode *y = &g_sort_ftree->nodes[ib];
    if (x->value != y->value) return (x->value < y->value) ? 1 : -1;
    return strcmp(x->name, y->name);
}

static void xml_escape(SBuf *b, const char *s) {
    for (size_t i = 0; s[i] != 0; i++) {
        char c = s[i];
        if (c == '&') sb_append(b, "&amp;");
        else if (c == '<') sb_append(b, "&lt;");
        else if (c == '>') sb_append(b, "&gt;");
        else if (c == '"') sb_append(b, "&quot;");
        else if (c == '\'') sb_append(b, "&#39;");
        else sb_append_n(b, &c, 1);
    }
}

static void frame_colour(const char *name, char out[8]) {
    uint32_t h = fnv1a(name);
    int r = 205 + (int)(h % 50);
    int g = 105 + (int)((h >> 8) % 125);
    int bl = 55 + (int)((h >> 16) % 115);
    snprintf(out, 8, "#%02x%02x%02x", r, g, bl);
}

typedef struct FlameLayout {
    const FTree *tree;
    double *x;
    double *w;
    int *depth;
    int max_depth;
} FlameLayout;

static void flame_sort_children(const FTree *tree, int idx) {
    FNode *n = &tree->nodes[idx];
    if (n->nchildren > 1) {
        g_sort_ftree = tree;
        qsort(n->children, (size_t)n->nchildren, sizeof(int), ftree_child_cmp);
    }
}

static void flame_assign(FlameLayout *fl, int idx, double x, double w, int depth) {
    const FNode *n = &fl->tree->nodes[idx];
    fl->x[idx] = x;
    fl->w[idx] = w;
    fl->depth[idx] = depth;
    if (depth > fl->max_depth) fl->max_depth = depth;
    double cursor = x;
    long total = n->value > 0 ? n->value : 1;
    for (int i = 0; i < n->nchildren; i++) {
        int c = n->children[i];
        double cw = w * (double)fl->tree->nodes[c].value / (double)total;
        flame_assign(fl, c, cursor, cw, depth + 1);
        cursor += cw;
    }
}

/* Returns 0 on success; writes the SVG document to out_path. */
static int render_svg_file(const FoldedList *fl, long total, const char *program,
                           double duration_s, int interval_ms, const char *out_path) {
    FTree tree;
    memset(&tree, 0, sizeof(FTree));
    if (ftree_new(&tree, "<root>") < 0) return -1;
    for (int i = 0; i < fl->count; i++) {
        if (ftree_insert(&tree, fl->items[i].key, fl->items[i].count) != 0) {
            ftree_free(&tree);
            return -1;
        }
    }
    long root_sum = 0;
    for (int i = 0; i < tree.nodes[0].nchildren; i++) {
        root_sum += tree.nodes[tree.nodes[0].children[i]].value;
    }
    tree.nodes[0].value = root_sum;
    for (int i = 0; i < tree.count; i++) flame_sort_children(&tree, i);

    FlameLayout fl_lay;
    memset(&fl_lay, 0, sizeof(FlameLayout));
    fl_lay.tree = &tree;
    fl_lay.x = (double *)calloc((size_t)tree.count, sizeof(double));
    fl_lay.w = (double *)calloc((size_t)tree.count, sizeof(double));
    fl_lay.depth = (int *)calloc((size_t)tree.count, sizeof(int));
    if (fl_lay.x == NULL || fl_lay.w == NULL || fl_lay.depth == NULL) {
        free(fl_lay.x); free(fl_lay.w); free(fl_lay.depth);
        ftree_free(&tree);
        return -1;
    }
    const double W = 1200.0;
    const double ML = 10.0, MR = 10.0, MT = 54.0, MB = 30.0, FH = 20.0;
    flame_assign(&fl_lay, 0, ML, W - ML - MR, 0);
    double H = MT + MB + (double)fl_lay.max_depth * FH;
    if (H < 120.0) H = 120.0;

    SBuf b;
    sb_init(&b);
    sb_appendf(&b, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    sb_appendf(&b, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.0f\" height=\"%.0f\" "
                   "viewBox=\"0 0 %.0f %.0f\" font-family=\"-apple-system, Helvetica, Arial, sans-serif\">\n",
               W, H, W, H);
    sb_append(&b, "<rect x=\"0\" y=\"0\" width=\"100%\" height=\"100%\" fill=\"#10131a\"/>\n");
    sb_appendf(&b, "<text x=\"12\" y=\"24\" fill=\"#e6edf3\" font-size=\"16\" font-weight=\"600\">cprof flame graph — ");
    xml_escape(&b, program);
    sb_append(&b, "</text>\n");
    sb_appendf(&b, "<text x=\"12\" y=\"43\" fill=\"#8b93a7\" font-size=\"12\">%ld samples · %d ms interval · %.3f s · widths proportional to inclusive samples</text>\n",
               total, interval_ms, duration_s);
    double *lay_x = fl_lay.x;
    double *lay_w = fl_lay.w;
    int *lay_d = fl_lay.depth;
    for (int i = 1; i < tree.count; i++) {
        const FNode *n = &tree.nodes[i];
        if (n->value <= 0) continue;
        double fx = lay_x[i];
        double fw = lay_w[i];
        if (fw < 0.4) continue;
        int fdep = lay_d[i];
        double y = MT + (double)(fl_lay.max_depth - fdep) * FH;
        char fill[8];
        frame_colour(n->name, fill);
        sb_appendf(&b, "<g><title>");
        xml_escape(&b, n->name);
        sb_appendf(&b, " — %ld samples (%.1f%%)</title>", n->value, pct(n->value, total));
        sb_appendf(&b, "<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.1f\" fill=\"%s\" stroke=\"#10131a\" stroke-width=\"1\"/>",
                   fx, y, fw, FH - 1.0, fill);
        if (fw > 26.0) {
            int max_chars = (int)((fw - 6.0) / 6.2);
            if (max_chars >= 1) {
                char label[NAME_CAP];
                cstr_copy(label, NAME_CAP, n->name);
                int len = (int)strlen(label);
                if (len > max_chars) {
                    if (max_chars > 2) {
                        label[max_chars - 1] = '.';
                        label[max_chars - 2] = '.';
                        label[max_chars] = 0;
                    } else {
                        label[max_chars] = 0;
                    }
                }
                sb_appendf(&b, "<text x=\"%.2f\" y=\"%.2f\" fill=\"#10131a\" font-size=\"11\">",
                           fx + 4.0, y + 14.0);
                xml_escape(&b, label);
                sb_append(&b, "</text>");
            }
        }
        sb_append(&b, "</g>\n");
    }
    sb_append(&b, "</svg>\n");

    FILE *f = fopen(out_path, "wb");
    if (f == NULL) { sb_free(&b); free(fl_lay.x); free(fl_lay.w); free(fl_lay.depth); ftree_free(&tree); return -1; }
    size_t wrote = fwrite(b.data != NULL ? b.data : "", 1, b.len, f);
    int bad = (wrote != b.len) || ferror(f);
    fclose(f);
    sb_free(&b);
    free(fl_lay.x);
    free(fl_lay.w);
    free(fl_lay.depth);
    ftree_free(&tree);
    return bad ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* running the target                                                  */
/* ------------------------------------------------------------------ */

static int exe_dir(char *out, size_t cap) {
#ifdef __APPLE__
    uint32_t size = (uint32_t)cap;
    if (_NSGetExecutablePath(out, &size) != 0) return -1;
#else
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n <= 0) return -1;
    out[n] = 0;
#endif
    char *slash = strrchr(out, '/');
    if (slash != NULL) *slash = 0;
    return 0;
}

static int file_readable(const char *path) {
    return access(path, R_OK) == 0;
}

static int resolve_agent_lib(char *out, size_t cap) {
    const char *env = getenv("CPROF_AGENT_LIB");
    if (env != NULL && env[0] != 0) {
        if (file_readable(env)) { cstr_copy(out, cap, env); return 0; }
        return -1;
    }
    char dir[2048];
    if (exe_dir(dir, 2048) == 0) {
        char candidate[2400];
        snprintf(candidate, 2400, "%s/libcprof_agent.dylib", dir);
        if (file_readable(candidate)) { cstr_copy(out, cap, candidate); return 0; }
        snprintf(candidate, 2400, "%s/../dist/libcprof_agent.dylib", dir);
        if (file_readable(candidate)) { cstr_copy(out, cap, candidate); return 0; }
        snprintf(candidate, 2400, "%s/../lib/libcprof_agent.dylib", dir);
        if (file_readable(candidate)) { cstr_copy(out, cap, candidate); return 0; }
    }
    return -1;
}

static int resolve_program_path(const char *prog, char *out, size_t cap) {
    if (strchr(prog, '/') != NULL) {
        cstr_copy(out, cap, prog);
        return 0;
    }
    const char *path = getenv("PATH");
    if (path == NULL) return -1;
    const char *p = path;
    while (*p != 0) {
        const char *colon = strchr(p, ':');
        size_t len = colon != NULL ? (size_t)(colon - p) : strlen(p);
        if (len > 0 && len + strlen(prog) + 2 < cap) {
            memcpy(out, p, len);
            out[len] = '/';
            cstr_copy(out + len + 1, cap - len - 1, prog);
            if (access(out, X_OK) == 0) return 0;
        }
        if (colon == NULL) break;
        p = colon + 1;
    }
    cstr_copy(out, cap, prog);
    return 0;
}

static int parse_double_full(const char *s, double *out) {
    if (s == NULL || s[0] == 0) return -1;
    CPLUS_NULLABLE char *end = NULL;
    double v = strtod(s, &end);
    if (end == NULL || *end != 0) return -1;
    *out = v;
    return 0;
}

static int parse_sampling_ms(const char *spec, int *out_ms) {
    if (spec == NULL || spec[0] == 0) return -1;
    size_t n = strlen(spec);
    char buf[64];
    if (n >= 60) return -1;
    double v = 0;
    if (n > 2 && strcmp(spec + n - 2, "hz") == 0) {
        memcpy(buf, spec, n - 2);
        buf[n - 2] = 0;
        if (parse_double_full(buf, &v) != 0 || v <= 0) return -1;
        int ms = (int)(1000.0 / v + 0.5);
        if (ms < 1) ms = 1;
        if (ms > 1000) return -1;
        *out_ms = ms;
        return 0;
    }
    if (n > 2 && strcmp(spec + n - 2, "ms") == 0) {
        memcpy(buf, spec, n - 2);
        buf[n - 2] = 0;
        if (parse_double_full(buf, &v) != 0) return -1;
    } else {
        if (parse_double_full(spec, &v) != 0) return -1;
    }
    if (v < 1 || v > 1000) return -1;
    *out_ms = (int)(v + 0.5);
    if (*out_ms < 1) *out_ms = 1;
    return 0;
}

static int copy_file(const char *src, const char *dst) {
    size_t len = 0;
    char *buf = read_file_all(src, &len);
    if (buf == NULL) return -1;
    FILE *f = fopen(dst, "wb");
    int bad = 1;
    if (f != NULL) {
        size_t wrote = fwrite(buf, 1, len, f);
        bad = (wrote != len) || ferror(f);
        fclose(f);
    }
    free(buf);
    return bad ? -1 : 0;
}

typedef struct RunOpts {
    int top;
    double duration;
    int interval_ms;
    int json;
    int folded;
    int tree;
    const char *flamegraph_path;
    const char *keep_samples_path;
    char *const *prog_argv;
} RunOpts;

static int cmd_run(int argc, char **argv, int start) {
    RunOpts o;
    o.top = 20;
    o.duration = 0.0;
    o.interval_ms = 5;
    o.json = 0;
    o.folded = 0;
    o.tree = 0;
    o.flamegraph_path = NULL;
    o.keep_samples_path = NULL;
    o.prog_argv = NULL;
    int i = start;
    while (i < argc) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) { i++; break; }
        if (strcmp(a, "--top") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "cprof: --top needs a number\n"); return 2; }
            o.top = atoi(argv[i + 1]);
            if (o.top < 1) { fprintf(stderr, "cprof: --top must be >= 1\n"); return 2; }
            i += 2;
            continue;
        }
        if (strcmp(a, "--duration") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "cprof: --duration needs seconds\n"); return 2; }
            o.duration = atof(argv[i + 1]);
            if (o.duration < 0) { fprintf(stderr, "cprof: --duration must be >= 0\n"); return 2; }
            i += 2;
            continue;
        }
        if (strcmp(a, "--sampling") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "cprof: --sampling needs a value\n"); return 2; }
            if (parse_sampling_ms(argv[i + 1], &o.interval_ms) != 0) {
                fprintf(stderr, "cprof: invalid --sampling value '%s' (use e.g. 5ms, 10, 200hz; 1..1000 ms)\n", argv[i + 1]);
                return 2;
            }
            i += 2;
            continue;
        }
        if (strcmp(a, "--json") == 0) { o.json = 1; i++; continue; }
        if (strcmp(a, "--folded") == 0) { o.folded = 1; i++; continue; }
        if (strcmp(a, "--tree") == 0) { o.tree = 1; i++; continue; }
        if (strcmp(a, "--flamegraph") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "cprof: --flamegraph needs an output path\n"); return 2; }
            o.flamegraph_path = argv[i + 1];
            i += 2;
            continue;
        }
        if (strcmp(a, "--keep-samples") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "cprof: --keep-samples needs an output path\n"); return 2; }
            o.keep_samples_path = argv[i + 1];
            i += 2;
            continue;
        }
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            extern void print_usage(FILE *out);
            print_usage(stdout);
            return 0;
        }
        if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "cprof: unknown option '%s'\n", a);
            return 2;
        }
        break;
    }
    if (i >= argc) {
        fprintf(stderr, "cprof: run needs a program to profile\n");
        return 2;
    }
    o.prog_argv = argv + i;

    char agent[2048];
    if (resolve_agent_lib(agent, 2048) != 0) {
        fprintf(stderr, "cprof: sampling agent library libcprof_agent.dylib not found (run build.sh or set CPROF_AGENT_LIB)\n");
        return 1;
    }

    char tmpl[64];
    cstr_copy(tmpl, 64, "/tmp/cprof-samples-XXXXXX");
    int fd = mkstemp(tmpl);
    if (fd < 0) {
        fprintf(stderr, "cprof: cannot create a temporary sample file: %s\n", strerror(errno));
        return 1;
    }
    close(fd);

    char msbuf[16];
    snprintf(msbuf, 16, "%d", o.interval_ms);

    double t0 = now_mono();
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "cprof: fork failed: %s\n", strerror(errno));
        unlink(tmpl);
        return 1;
    }
    if (pid == 0) {
        if (o.json || o.folded) {
            int dup_ok = dup2(STDERR_FILENO, STDOUT_FILENO);
            (void)dup_ok;
        }
        char joined[4096];
        const char *old = getenv("DYLD_INSERT_LIBRARIES");
        if (old != NULL && old[0] != 0) {
            snprintf(joined, 4096, "%s:%s", agent, old);
        } else {
            cstr_copy(joined, 4096, agent);
        }
        setenv("DYLD_INSERT_LIBRARIES", joined, 1);
        setenv("CPROF_AGENT_OUT", tmpl, 1);
        setenv("CPROF_AGENT_MS", msbuf, 1);
        execvp(o.prog_argv[0], o.prog_argv);
        fprintf(stderr, "cprof: cannot execute %s: %s\n", o.prog_argv[0], strerror(errno));
        _exit(127);
    }

    int status = 0;
    int timed_out = 0;
    int child_done = 0;
    double deadline = o.duration > 0.0 ? t0 + o.duration : 0.0;
    while (!child_done) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) { child_done = 1; break; }
        if (r < 0 && errno != EINTR) { child_done = 1; break; }
        if (deadline > 0.0 && now_mono() >= deadline) {
            timed_out = 1;
            kill(pid, SIGTERM);
            for (int k = 0; k < 300; k++) {
                pid_t r2 = waitpid(pid, &status, WNOHANG);
                if (r2 == pid) { child_done = 1; break; }
                usleep(1000);
            }
            if (!child_done) {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
            }
            child_done = 1;
            break;
        }
        usleep(2000);
    }
    double duration_s = now_mono() - t0;

    if (o.keep_samples_path != NULL) {
        if (copy_file(tmpl, o.keep_samples_path) != 0) {
            fprintf(stderr, "cprof: could not save samples to %s\n", o.keep_samples_path);
        }
    }

    SampleSet ss;
    memset(&ss, 0, sizeof(SampleSet));
    int file_interval = o.interval_ms;
    if (samples_load(tmpl, &ss, &file_interval) != 0) {
        fprintf(stderr, "cprof: could not read captured samples\n");
        unlink(tmpl);
        return 1;
    }
    unlink(tmpl);
    if (file_interval >= 1 && file_interval <= 1000) o.interval_ms = file_interval;

    if (ss.count == 0) {
        fprintf(stderr, "cprof: no samples captured — the target exited before the first sample, or it has no code in its main executable\n");
        sampleset_free(&ss);
        return 1;
    }

    char prog_path[2048];
    resolve_program_path(o.prog_argv[0], prog_path, 2048);
    SymTab tab;
    if (symtab_load(prog_path, &tab) != 0) {
        fprintf(stderr, "cprof: %s is not a symbolised 64-bit Mach-O binary; cannot symbolise samples (use an unstripped executable)\n", prog_path);
        sampleset_free(&ss);
        return 1;
    }

    FuncTable ft;
    if (ft_init(&ft) != 0) {
        fprintf(stderr, "cprof: out of memory\n");
        symtab_free(&tab);
        sampleset_free(&ss);
        return 1;
    }
    StackList sl;
    if (symbolise_samples(&ss, &tab, &ft, &sl) != 0) {
        fprintf(stderr, "cprof: out of memory\n");
        symtab_free(&tab);
        sampleset_free(&ss);
        ft_free(&ft);
        return 1;
    }
    CallTree ct;
    if (ct_init(&ct) != 0) {
        fprintf(stderr, "cprof: out of memory\n");
        symtab_free(&tab);
        sampleset_free(&ss);
        ft_free(&ft);
        stacklist_free(&sl);
        return 1;
    }
    long total = agg_ingest(&ft, &ct, &sl);
    ct_sort(&ct);

    FoldedList fl;
    memset(&fl, 0, sizeof(FoldedList));
    if (folded_build(&ft, &sl, &fl) != 0) {
        fprintf(stderr, "cprof: out of memory\n");
        symtab_free(&tab);
        sampleset_free(&ss);
        ft_free(&ft);
        stacklist_free(&sl);
        ct_free(&ct);
        return 1;
    }

    int rc = 0;
    SBuf out;
    sb_init(&out);
    if (o.json) {
        render_json(&out, &ft, &ct, total, o.prog_argv[0], duration_s, o.interval_ms);
    } else if (o.folded) {
        for (int k = 0; k < fl.count; k++) {
            sb_appendf(&out, "%s %ld\n", fl.items[k].key, fl.items[k].count);
        }
    } else {
        render_text(&out, &ft, &ct, total, o.prog_argv[0], duration_s, o.interval_ms,
                    o.top, o.tree, timed_out);
    }
    if (out.data != NULL) {
        size_t sent = fwrite(out.data, 1, out.len, stdout);
        (void)sent;
        fflush(stdout);
    }
    sb_free(&out);

    if (o.flamegraph_path != NULL) {
        if (render_svg_file(&fl, total, o.prog_argv[0], duration_s, o.interval_ms,
                            o.flamegraph_path) != 0) {
            fprintf(stderr, "cprof: could not write flame graph to %s\n", o.flamegraph_path);
            rc = 1;
        } else if (o.json || o.folded) {
            fprintf(stderr, "cprof: wrote flame graph to %s\n", o.flamegraph_path);
        }
    }

    folded_free(&fl);
    ct_free(&ct);
    stacklist_free(&sl);
    ft_free(&ft);
    symtab_free(&tab);
    sampleset_free(&ss);

    if (!timed_out && WIFEXITED(status)) {
        int code = WEXITSTATUS(status);
        if (code != 0) rc = code;
    }
    (void)argc;
    return rc;
}

/* ------------------------------------------------------------------ */
/* self test                                                           */
/* ------------------------------------------------------------------ */

static int g_checks = 0;
static int g_failed = 0;

static void check(int cond, const char *what) {
    g_checks++;
    if (!cond) {
        g_failed++;
        fprintf(stderr, "  FAIL: %s\n", what);
    }
}

static int selftest_add_stack(FuncTable *ft, StackList *sl, int n, const char **names) {
    IdStack st;
    st.n = 0;
    for (int i = 0; i < n; i++) {
        int id = ft_get(ft, names[i]);
        if (id < 0) return -1;
        st.ids[st.n++] = id;
    }
    return stacklist_add(sl, &st);
}

static int cmd_selftest(void) {
    g_checks = 0;
    g_failed = 0;
    FuncTable ft;
    CallTree ct;
    StackList sl;
    if (ft_init(&ft) != 0 || ct_init(&ct) != 0) {
        fprintf(stderr, "cprof --selftest: out of memory\n");
        return 1;
    }
    memset(&sl, 0, sizeof(StackList));

    static const char *s_alpha_a[] = {"main", "alpha", "leaf_a"};
    static const char *s_alpha_rec[] = {"main", "alpha", "leaf_a", "leaf_a"};
    static const char *s_beta[] = {"main", "beta"};
    int add_ok = 1;
    for (int k = 0; k < 3; k++) add_ok &= (selftest_add_stack(&ft, &sl, 3, s_alpha_a) == 0);
    add_ok &= (selftest_add_stack(&ft, &sl, 4, s_alpha_rec) == 0);
    add_ok &= (selftest_add_stack(&ft, &sl, 2, s_beta) == 0);
    add_ok &= (selftest_add_stack(&ft, &sl, 2, s_beta) == 0);
    check(add_ok, "build synthetic stacks");
    long total = agg_ingest(&ft, &ct, &sl);
    ct_sort(&ct);
    check(total == 6, "total samples = 6");

    int im = ft_find(&ft, "main");
    int ia = ft_find(&ft, "alpha");
    int il = ft_find(&ft, "leaf_a");
    int ib = ft_find(&ft, "beta");
    check(im >= 0 && ia >= 0 && il >= 0 && ib >= 0, "all four synthetic functions registered");
    check(ft.count == 4, "function table has 4 entries");
    if (im >= 0 && ia >= 0 && il >= 0 && ib >= 0) {
        check(ft.items[im].incl == 6 && ft.items[im].excl == 0, "main inclusive 6, exclusive 0");
        check(ft.items[ia].incl == 4 && ft.items[ia].excl == 0, "alpha inclusive 4, exclusive 0");
        check(ft.items[il].incl == 4 && ft.items[il].excl == 4, "leaf_a inclusive 4, exclusive 4");
        check(ft.items[ib].incl == 2 && ft.items[ib].excl == 2, "beta inclusive 2, exclusive 2");
    }
    check(ct.count >= 6, "call tree nodes created");
    if (ct.count > 1) {
        check(ct.nodes[0].nchildren == 1, "single root child (main)");
        int main_node = ct.nodes[0].children[0];
        check(strcmp(ct.nodes[main_node].name, "main") == 0, "root child is main");
        check(ct.nodes[main_node].nchildren == 2, "main has two callees");
        check(ct.nodes[main_node].incl == 6, "main node inclusive 6");
    }

    FoldedList fl;
    memset(&fl, 0, sizeof(FoldedList));
    check(folded_build(&ft, &sl, &fl) == 0, "folded build");
    check(fl.count == 3, "folded has 3 distinct stacks");
    int found_a3 = 0, found_rec = 0, found_beta = 0;
    for (int k = 0; k < fl.count; k++) {
        if (strcmp(fl.items[k].key, "main;alpha;leaf_a") == 0 && fl.items[k].count == 3) found_a3 = 1;
        if (strcmp(fl.items[k].key, "main;alpha;leaf_a;leaf_a") == 0 && fl.items[k].count == 1) found_rec = 1;
        if (strcmp(fl.items[k].key, "main;beta") == 0 && fl.items[k].count == 2) found_beta = 1;
    }
    check(found_a3, "folded stack main;alpha;leaf_a = 3");
    check(found_rec, "folded recursive stack = 1");
    check(found_beta, "folded stack main;beta = 2");
    check(fl.count > 0 && fl.items[0].count == 3, "folded sorted by count desc");

    SBuf txt;
    sb_init(&txt);
    render_text(&txt, &ft, &ct, total, "selftest", 0.5, 5, 10, 1, 0);
    check(txt.data != NULL && strstr(txt.data, "leaf_a") != NULL, "text report names leaf_a");
    check(txt.data != NULL && strstr(txt.data, "Incl%") != NULL, "text report has header");
    check(txt.data != NULL && strstr(txt.data, "Call tree") != NULL, "text report has call tree");
    check(txt.data != NULL && strstr(txt.data, "100.0%") != NULL, "text report shows 100.0% inclusive");
    sb_free(&txt);

    SBuf js;
    sb_init(&js);
    render_json(&js, &ft, &ct, total, "selftest", 0.5, 5);
    check(js.data != NULL && strstr(js.data, "\"samples\": 6") != NULL, "json samples field");
    check(js.data != NULL && strstr(js.data, "\"name\": \"leaf_a\"") != NULL, "json function entry");
    check(js.data != NULL && strstr(js.data, "\"call_tree\": [") != NULL, "json call tree");
    check(js.data != NULL && strstr(js.data, "\"inclusive\": 4") != NULL, "json inclusive count");
    sb_free(&js);

    char svg_path[128];
    cstr_copy(svg_path, 128, "/tmp/cprof-selftest-flame.svg");
    check(render_svg_file(&fl, total, "selftest", 0.5, 5, svg_path) == 0, "svg flame graph written");
    size_t svg_len = 0;
    char *svg = read_file_all(svg_path, &svg_len);
    check(svg != NULL && svg_len > 200, "svg file non-empty");
    if (svg != NULL) {
        check(strstr(svg, "<svg") != NULL, "svg root element");
        check(strstr(svg, "main") != NULL && strstr(svg, "leaf_a") != NULL, "svg contains frame labels");
        check(strstr(svg, "<rect") != NULL, "svg contains frame rects");
        int rects = 0;
        int bad_geom = 0;
        const char *q = svg;
        while ((q = strstr(q, "<rect")) != NULL) {
            rects++;
            double rx = 0, ry = 0, rw = 0;
            if (sscanf(q, "<rect x=\"%lf\" y=\"%lf\" width=\"%lf\"", &rx, &ry, &rw) == 3) {
                if (rx < -0.01 || rw < -0.01 || rx + rw > 1200.5) bad_geom = 1;
            }
            q += 5;
        }
        check(rects >= 6, "svg has at least 6 rects");
        check(!bad_geom, "svg frame widths fit within the canvas");
        free(svg);
    }
    unlink(svg_path);

    int iv = 0;
    check(parse_sampling_ms("5ms", &iv) == 0 && iv == 5, "sampling spec 5ms");
    check(parse_sampling_ms("250hz", &iv) == 0 && iv == 4, "sampling spec 250hz");
    check(parse_sampling_ms("0", &iv) != 0, "sampling spec rejects 0");

    char self[2048];
    if (exe_dir(self, 2048) == 0) {
        strncat(self, "/cprof", 2048 - strlen(self) - 1);
        SymTab tab;
        if (symtab_load(self, &tab) == 0) {
            int main_idx = -1;
            for (int k = 0; k < tab.count; k++) {
                if (strcmp(tab.entries[k].name, "main") == 0) { main_idx = k; break; }
            }
            check(main_idx >= 0, "own Mach-O symbol table contains main");
            if (main_idx >= 0) {
                int lookup = symtab_lookup(&tab, tab.entries[main_idx].addr + 4);
                check(lookup >= 0 && strcmp(tab.entries[lookup].name, "main") == 0,
                      "lookup resolves main + offset");
            }
            symtab_free(&tab);
        }
    }

    folded_free(&fl);
    stacklist_free(&sl);
    ct_free(&ct);
    ft_free(&ft);

    if (g_failed > 0) {
        fprintf(stderr, "cprof --selftest: %d of %d checks failed\n", g_failed, g_checks);
        return 1;
    }
    printf("cprof --selftest: %d checks passed\n", g_checks);
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

void print_usage(FILE *out) {
    fprintf(out,
            "cprof %s — sampling CPU profiler for C+ and native programs on macOS\n"
            "\n"
            "Usage:\n"
            "  cprof run [options] [--] PROGRAM [ARGS...]\n"
            "  cprof --selftest\n"
            "  cprof --version\n"
            "  cprof --help\n"
            "\n"
            "Options for `cprof run`:\n"
            "  --top N              show the top N functions in the text table (default 20)\n"
            "  --duration SECS      stop the target after SECS seconds (default: until it exits)\n"
            "  --sampling SPEC      sampling interval: 5ms (default), 10, 200hz (1..1000 ms)\n"
            "  --tree               include the aggregated call tree in the text report\n"
            "  --json               emit a JSON summary instead of the text table\n"
            "  --folded             emit folded stacks (root;...;leaf count) for flamegraph tools\n"
            "  --flamegraph FILE    write a self-contained SVG flame graph to FILE\n"
            "  --keep-samples FILE  keep the raw captured samples at FILE\n"
            "\n"
            "Environment:\n"
            "  CPROF_AGENT_LIB      path to libcprof_agent.dylib (default: next to the cprof binary)\n"
            "\n"
            "Exit status: 0 on success, 1 on runtime failure, 2 on usage errors.\n",
            CPROF_VERSION);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(stderr);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        printf("cprof %s\n", CPROF_VERSION);
        return 0;
    }
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        print_usage(stdout);
        return 0;
    }
    if (strcmp(cmd, "--selftest") == 0) {
        return cmd_selftest();
    }
    if (strcmp(cmd, "run") == 0) {
        return cmd_run(argc, argv, 2);
    }
    fprintf(stderr, "cprof: unknown command '%s'\n", cmd);
    print_usage(stderr);
    return 2;
}
