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
 * third-party dependencies. Owned data lives in C+ classes with drop()
 * destructors; dynamic buffers are the stdlib arena-backed string and vector.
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
#include "stdlib/arena.hp"
#include "stdlib/ctl/string.hp"
#include "stdlib/ctl/vector.hp"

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

static uint32_t fnv1a(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (unsigned char)*s;
        s++;
        h *= 16777619u;
    }
    return h;
}

static double pct(long part, long total) {
    if (total <= 0) return 0.0;
    return 100.0 * (double)part / (double)total;
}

/* ------------------------------------------------------------------ */
/* Mach-O symbol table (portable parser: works when cross-reading)     */
/* ------------------------------------------------------------------ */

static unsigned char g_macho_buf[MACHO_BUF_CAP];

static uint32_t rd_u32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rd_u64(const unsigned char *p) {
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}

/* ------------------------------------------------------------------ */
/* plain data classes                                                  */
/* ------------------------------------------------------------------ */

class SymEntry {
    uint64_t addr;
    char name[NAME_CAP];

    SymEntry() {
        this->addr = 0;
        this->name[0] = 0;
    }

    void drop(void) {
        this->addr = 0;
        this->name[0] = 0;
    }

    void init(uint64_t a, const char *n) {
        this->addr = a;
        cstr_copy(this->name, NAME_CAP, n);
    }
};

class Sample {
    uint64_t pcs[MAX_FRAMES];
    int n;

    Sample() { this->n = 0; }

    void drop(void) { this->n = 0; }
};

class FuncStat {
    char name[NAME_CAP];
    long incl;
    long excl;
    int next;

    FuncStat() {
        this->name[0] = 0;
        this->incl = 0;
        this->excl = 0;
        this->next = -1;
    }

    void drop(void) {
        this->name[0] = 0;
        this->incl = 0;
        this->excl = 0;
        this->next = -1;
    }
};

class TNode {
    char name[NAME_CAP];
    long incl;
    long excl;
    int first_child;
    int last_child;
    int next_sibling;

    TNode() {
        this->name[0] = 0;
        this->incl = 0;
        this->excl = 0;
        this->first_child = -1;
        this->last_child = -1;
        this->next_sibling = -1;
    }

    void drop(void) {
        this->name[0] = 0;
        this->incl = 0;
        this->excl = 0;
        this->first_child = -1;
        this->last_child = -1;
        this->next_sibling = -1;
    }
};

class IdStack {
    int ids[MAX_FRAMES];
    int n;

    IdStack() { this->n = 0; }

    void drop(void) { this->n = 0; }
};

class FoldedEntry {
    int key_off;
    long count;

    FoldedEntry() {
        this->key_off = 0;
        this->count = 0;
    }

    void drop(void) {
        this->key_off = 0;
        this->count = 0;
    }
};

class FNode {
    char name[NAME_CAP];
    long value;
    int first_child;
    int last_child;
    int next_sibling;

    FNode() {
        this->name[0] = 0;
        this->value = 0;
        this->first_child = -1;
        this->last_child = -1;
        this->next_sibling = -1;
    }

    void drop(void) {
        this->name[0] = 0;
        this->value = 0;
        this->first_child = -1;
        this->last_child = -1;
        this->next_sibling = -1;
    }
};

class RunOpts {
    int top;
    double duration;
    int interval_ms;
    int json;
    int folded;
    int tree;
    const char *flamegraph_path;
    const char *keep_samples_path;
    char **prog_argv;

    RunOpts() {
        this->top = 20;
        this->duration = 0.0;
        this->interval_ms = 5;
        this->json = 0;
        this->folded = 0;
        this->tree = 0;
        this->flamegraph_path = NULL;
        this->keep_samples_path = NULL;
        this->prog_argv = NULL;
    }

    void drop(void) {
        this->top = 0;
        this->duration = 0.0;
        this->interval_ms = 0;
        this->json = 0;
        this->folded = 0;
        this->tree = 0;
        this->flamegraph_path = NULL;
        this->keep_samples_path = NULL;
        this->prog_argv = NULL;
    }
};

/* ------------------------------------------------------------------ */
/* container classes (arena-backed stdlib containers)                  */
/* ------------------------------------------------------------------ */

class SymTab {
    vector<SymEntry, arena> entries;
    uint64_t text_vmaddr;
    uint64_t text_vmsize;
    char query_name[NAME_CAP];

    SymTab() {
        this->text_vmaddr = 0;
        this->text_vmsize = 0;
        this->query_name[0] = 0;
    }

    void drop(void) {
        this->entries.drop();
        this->text_vmaddr = 0;
        this->text_vmsize = 0;
        this->query_name[0] = 0;
    }

    int count(void) { return (int)this->entries.size(); }

    SymEntry entry(int i) { return this->entries.at((size_t)i); }

    const char *name_of(int i) {
        SymEntry e = this->entries.at((size_t)i);
        cstr_copy(this->query_name, NAME_CAP, e.name);
        return this->query_name;
    }

    void sort_entries(void) {
        size_t n = this->entries.size();
        size_t gap = n / 2;
        while (gap > 0) {
            for (size_t i = gap; i < n; i++) {
                SymEntry v = this->entries.at(i);
                size_t j = i;
                while (j >= gap) {
                    SymEntry p = this->entries.at(j - gap);
                    int before = 0;
                    if (v.addr < p.addr) before = 1;
                    else if (v.addr == p.addr && strcmp(v.name, p.name) < 0) before = 1;
                    if (!before) break;
                    this->entries.set(j, p);
                    j -= gap;
                }
                this->entries.set(j, v);
            }
            gap /= 2;
        }
    }

    void dedupe_entries(void) {
        size_t n = this->entries.size();
        size_t w = 0;
        for (size_t i = 0; i < n; i++) {
            SymEntry cur = this->entries.at(i);
            if (w > 0) {
                SymEntry prev = this->entries.at(w - 1);
                if (prev.addr == cur.addr) continue;
            }
            if (w != i) this->entries.set(w, cur);
            w++;
        }
        while (this->entries.size() > w) {
            this->entries.erase(this->entries.size() - 1);
        }
    }

    /* Returns 0 on success, -1 when the file is not a 64-bit little-endian Mach-O
     * binary or its symbol table cannot be parsed. */
    int load(const char *path) {
        this->entries.clear();
        this->text_vmaddr = 0;
        this->text_vmsize = 0;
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
                        this->text_vmaddr = rd_u64(seg + 24);
                        this->text_vmsize = rd_u64(seg + 32);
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
            if (!have_symtab || this->text_vmsize == 0 || strsize == 0) ok = 0;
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
                if (value < this->text_vmaddr) continue;
                if (value >= this->text_vmaddr + this->text_vmsize) continue;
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
                SymEntry se;
                se.init(value - this->text_vmaddr, name);
                if (this->entries.push(se) != 0) { failed = 1; break; }
            }
        }
        if (!ok || failed || this->entries.size() == 0) {
            this->drop();
            return -1;
        }
        this->sort_entries();
        this->dedupe_entries();
        return 0;
    }

    int lookup(uint64_t off) {
        if (this->entries.size() == 0) return -1;
        int lo = 0;
        int hi = (int)this->entries.size() - 1;
        int best = -1;
        while (lo <= hi) {
            int mid = lo + (hi - lo) / 2;
            SymEntry e = this->entries.at((size_t)mid);
            if (e.addr <= off) {
                best = mid;
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
        return best;
    }
};

class SampleSet {
    vector<Sample, arena> items;

    SampleSet() { }

    void drop(void) { this->items.drop(); }

    int count(void) { return (int)this->items.size(); }

    Sample item(int i) { return this->items.at((size_t)i); }

    int add(const uint64_t *pcs, int n) {
        if (n <= 0) return 0;
        Sample s;
        int m = n;
        if (m > MAX_FRAMES) m = MAX_FRAMES;
        for (int i = 0; i < m; i++) s.pcs[i] = pcs[i];
        s.n = m;
        if (this->items.push(s) != 0) return -1;
        return 0;
    }

    int load(const char *path, int *out_interval_ms) {
        this->items.clear();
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
                if (this->add(pcs, n) != 0) { fclose(f); return -1; }
            }
        }
        fclose(f);
        return 0;
    }
};

class FuncTable {
    vector<FuncStat, arena> items;
    vector<int, arena> heads;
    char query_name[NAME_CAP];

    FuncTable() { }

    int init(void) {
        this->heads.clear();
        for (int i = 0; i < FUNC_HASH_SIZE; i++) {
            if (this->heads.push(-1) != 0) {
                this->heads.drop();
                return -1;
            }
        }
        return 0;
    }

    void drop(void) {
        this->items.drop();
        this->heads.drop();
    }

    int count(void) { return (int)this->items.size(); }

    FuncStat item(int i) { return this->items.at((size_t)i); }

    const char *name_of(int i) {
        FuncStat st = this->items.at((size_t)i);
        cstr_copy(this->query_name, NAME_CAP, st.name);
        return this->query_name;
    }

    void bump_incl(int id) {
        FuncStat st = this->items.at((size_t)id);
        st.incl++;
        this->items.set((size_t)id, st);
    }

    void bump_excl(int id) {
        FuncStat st = this->items.at((size_t)id);
        st.excl++;
        this->items.set((size_t)id, st);
    }

    int find(const char *name) {
        if (this->heads.size() == 0) return -1;
        uint32_t slot = fnv1a(name) & (FUNC_HASH_SIZE - 1);
        int i = this->heads.at((size_t)slot);
        while (i >= 0) {
            FuncStat st = this->items.at((size_t)i);
            if (strcmp(st.name, name) == 0) return i;
            i = st.next;
        }
        return -1;
    }

    int get(const char *name) {
        int found = this->find(name);
        if (found >= 0) return found;
        FuncStat st;
        cstr_copy(st.name, NAME_CAP, name);
        st.incl = 0;
        st.excl = 0;
        uint32_t slot = fnv1a(st.name) & (FUNC_HASH_SIZE - 1);
        int id = (int)this->items.size();
        st.next = this->heads.at((size_t)slot);
        if (this->items.push(st) != 0) return -1;
        this->heads.set((size_t)slot, id);
        return id;
    }

    int ranks_after(int ia, int ib) {
        FuncStat x = this->items.at((size_t)ia);
        FuncStat y = this->items.at((size_t)ib);
        if (x.incl != y.incl) return x.incl < y.incl;
        if (x.excl != y.excl) return x.excl < y.excl;
        return strcmp(x.name, y.name) > 0;
    }

    void sort_order(vector<int, arena> *order) {
        size_t n = order->size();
        size_t gap = n / 2;
        while (gap > 0) {
            for (size_t i = gap; i < n; i++) {
                int v = order->at(i);
                size_t j = i;
                while (j >= gap && this->ranks_after(order->at(j - gap), v)) {
                    order->set(j, order->at(j - gap));
                    j -= gap;
                }
                order->set(j, v);
            }
            gap /= 2;
        }
    }
};

class CallTree {
    vector<TNode, arena> nodes;

    CallTree() {
        this->nodes.clear();
        TNode root;
        cstr_copy(root.name, NAME_CAP, "<root>");
        this->nodes.push(root);
    }

    int init(void) {
        this->nodes.clear();
        TNode root;
        cstr_copy(root.name, NAME_CAP, "<root>");
        if (this->nodes.push(root) != 0) return -1;
        return 0;
    }

    void drop(void) { this->nodes.drop(); }

    int count(void) { return (int)this->nodes.size(); }

    TNode node(int i) { return this->nodes.at((size_t)i); }

    void put(int i, TNode n) { this->nodes.set((size_t)i, n); }

    int first_child(int i) {
        TNode n = this->nodes.at((size_t)i);
        return n.first_child;
    }

    int next_sibling(int i) {
        TNode n = this->nodes.at((size_t)i);
        return n.next_sibling;
    }

    int child_count(int i) {
        int c = 0;
        int ch = this->first_child(i);
        while (ch >= 0) {
            c++;
            ch = this->next_sibling(ch);
        }
        return c;
    }

    int new_node(void) {
        TNode n;
        if (this->nodes.push(n) != 0) return -1;
        return (int)this->nodes.size() - 1;
    }

    int find_or_add_child(int parent, const char *name) {
        int c = this->first_child(parent);
        while (c >= 0) {
            TNode cn = this->nodes.at((size_t)c);
            if (strcmp(cn.name, name) == 0) return c;
            c = cn.next_sibling;
        }
        int id = this->new_node();
        if (id < 0) return -1;
        TNode n = this->nodes.at((size_t)id);
        cstr_copy(n.name, NAME_CAP, name);
        this->nodes.set((size_t)id, n);
        TNode p = this->nodes.at((size_t)parent);
        if (p.last_child >= 0) {
            TNode last = this->nodes.at((size_t)p.last_child);
            last.next_sibling = id;
            this->nodes.set((size_t)p.last_child, last);
        } else {
            p.first_child = id;
        }
        p.last_child = id;
        this->nodes.set((size_t)parent, p);
        return id;
    }

    int child_before(int a, int b) {
        TNode x = this->nodes.at((size_t)a);
        TNode y = this->nodes.at((size_t)b);
        if (x.incl != y.incl) return x.incl > y.incl;
        return strcmp(x.name, y.name) < 0;
    }

    void sort_children(int idx) {
        int nchild = this->child_count(idx);
        if (nchild > 1) {
            vector<int, arena> ids;
            int c = this->first_child(idx);
            while (c >= 0) {
                ids.push(c);
                TNode cn = this->nodes.at((size_t)c);
                c = cn.next_sibling;
            }
            size_t n = ids.size();
            size_t gap = n / 2;
            while (gap > 0) {
                for (size_t i = gap; i < n; i++) {
                    int v = ids.at(i);
                    size_t j = i;
                    while (j >= gap && this->child_before(v, ids.at(j - gap))) {
                        ids.set(j, ids.at(j - gap));
                        j -= gap;
                    }
                    ids.set(j, v);
                }
                gap /= 2;
            }
            TNode p = this->nodes.at((size_t)idx);
            p.first_child = ids.at(0);
            for (size_t i = 0; i < n; i++) {
                int id = ids.at(i);
                TNode cn = this->nodes.at((size_t)id);
                cn.next_sibling = (i + 1 < n) ? ids.at(i + 1) : -1;
                this->nodes.set((size_t)id, cn);
            }
            p.last_child = ids.at(n - 1);
            this->nodes.set((size_t)idx, p);
            ids.drop();
        }
        int c2 = this->first_child(idx);
        while (c2 >= 0) {
            int next = this->next_sibling(c2);
            this->sort_children(c2);
            c2 = next;
        }
    }

    void sort(void) {
        if (this->nodes.size() > 0) this->sort_children(0);
    }
};

class StackList {
    vector<IdStack, arena> items;

    StackList() { }

    void drop(void) { this->items.drop(); }

    void clear(void) { this->items.clear(); }

    int count(void) { return (int)this->items.size(); }

    IdStack item(int i) { return this->items.at((size_t)i); }

    int add(const IdStack *st) {
        if (st->n <= 0) return 0;
        if (this->items.push(*st) != 0) return -1;
        return 0;
    }
};

static int stack_count(StackList *sl) { return sl->count(); }
static IdStack stack_item(StackList *sl, int i) { return sl->item(i); }

class FoldedList {
    vector<FoldedEntry, arena> items;
    string<arena> keys;

    FoldedList() { }

    void drop(void) {
        this->items.drop();
        this->keys.drop();
    }

    int count(void) { return (int)this->items.size(); }

    const char *key_of(int i) {
        FoldedEntry e = this->items.at((size_t)i);
        return this->keys.c_str() + e.key_off;
    }

    long count_of(int i) {
        FoldedEntry e = this->items.at((size_t)i);
        return e.count;
    }

    void sort_by_key(void) {
        size_t n = this->items.size();
        size_t gap = n / 2;
        while (gap > 0) {
            for (size_t i = gap; i < n; i++) {
                FoldedEntry v = this->items.at(i);
                size_t j = i;
                while (j >= gap) {
                    FoldedEntry p = this->items.at(j - gap);
                    if (strcmp(this->keys.c_str() + v.key_off,
                               this->keys.c_str() + p.key_off) >= 0) break;
                    this->items.set(j, p);
                    j -= gap;
                }
                this->items.set(j, v);
            }
            gap /= 2;
        }
    }

    void dedupe(void) {
        size_t n = this->items.size();
        size_t w = 0;
        for (size_t i = 0; i < n; i++) {
            FoldedEntry cur = this->items.at(i);
            if (w > 0) {
                FoldedEntry prev = this->items.at(w - 1);
                if (strcmp(this->keys.c_str() + prev.key_off,
                           this->keys.c_str() + cur.key_off) == 0) {
                    prev.count += cur.count;
                    this->items.set(w - 1, prev);
                    continue;
                }
            }
            if (w != i) this->items.set(w, cur);
            w++;
        }
        while (this->items.size() > w) {
            this->items.erase(this->items.size() - 1);
        }
    }

    void sort_by_count(void) {
        size_t n = this->items.size();
        size_t gap = n / 2;
        while (gap > 0) {
            for (size_t i = gap; i < n; i++) {
                FoldedEntry v = this->items.at(i);
                size_t j = i;
                while (j >= gap) {
                    FoldedEntry p = this->items.at(j - gap);
                    int before = 0;
                    if (v.count != p.count) before = v.count > p.count;
                    else before = strcmp(this->keys.c_str() + v.key_off,
                                         this->keys.c_str() + p.key_off) < 0;
                    if (!before) break;
                    this->items.set(j, p);
                    j -= gap;
                }
                this->items.set(j, v);
            }
            gap /= 2;
        }
    }

    int build(FuncTable *ft, StackList *sl) {
        this->items.clear();
        this->keys.clear();
        string<arena> tmp = "";
        for (int i = 0; i < stack_count(sl); i++) {
            IdStack st = stack_item(sl, i);
            tmp.clear();
            for (int j = 0; j < st.n; j++) {
                int id = st.ids[j];
                if (id < 0 || id >= ft->count()) continue;
                if (tmp.len() > 0) tmp.append(";");
                tmp.append(ft->name_of(id));
            }
            if (tmp.len() == 0) continue;
            FoldedEntry e;
            e.key_off = (int)this->keys.len();
            e.count = 1;
            this->keys.append(tmp.c_str());
            this->keys.push_back('\0');
            if (this->items.push(e) != 0) return -1;
        }
        if (this->items.size() == 0) return 0;
        this->sort_by_key();
        this->dedupe();
        this->sort_by_count();
        return 0;
    }
};

class FTree {
    vector<FNode, arena> nodes;

    FTree() { }

    int init(void) {
        this->nodes.clear();
        return this->new_node("<root>");
    }

    void drop(void) { this->nodes.drop(); }

    int count(void) { return (int)this->nodes.size(); }

    FNode node(int i) { return this->nodes.at((size_t)i); }

    void put(int i, FNode n) { this->nodes.set((size_t)i, n); }

    int first_child(int i) {
        FNode n = this->nodes.at((size_t)i);
        return n.first_child;
    }

    int next_sibling(int i) {
        FNode n = this->nodes.at((size_t)i);
        return n.next_sibling;
    }

    int child_count(int i) {
        int c = 0;
        int ch = this->first_child(i);
        while (ch >= 0) {
            c++;
            ch = this->next_sibling(ch);
        }
        return c;
    }

    int new_node(const char *name) {
        FNode n;
        cstr_copy(n.name, NAME_CAP, name);
        if (this->nodes.push(n) != 0) return -1;
        return (int)this->nodes.size() - 1;
    }

    int insert(const char *folded_key, long count) {
        int cur = 0;
        const char *p = folded_key;
        while (*p) {
            const char *semi = strchr(p, ';');
            size_t len = semi != NULL ? (size_t)(semi - p) : strlen(p);
            char part[NAME_CAP];
            if (len >= NAME_CAP) len = NAME_CAP - 1;
            memcpy(part, p, len);
            part[len] = 0;
            FNode n = this->nodes.at((size_t)cur);
            int found = -1;
            int c = n.first_child;
            while (c >= 0) {
                FNode cn = this->nodes.at((size_t)c);
                if (strcmp(cn.name, part) == 0) {
                    found = c;
                    break;
                }
                c = cn.next_sibling;
            }
            if (found < 0) {
                found = this->new_node(part);
                if (found < 0) return -1;
                n = this->nodes.at((size_t)cur);
                FNode fn = this->nodes.at((size_t)found);
                fn.next_sibling = -1;
                if (n.last_child >= 0) {
                    FNode last = this->nodes.at((size_t)n.last_child);
                    last.next_sibling = found;
                    this->nodes.set((size_t)n.last_child, last);
                } else {
                    n.first_child = found;
                }
                n.last_child = found;
                this->nodes.set((size_t)cur, n);
                this->nodes.set((size_t)found, fn);
            }
            FNode tn = this->nodes.at((size_t)found);
            tn.value += count;
            this->nodes.set((size_t)found, tn);
            cur = found;
            if (semi == NULL) break;
            p = semi + 1;
        }
        return 0;
    }

    int child_before(int a, int b) {
        FNode x = this->nodes.at((size_t)a);
        FNode y = this->nodes.at((size_t)b);
        if (x.value != y.value) return x.value > y.value;
        return strcmp(x.name, y.name) < 0;
    }

    void sort_children(int idx) {
        int nchild = this->child_count(idx);
        if (nchild > 1) {
            vector<int, arena> ids;
            int c = this->first_child(idx);
            while (c >= 0) {
                ids.push(c);
                FNode cn = this->nodes.at((size_t)c);
                c = cn.next_sibling;
            }
            size_t n = ids.size();
            size_t gap = n / 2;
            while (gap > 0) {
                for (size_t i = gap; i < n; i++) {
                    int v = ids.at(i);
                    size_t j = i;
                    while (j >= gap && this->child_before(v, ids.at(j - gap))) {
                        ids.set(j, ids.at(j - gap));
                        j -= gap;
                    }
                    ids.set(j, v);
                }
                gap /= 2;
            }
            FNode p = this->nodes.at((size_t)idx);
            p.first_child = ids.at(0);
            for (size_t i = 0; i < n; i++) {
                int id = ids.at(i);
                FNode cn = this->nodes.at((size_t)id);
                cn.next_sibling = (i + 1 < n) ? ids.at(i + 1) : -1;
                this->nodes.set((size_t)id, cn);
            }
            p.last_child = ids.at(n - 1);
            this->nodes.set((size_t)idx, p);
            ids.drop();
        }
    }

    void sort_all_children(void) {
        for (int i = 0; i < this->count(); i++) this->sort_children(i);
    }
};

class FlameLayout {
    FTree *tree;
    vector<double, arena> x;
    vector<double, arena> w;
    vector<int, arena> depth;
    int max_depth;

    FlameLayout() {
        this->tree = (FTree *)0;
        this->max_depth = 0;
    }

    void drop(void) {
        this->x.drop();
        this->w.drop();
        this->depth.drop();
        this->tree = (FTree *)0;
        this->max_depth = 0;
    }

    int init(FTree *t, int n) {
        this->tree = t;
        this->max_depth = 0;
        this->x.clear();
        this->w.clear();
        this->depth.clear();
        for (int i = 0; i < n; i++) {
            if (this->x.push(0.0) != 0) return -1;
            if (this->w.push(0.0) != 0) return -1;
            if (this->depth.push(0) != 0) return -1;
        }
        return 0;
    }

    double at_x(int i) { return this->x.at((size_t)i); }
    double at_w(int i) { return this->w.at((size_t)i); }
    int at_depth(int i) { return this->depth.at((size_t)i); }

    void assign(int idx, double px, double pw, int d) {
        FNode n = this->tree->node(idx);
        this->x.set((size_t)idx, px);
        this->w.set((size_t)idx, pw);
        this->depth.set((size_t)idx, d);
        if (d > this->max_depth) this->max_depth = d;
        double cursor = px;
        long total = n.value > 0 ? n.value : 1;
        int c = n.first_child;
        while (c >= 0) {
            FNode cn = this->tree->node(c);
            double cw = pw * (double)cn.value / (double)total;
            this->assign(c, cursor, cw, d + 1);
            cursor += cw;
            c = this->tree->next_sibling(c);
        }
    }
};

/* ------------------------------------------------------------------ */
/* output helpers over the arena-backed C+ string                      */
/* ------------------------------------------------------------------ */

static void out_append_n(string<arena> *b, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) b->push_back(s[i]);
}

static void out_append(string<arena> *b, const char *s) { b->append(s); }

static void out_appendf(string<arena> *b, const char *fmt, ...) {
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, 2048, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= 2048) n = 2047;
    out_append_n(b, tmp, (size_t)n);
}

/* Convert raw leaf-first PC samples into root-to-leaf function-id stacks. */
static int symbolise_samples(SampleSet *ss, SymTab *tab, FuncTable *ft,
                             StackList *out) {
    out->clear();
    for (int i = 0; i < ss->count(); i++) {
        Sample s = ss->item(i);
        IdStack st;
        st.n = 0;
        for (int j = s.n - 1; j >= 0; j--) {
            int si = tab->lookup(s.pcs[j]);
            if (si < 0) continue;
            int fid = ft->get(tab->name_of(si));
            if (fid < 0) return -1;
            if (st.n < MAX_FRAMES) {
                /* collapse direct recursion repeats adjacent in the stack */
                if (st.n > 0 && st.ids[st.n - 1] == fid) continue;
                st.ids[st.n++] = fid;
            }
        }
        if (st.n == 0) continue;
        if (out->add(&st) != 0) return -1;
    }
    return 0;
}

static long agg_ingest(FuncTable *ft, CallTree *ct, StackList *sl) {
    long total = 0;
    int seen[MAX_FRAMES];
    for (int i = 0; i < sl->count(); i++) {
        IdStack st = sl->item(i);
        if (st.n <= 0) continue;
        total++;
        int nseen = 0;
        for (int j = 0; j < st.n; j++) {
            int id = st.ids[j];
            if (id < 0 || id >= ft->count()) continue;
            int dup = 0;
            for (int k = 0; k < nseen; k++) {
                if (seen[k] == id) { dup = 1; break; }
            }
            if (!dup && nseen < MAX_FRAMES) {
                seen[nseen++] = id;
                ft->bump_incl(id);
            }
        }
        int leaf = st.ids[st.n - 1];
        if (leaf >= 0 && leaf < ft->count()) ft->bump_excl(leaf);
        if (ct != NULL) {
            int cur = 0;
            for (int j = 0; j < st.n; j++) {
                int id = st.ids[j];
                if (id < 0 || id >= ft->count()) continue;
                int child = ct->find_or_add_child(cur, ft->name_of(id));
                if (child < 0) break;
                cur = child;
                TNode n = ct->node(cur);
                n.incl++;
                ct->put(cur, n);
            }
            if (cur != 0) {
                TNode n = ct->node(cur);
                n.excl++;
                ct->put(cur, n);
            }
        }
    }
    return total;
}

/* ------------------------------------------------------------------ */
/* text report                                                         */
/* ------------------------------------------------------------------ */

static void append_calltree(string<arena> *b, CallTree *ct, int idx, int depth,
                            long total, int max_children) {
    TNode n = ct->node(idx);
    if (idx != 0) {
        for (int i = 0; i < depth; i++) out_append(b, "  ");
        out_appendf(b, "%s (%.1f%%, %ld)\n", n.name, pct(n.incl, total), n.incl);
    }
    int nchild = ct->child_count(idx);
    int limit = nchild;
    if (max_children > 0 && nchild > max_children) limit = max_children;
    int c = n.first_child;
    for (int i = 0; i < limit && c >= 0; i++) {
        int next = ct->next_sibling(c);
        append_calltree(b, ct, c, depth + 1, total, max_children);
        c = next;
    }
    if (limit < nchild) {
        for (int i = 0; i < depth + 1; i++) out_append(b, "  ");
        out_appendf(b, "... %d more callees\n", nchild - limit);
    }
}

static void render_text(string<arena> *b, FuncTable *ft, CallTree *ct,
                        long total, const char *program, double duration_s,
                        int interval_ms, int top, int show_tree, int timed_out) {
    out_appendf(b, "cprof %s — sampling CPU profile\n", CPROF_VERSION);
    out_appendf(b, "Program:   %s\n", program);
    out_appendf(b, "Duration:  %.3f s%s   Samples: %ld   Interval: %d ms (%.0f Hz)\n",
                duration_s, timed_out ? " (stopped by --duration)" : "", total, interval_ms,
                interval_ms > 0 ? 1000.0 / (double)interval_ms : 0.0);
    int shown = top;
    if (shown > ft->count()) shown = ft->count();
    out_appendf(b, "\nFunctions (top %d of %d, sorted by inclusive time):\n", shown, ft->count());
    out_append(b, "  Function                      Incl%    Incl   Self%    Self\n");
    out_append(b, "  ------------------------------------------------------------------\n");
    if (ft->count() > 0) {
        vector<int, arena> order;
        for (int i = 0; i < ft->count(); i++) order.push(i);
        ft->sort_order(&order);
        for (int r = 0; r < shown; r++) {
            FuncStat st = ft->item(order.at((size_t)r));
            char name[29];
            cstr_copy(name, 29, st.name);
            out_appendf(b, "  %-28s %6.1f%% %6ld  %5.1f%% %5ld\n", name,
                        pct(st.incl, total), st.incl, pct(st.excl, total), st.excl);
        }
        order.drop();
    }
    if (show_tree && ct != NULL) {
        out_append(b, "\nCall tree (inclusive samples):\n");
        if (ct->count() > 0) {
            int c = ct->first_child(0);
            while (c >= 0) {
                int next = ct->next_sibling(c);
                append_calltree(b, ct, c, 1, total, 12);
                c = next;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* JSON report                                                         */
/* ------------------------------------------------------------------ */

static void json_escape(string<arena> *b, const char *s) {
    for (size_t i = 0; s[i] != 0; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': out_append(b, "\\\""); break;
            case '\\': out_append(b, "\\\\"); break;
            case '\n': out_append(b, "\\n"); break;
            case '\r': out_append(b, "\\r"); break;
            case '\t': out_append(b, "\\t"); break;
            default:
                if (c < 0x20) out_appendf(b, "\\u%04x", (unsigned)c);
                else b->push_back((char)c);
                break;
        }
    }
}

static void append_tree_json(string<arena> *b, CallTree *ct, int idx, long total) {
    TNode n = ct->node(idx);
    out_append(b, "{");
    out_append(b, "\"name\":\"");
    json_escape(b, n.name);
    out_appendf(b, "\",\"inclusive\":%ld,\"exclusive\":%ld,\"inclusive_pct\":%.2f,\"children\":[",
                n.incl, n.excl, pct(n.incl, total));
    int c = n.first_child;
    int i = 0;
    while (c >= 0) {
        if (i > 0) out_append(b, ",");
        append_tree_json(b, ct, c, total);
        c = ct->next_sibling(c);
        i++;
    }
    out_append(b, "]}");
}

static void render_json(string<arena> *b, FuncTable *ft, CallTree *ct,
                        long total, const char *program, double duration_s,
                        int interval_ms) {
    out_append(b, "{\n");
    out_append(b, "  \"tool\": \"cprof\",\n");
    out_appendf(b, "  \"version\": \"%s\",\n", CPROF_VERSION);
    out_append(b, "  \"program\": \"");
    json_escape(b, program);
    out_append(b, "\",\n");
    out_appendf(b, "  \"duration_s\": %.4f,\n", duration_s);
    out_appendf(b, "  \"interval_ms\": %d,\n", interval_ms);
    out_appendf(b, "  \"samples\": %ld,\n", total);
    out_append(b, "  \"functions\": [\n");
    if (ft->count() > 0) {
        vector<int, arena> order;
        for (int i = 0; i < ft->count(); i++) order.push(i);
        ft->sort_order(&order);
        for (int r = 0; r < ft->count(); r++) {
            FuncStat st = ft->item(order.at((size_t)r));
            out_append(b, "    {\"name\": \"");
            json_escape(b, st.name);
            out_appendf(b,
                        "\", \"inclusive\": %ld, \"exclusive\": %ld, "
                        "\"inclusive_pct\": %.2f, \"exclusive_pct\": %.2f}%s\n",
                        st.incl, st.excl, pct(st.incl, total),
                        pct(st.excl, total), r + 1 < ft->count() ? "," : "");
        }
        order.drop();
    }
    out_append(b, "  ],\n");
    out_append(b, "  \"call_tree\": [");
    if (ct != NULL && ct->count() > 0) {
        int c = ct->first_child(0);
        int i = 0;
        while (c >= 0) {
            if (i > 0) out_append(b, ",");
            append_tree_json(b, ct, c, total);
            c = ct->next_sibling(c);
            i++;
        }
    }
    out_append(b, "]\n}\n");
}

static void xml_escape(string<arena> *b, const char *s) {
    for (size_t i = 0; s[i] != 0; i++) {
        char c = s[i];
        if (c == '&') out_append(b, "&amp;");
        else if (c == '<') out_append(b, "&lt;");
        else if (c == '>') out_append(b, "&gt;");
        else if (c == '"') out_append(b, "&quot;");
        else if (c == '\'') out_append(b, "&#39;");
        else b->push_back(c);
    }
}

static void frame_colour(const char *name, char out[8]) {
    uint32_t h = fnv1a(name);
    int r = 205 + (int)(h % 50);
    int g = 105 + (int)((h >> 8) % 125);
    int bl = 55 + (int)((h >> 16) % 115);
    snprintf(out, 8, "#%02x%02x%02x", r, g, bl);
}

/* Returns 0 on success; writes the SVG document to out_path. */
static int render_svg_file(FoldedList *fl, long total, const char *program,
                           double duration_s, int interval_ms, const char *out_path) {
    FTree tree;
    if (tree.init() < 0) return -1;
    for (int i = 0; i < fl->count(); i++) {
        if (tree.insert(fl->key_of(i), fl->count_of(i)) != 0) {
            tree.drop();
            return -1;
        }
    }
    long root_sum = 0;
    int rc = tree.first_child(0);
    while (rc >= 0) {
        FNode cn = tree.node(rc);
        root_sum += cn.value;
        rc = cn.next_sibling;
    }
    FNode root = tree.node(0);
    root.value = root_sum;
    tree.put(0, root);
    tree.sort_all_children();

    FlameLayout fl_lay;
    int node_count = tree.count();
    if (fl_lay.init(&tree, node_count) != 0) {
        fl_lay.drop();
        tree.drop();
        return -1;
    }
    const double W = 1200.0;
    const double ML = 10.0, MR = 10.0, MT = 54.0, MB = 30.0, FH = 20.0;
    fl_lay.assign(0, ML, W - ML - MR, 0);
    double H = MT + MB + (double)fl_lay.max_depth * FH;
    if (H < 120.0) H = 120.0;

    string<arena> b = "";
    out_appendf(&b, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    out_appendf(&b, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.0f\" height=\"%.0f\" "
                    "viewBox=\"0 0 %.0f %.0f\" font-family=\"-apple-system, Helvetica, Arial, sans-serif\">\n",
                W, H, W, H);
    out_append(&b, "<rect x=\"0\" y=\"0\" width=\"100%\" height=\"100%\" fill=\"#10131a\"/>\n");
    out_appendf(&b, "<text x=\"12\" y=\"24\" fill=\"#e6edf3\" font-size=\"16\" font-weight=\"600\">cprof flame graph — ");
    xml_escape(&b, program);
    out_append(&b, "</text>\n");
    out_appendf(&b, "<text x=\"12\" y=\"43\" fill=\"#8b93a7\" font-size=\"12\">%ld samples · %d ms interval · %.3f s · widths proportional to inclusive samples</text>\n",
                total, interval_ms, duration_s);
    for (int i = 1; i < tree.count(); i++) {
        FNode n = tree.node(i);
        if (n.value <= 0) continue;
        double fx = fl_lay.at_x(i);
        double fw = fl_lay.at_w(i);
        if (fw < 0.4) continue;
        int fdep = fl_lay.at_depth(i);
        double y = MT + (double)(fl_lay.max_depth - fdep) * FH;
        char fill[8];
        frame_colour(n.name, fill);
        out_appendf(&b, "<g><title>");
        xml_escape(&b, n.name);
        out_appendf(&b, " — %ld samples (%.1f%%)</title>", n.value, pct(n.value, total));
        out_appendf(&b, "<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.1f\" fill=\"%s\" stroke=\"#10131a\" stroke-width=\"1\"/>",
                    fx, y, fw, FH - 1.0, fill);
        if (fw > 26.0) {
            int max_chars = (int)((fw - 6.0) / 6.2);
            if (max_chars >= 1) {
                char label[NAME_CAP];
                cstr_copy(label, NAME_CAP, n.name);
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
                out_appendf(&b, "<text x=\"%.2f\" y=\"%.2f\" fill=\"#10131a\" font-size=\"11\">",
                            fx + 4.0, y + 14.0);
                xml_escape(&b, label);
                out_append(&b, "</text>");
            }
        }
        out_append(&b, "</g>\n");
    }
    out_append(&b, "</svg>\n");

    FILE *f = fopen(out_path, "wb");
    if (f == NULL) { b.drop(); fl_lay.drop(); tree.drop(); return -1; }
    size_t wrote = fwrite(b.c_str(), 1, b.len(), f);
    int bad = (wrote != b.len()) || ferror(f);
    fclose(f);
    b.drop();
    fl_lay.drop();
    tree.drop();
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

static int cmd_run(int argc, char **argv, int start) {
    RunOpts o;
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
    int file_interval = o.interval_ms;
    if (ss.load(tmpl, &file_interval) != 0) {
        fprintf(stderr, "cprof: could not read captured samples\n");
        unlink(tmpl);
        return 1;
    }
    unlink(tmpl);
    if (file_interval >= 1 && file_interval <= 1000) o.interval_ms = file_interval;

    if (ss.count() == 0) {
        fprintf(stderr, "cprof: no samples captured — the target exited before the first sample, or it has no code in its main executable\n");
        ss.drop();
        return 1;
    }

    char prog_path[2048];
    resolve_program_path(o.prog_argv[0], prog_path, 2048);
    SymTab tab;
    if (tab.load(prog_path) != 0) {
        fprintf(stderr, "cprof: %s is not a symbolised 64-bit Mach-O binary; cannot symbolise samples (use an unstripped executable)\n", prog_path);
        ss.drop();
        return 1;
    }

    FuncTable ft;
    if (ft.init() != 0) {
        fprintf(stderr, "cprof: out of memory\n");
        tab.drop();
        ss.drop();
        return 1;
    }
    StackList sl;
    if (symbolise_samples(&ss, &tab, &ft, &sl) != 0) {
        fprintf(stderr, "cprof: out of memory\n");
        tab.drop();
        ss.drop();
        ft.drop();
        return 1;
    }
    CallTree ct;
    if (ct.count() < 1) {
        fprintf(stderr, "cprof: out of memory\n");
        tab.drop();
        ss.drop();
        ft.drop();
        sl.drop();
        return 1;
    }
    long total = agg_ingest(&ft, &ct, &sl);
    ct.sort();

    FoldedList fl;
    if (fl.build(&ft, &sl) != 0) {
        fprintf(stderr, "cprof: out of memory\n");
        tab.drop();
        ss.drop();
        ft.drop();
        sl.drop();
        ct.drop();
        return 1;
    }

    int rc = 0;
    string<arena> out = "";
    if (o.json) {
        render_json(&out, &ft, &ct, total, o.prog_argv[0], duration_s, o.interval_ms);
    } else if (o.folded) {
        for (int k = 0; k < fl.count(); k++) {
            out_appendf(&out, "%s %ld\n", fl.key_of(k), fl.count_of(k));
        }
    } else {
        render_text(&out, &ft, &ct, total, o.prog_argv[0], duration_s, o.interval_ms,
                    o.top, o.tree, timed_out);
    }
    size_t sent = fwrite(out.c_str(), 1, out.len(), stdout);
    (void)sent;
    fflush(stdout);
    out.drop();

    if (o.flamegraph_path != NULL) {
        if (render_svg_file(&fl, total, o.prog_argv[0], duration_s, o.interval_ms,
                            o.flamegraph_path) != 0) {
            fprintf(stderr, "cprof: could not write flame graph to %s\n", o.flamegraph_path);
            rc = 1;
        } else if (o.json || o.folded) {
            fprintf(stderr, "cprof: wrote flame graph to %s\n", o.flamegraph_path);
        }
    }

    fl.drop();
    ct.drop();
    sl.drop();
    ft.drop();
    tab.drop();
    ss.drop();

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
        int id = ft->get(names[i]);
        if (id < 0) return -1;
        st.ids[st.n++] = id;
    }
    return sl->add(&st);
}

static int cmd_selftest(void) {
    g_checks = 0;
    g_failed = 0;
    FuncTable ft;
    CallTree ct;
    StackList sl;
    if (ft.init() != 0 || ct.init() != 0) {
        fprintf(stderr, "cprof --selftest: out of memory\n");
        return 1;
    }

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
    ct.sort();
    check(total == 6, "total samples = 6");

    int im = ft.find("main");
    int ia = ft.find("alpha");
    int il = ft.find("leaf_a");
    int ib = ft.find("beta");
    check(im >= 0 && ia >= 0 && il >= 0 && ib >= 0, "all four synthetic functions registered");
    check(ft.count() == 4, "function table has 4 entries");
    if (im >= 0 && ia >= 0 && il >= 0 && ib >= 0) {
        FuncStat sm = ft.item(im);
        FuncStat sa = ft.item(ia);
        FuncStat slf = ft.item(il);
        FuncStat sb = ft.item(ib);
        check(sm.incl == 6 && sm.excl == 0, "main inclusive 6, exclusive 0");
        check(sa.incl == 4 && sa.excl == 0, "alpha inclusive 4, exclusive 0");
        check(slf.incl == 4 && slf.excl == 4, "leaf_a inclusive 4, exclusive 4");
        check(sb.incl == 2 && sb.excl == 2, "beta inclusive 2, exclusive 2");
    }
    check(ct.count() >= 6, "call tree nodes created");
    if (ct.count() > 1) {
        check(ct.child_count(0) == 1, "single root child (main)");
        int main_node = ct.first_child(0);
        TNode mn = ct.node(main_node);
        check(strcmp(mn.name, "main") == 0, "root child is main");
        check(ct.child_count(main_node) == 2, "main has two callees");
        check(mn.incl == 6, "main node inclusive 6");
    }

    FoldedList fl;
    check(fl.build(&ft, &sl) == 0, "folded build");
    check(fl.count() == 3, "folded has 3 distinct stacks");
    int found_a3 = 0, found_rec = 0, found_beta = 0;
    for (int k = 0; k < fl.count(); k++) {
        if (strcmp(fl.key_of(k), "main;alpha;leaf_a") == 0 && fl.count_of(k) == 3) found_a3 = 1;
        if (strcmp(fl.key_of(k), "main;alpha;leaf_a;leaf_a") == 0 && fl.count_of(k) == 1) found_rec = 1;
        if (strcmp(fl.key_of(k), "main;beta") == 0 && fl.count_of(k) == 2) found_beta = 1;
    }
    check(found_a3, "folded stack main;alpha;leaf_a = 3");
    check(found_rec, "folded recursive stack = 1");
    check(found_beta, "folded stack main;beta = 2");
    check(fl.count() > 0 && fl.count_of(0) == 3, "folded sorted by count desc");

    string<arena> txt = "";
    render_text(&txt, &ft, &ct, total, "selftest", 0.5, 5, 10, 1, 0);
    check(strstr(txt.c_str(), "leaf_a") != NULL, "text report names leaf_a");
    check(strstr(txt.c_str(), "Incl%") != NULL, "text report has header");
    check(strstr(txt.c_str(), "Call tree") != NULL, "text report has call tree");
    check(strstr(txt.c_str(), "100.0%") != NULL, "text report shows 100.0% inclusive");
    txt.drop();

    string<arena> js = "";
    render_json(&js, &ft, &ct, total, "selftest", 0.5, 5);
    check(strstr(js.c_str(), "\"samples\": 6") != NULL, "json samples field");
    check(strstr(js.c_str(), "\"name\": \"leaf_a\"") != NULL, "json function entry");
    check(strstr(js.c_str(), "\"call_tree\": [") != NULL, "json call tree");
    check(strstr(js.c_str(), "\"inclusive\": 4") != NULL, "json inclusive count");
    js.drop();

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
        if (tab.load(self) == 0) {
            int main_idx = -1;
            for (int k = 0; k < tab.count(); k++) {
                SymEntry e = tab.entry(k);
                if (strcmp(e.name, "main") == 0) { main_idx = k; break; }
            }
            check(main_idx >= 0, "own Mach-O symbol table contains main");
            if (main_idx >= 0) {
                SymEntry me = tab.entry(main_idx);
                int lookup = tab.lookup(me.addr + 4);
                int lookup_ok = 0;
                if (lookup >= 0) {
                    SymEntry le = tab.entry(lookup);
                    lookup_ok = (strcmp(le.name, "main") == 0);
                }
                check(lookup_ok, "lookup resolves main + offset");
            }
            tab.drop();
        }
    }

    fl.drop();
    sl.drop();
    ct.drop();
    ft.drop();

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
