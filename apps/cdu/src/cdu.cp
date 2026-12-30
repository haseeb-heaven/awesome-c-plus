/* bdu — a du / dua / dust-style disk usage analyzer written in C+.
 *
 * Implements the non-interactive core of Blood's bdu (0.1.3): GNU du line
 * output, ranked views, JSON summary, hardlink deduplication, symlink and
 * filesystem policies.  There is no interactive TUI and no ncdu import/export.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/attr.h>
#include <sys/vnode.h>
#endif
#include "cli_common.hp"

#define BDU_VERSION "0.1.3"

typedef struct bdu_entry {
    char *path;
    unsigned long long own_apparent;
    unsigned long long own_disk;
    unsigned long long apparent;
    unsigned long long disk;
    unsigned long long inodes;
    unsigned long long sep_bytes;
    unsigned long long items;
    long long mtime;
    int is_dir;
    int is_symlink;
    int depth;
    int parent;
} bdu_entry;

class EntryTable {
    bdu_entry *items;
    size_t count;
    size_t cap;
    char *arena;
    size_t arena_len;
    size_t arena_cap;

    void init(void) {
        this->items = (bdu_entry *)0;
        this->count = 0;
        this->cap = 0;
        this->arena = (char *)0;
        this->arena_len = 0;
        this->arena_cap = 0;
    }

    size_t size(void) { return this->count; }

    bdu_entry *at(size_t index) {
        if (index >= this->count)
            index = this->count > 0u ? this->count - 1u : 0u;
        return &this->items[index];
    }

    int push(const char *path, int parent, int depth, int is_dir, int is_symlink,
             unsigned long long apparent, unsigned long long disk,
             unsigned long long inodes, long long mtime) {
        bdu_entry *e;
        char *copy;
        size_t n;
        if (this->count >= this->cap) {
            size_t next = this->cap == 0 ? (size_t)256 : this->cap * 2u;
            void *grown = cplus_realloc(this->items, next * sizeof(bdu_entry));
            if (grown == (void *)0)
                return -1;
            this->items = (bdu_entry *)grown;
            this->cap = next;
        }
        n = strlen(path);
        if (this->arena_len + n + 1u > this->arena_cap) {
            size_t next = this->arena_cap == 0u ? (size_t)65536 : this->arena_cap;
            void *grown;
            while (next < this->arena_len + n + 1u)
                next *= 2u;
            grown = cplus_realloc(this->arena, next);
            if (grown == (void *)0)
                return -1;
            this->arena = (char *)grown;
            this->arena_cap = next;
        }
        copy = this->arena + this->arena_len;
        memcpy(copy, path, n + 1u);
        this->arena_len += n + 1u;
        e = &this->items[this->count];
        e->path = copy;
        e->own_apparent = apparent;
        e->own_disk = disk;
        e->apparent = apparent;
        e->disk = disk;
        e->inodes = inodes;
        e->sep_bytes = apparent;
        e->items = is_dir ? 0u : 1u;
        e->mtime = mtime;
        e->is_dir = is_dir;
        e->is_symlink = is_symlink;
        e->depth = depth;
        e->parent = parent;
        this->count++;
        return (int)(this->count - 1u);
    }

    void drop(void) {
        if (this->items != (bdu_entry *)0)
            cplus_release(this->items);
        if (this->arena != (char *)0)
            cplus_release(this->arena);
        this->items = (bdu_entry *)0;
        this->arena = (char *)0;
        this->count = 0;
        this->cap = 0;
        this->arena_len = 0;
        this->arena_cap = 0;
    }
};

typedef struct bdu_inode_slot {
    unsigned long long dev;
    unsigned long long ino;
    int used;
} bdu_inode_slot;

static int bdu_scanner_kernfs(const char *path) {
    return strcmp(path, "/proc") == 0 || strcmp(path, "/sys") == 0 ||
           strcmp(path, "/dev") == 0;
}

static size_t bdu_inode_hash(unsigned long long dev, unsigned long long ino,
                             size_t mask) {
    unsigned long long h =
        dev * 1099511628211ull ^ ino * 1469598103934665603ull;
    return (size_t)(h & (unsigned long long)mask);
}

class InodeSet {
    bdu_inode_slot *slots;
    size_t cap;
    size_t count;

    void init(void) {
        this->slots = (bdu_inode_slot *)0;
        this->cap = 0;
        this->count = 0;
    }

    int grow(void) {
        size_t new_cap = this->cap == 0 ? (size_t)512 : this->cap * 2u;
        bdu_inode_slot *fresh =
            (bdu_inode_slot *)cplus_alloc_array(new_cap, sizeof(bdu_inode_slot));
        size_t i;
        if (fresh == (bdu_inode_slot *)0)
            return -1;
        memset(fresh, 0, new_cap * sizeof(bdu_inode_slot));
        for (i = 0; i < this->cap; i++) {
            if (this->slots[i].used) {
                size_t pos = bdu_inode_hash(this->slots[i].dev,
                                            this->slots[i].ino, new_cap - 1u);
                while (fresh[pos].used)
                    pos = (pos + 1u) & (new_cap - 1u);
                fresh[pos] = this->slots[i];
            }
        }
        if (this->slots != (bdu_inode_slot *)0)
            cplus_release(this->slots);
        this->slots = fresh;
        this->cap = new_cap;
        return 0;
    }

    int add(unsigned long long dev, unsigned long long ino) {
        size_t pos;
        if (this->count * 2u >= this->cap) {
            if (this->grow() != 0)
                return -1;
        }
        pos = bdu_inode_hash(dev, ino, this->cap - 1u);
        while (this->slots[pos].used) {
            if (this->slots[pos].dev == dev && this->slots[pos].ino == ino)
                return 0;
            pos = (pos + 1u) & (this->cap - 1u);
        }
        this->slots[pos].used = 1;
        this->slots[pos].dev = dev;
        this->slots[pos].ino = ino;
        this->count++;
        return 1;
    }

    void drop(void) {
        if (this->slots != (bdu_inode_slot *)0)
            cplus_release(this->slots);
        this->slots = (bdu_inode_slot *)0;
        this->cap = 0;
        this->count = 0;
    }
};

class BduOptions {
    int apparent;
    int block_bytes;
    int human;
    int si;
    int summarize;
    int total;
    int separate_dirs;
    int inodes_mode;
    int time_mode;
    int count_links;
    int follow;
    int one_fs;
    int exclude_caches;
    int exclude_kernfs;
    int json_mode;
    int flat_mode;
    int paths_only;
    int print0;
    int min_bytes_set;
    int threshold_set;
    int top_set;
    int max_depth_set;
    int block_size_set;
    int block_k;
    int block_m;
    int block_b;
    int sort_mode;
    int read_only;
    int no_tui;
    unsigned long long min_bytes;
    int threshold_sign;
    unsigned long long threshold_value;
    unsigned long long top;
    unsigned long long max_depth;
    unsigned long long block_size;
    unsigned long threads;
    StrVec paths;
    StrVec excludes;

    BduOptions(void) {
        this->apparent = 0;
        this->block_bytes = 0;
        this->human = 0;
        this->si = 0;
        this->summarize = 0;
        this->total = 0;
        this->separate_dirs = 0;
        this->inodes_mode = 0;
        this->time_mode = 0;
        this->count_links = 0;
        this->follow = 0;
        this->one_fs = 0;
        this->exclude_caches = 0;
        this->exclude_kernfs = 0;
        this->json_mode = 0;
        this->flat_mode = 0;
        this->paths_only = 0;
        this->print0 = 0;
        this->min_bytes_set = 0;
        this->threshold_set = 0;
        this->top_set = 0;
        this->max_depth_set = 0;
        this->block_size_set = 0;
        this->block_k = 0;
        this->block_m = 0;
        this->block_b = 0;
        this->sort_mode = 0;
        this->read_only = 0;
        this->no_tui = 0;
        this->min_bytes = 0;
        this->threshold_sign = 0;
        this->threshold_value = 0;
        this->top = 20;
        this->max_depth = 0;
        this->block_size = 1024;
        this->threads = 0;
        this->paths.init();
        this->excludes.init();
    }

    int chosen_apparent(void) { return this->apparent || this->block_b; }
    void drop(void) {
        this->paths.drop();
        this->excludes.drop();
    }
};

static void bdu_usage(FILE *out) {
    fprintf(out,
            "bdu %s (C+ port) - disk usage analyzer\n\n"
            "usage: bdu [OPTIONS] [PATH...]\n\n"
            "      --top N              show top N entries (default 20)\n"
            "      --json               emit a compact structured JSON summary\n"
            "      --flat               single ranked list of dirs and files\n"
            "      --paths-only         print matching paths only, largest first\n"
            "  -0, --print0             NUL-delimited paths (implies --paths-only)\n"
            "  -d, --max-depth N        limit output depth to N levels\n"
            "      --min-bytes SIZE     only show entries >= SIZE\n"
            "  -t, --threshold SIZE     only print entries >= SIZE (<= |SIZE| if negative)\n"
            "  -a, --apparent           apparent file sizes instead of disk blocks\n"
            "  -s, --summarize          print one total line per path\n"
            "  -c, --total              add a grand total line\n"
            "  -h, --human-readable     human sizes\n"
            "      --si                 decimal SI units in human output\n"
            "  -b                       apparent bytes, block size 1\n"
            "  -k                       print 1K blocks\n"
            "  -m                       print 1M blocks\n"
            "  -B, --block-size SIZE    scale sizes by SIZE\n"
            "  -S, --separate-dirs      omit subdirectory sizes from dir rows\n"
            "      --inodes             list inode counts instead of bytes\n"
            "      --time               show newest modification time\n"
            "  -l, --count-links        count every hard link instead of once\n"
            "  -H, --dereference-args   follow symlink operands\n"
            "  -L, --dereference        follow symlinks everywhere\n"
            "  -P, --no-dereference     do not follow symlinks (default)\n"
            "  -x, --one-file-system    do not cross filesystem boundaries\n"
            "  -E, --exclude GLOB       exclude entries matching GLOB\n"
            "      --exclude-caches     skip directories with CACHEDIR.TAG\n"
            "      --exclude-kernfs     skip /proc, /sys and /dev\n"
            "      --sort size|name|count  ranked order\n"
            "  -j, --threads N          accepted; this port scans sequentially\n"
            "  -r, --read-only          accepted (no interactive delete exists)\n"
            "      --no-tui             accepted (non-interactive only)\n"
            "      --help               this text\n"
            "  -V, --version            print version\n\n"
            "Not supported (exit 2): --tree, --by-ext, -o/--export-json,\n"
            "-f/--import-file, and the interactive TUI.\n",
            BDU_VERSION);
}

static int bdu_parse_threshold(const char *text, int *sign,
                               unsigned long long *value) {
    const char *p = text;
    int s = 0;
    if (*p == '+') {
        p++;
    } else if (*p == '-') {
        s = -1;
        p++;
    }
    if (cli_parse_size(p, value) != 0)
        return -1;
    *sign = s;
    return 0;
}

class BduScanner {
    BduOptions *opts;
    EntryTable entries;
    InodeSet inodes;
    unsigned long file_count;
    unsigned long symlink_count;
    unsigned long dir_count;
    unsigned long error_count;
    long long scan_ms;
    int failed;
    dev_t *anc_dev;
    ino_t *anc_ino;
    size_t anc_cap;

    BduScanner(void) {
        this->opts = (BduOptions *)0;
        this->entries.init();
        this->inodes.init();
        this->file_count = 0;
        this->symlink_count = 0;
        this->dir_count = 0;
        this->error_count = 0;
        this->scan_ms = 0;
        this->failed = 0;
        this->anc_dev = (dev_t *)0;
        this->anc_ino = (ino_t *)0;
        this->anc_cap = 0;
    }

    int anc_reserve(size_t need) {
        size_t next;
        dev_t *nd;
        ino_t *ni;
        size_t i;
        if (need <= this->anc_cap)
            return 0;
        next = this->anc_cap == 0u ? (size_t)64 : this->anc_cap;
        while (next < need) {
            if (next > ((size_t)-1) / 2u)
                return -1;
            next *= 2u;
        }
        nd = (dev_t *)cplus_alloc_array(next, sizeof(dev_t));
        ni = (ino_t *)cplus_alloc_array(next, sizeof(ino_t));
        if (nd == (dev_t *)0 || ni == (ino_t *)0) {
            if (nd != (dev_t *)0)
                cplus_release(nd);
            if (ni != (ino_t *)0)
                cplus_release(ni);
            return -1;
        }
        memset(nd, 0, next * sizeof(dev_t));
        memset(ni, 0, next * sizeof(ino_t));
        for (i = 0; i < this->anc_cap; i++) {
            nd[i] = this->anc_dev[i];
            ni[i] = this->anc_ino[i];
        }
        if (this->anc_dev != (dev_t *)0)
            cplus_release(this->anc_dev);
        if (this->anc_ino != (ino_t *)0)
            cplus_release(this->anc_ino);
        this->anc_dev = nd;
        this->anc_ino = ni;
        this->anc_cap = next;
        return 0;
    }

    void set_options(BduOptions *o) { this->opts = o; }
    EntryTable *table(void) { return &this->entries; }
    long long elapsed_ms(void) { return this->scan_ms; }
    unsigned long errors(void) { return this->error_count; }
    int did_fail(void) { return this->failed; }
    void drop(void) {
        this->entries.drop();
        this->inodes.drop();
        if (this->anc_dev != (dev_t *)0)
            cplus_release(this->anc_dev);
        if (this->anc_ino != (ino_t *)0)
            cplus_release(this->anc_ino);
        this->anc_dev = (dev_t *)0;
        this->anc_ino = (ino_t *)0;
        this->anc_cap = 0;
    }

    int excluded(const char *name, const char *path) {
        int i;
        for (i = 0; i < (int)this->opts->excludes.size(); i++) {
            const char *pat = this->opts->excludes.at(i);
            if (cli_glob_match(pat, name, 0) || cli_glob_match(pat, path, 0))
                return 1;
        }
        return 0;
    }

    int has_cache_tag(const char *dir) {
        static const char signature[] =
            "Signature: 8a477f597d28d172789f06886806bc55";
        char tag[PATH_MAX];
        char head[64];
        struct stat st = {0};
        FILE *fp;
        size_t got;
        if (cli_join_path(dir, "CACHEDIR.TAG", tag, sizeof(tag)) != 0)
            return 0;
        if (lstat(tag, &st) != 0)
            return 0;
        if (!S_ISREG(st.st_mode))
            return 0;
        fp = fopen(tag, "rb");
        if (fp == (FILE *)0)
            return 0;
        got = fread(head, 1, sizeof(head) - 1u, fp);
        fclose(fp);
        head[got] = '\0';
        return got >= 43u && strncmp(head, signature, 43u) == 0;
    }

    void scan_dir(const char *dirpath, int parent, int depth, dev_t root_dev,
                  int anc_count) {
        DIR *d = opendir(dirpath);
        struct dirent *ent;
        int dfd;
        if (d == (DIR *)0) {
            cli_perror_path("bdu", dirpath);
            this->error_count++;
            return;
        }
        dfd = dirfd(d);
        while ((ent = readdir(d)) != (struct dirent *)0) {
            const char *name = ent->d_name;
            char child[PATH_MAX];
            struct stat lst = {0};
            struct stat st = {0};
            int is_link = 0;
            int is_dir = 0;
            int have_type = 0;
            int need_stat = 0;
            int idx = -1;
            unsigned long long app = 0;
            unsigned long long disk = 0;
            unsigned long long ino_count = 1;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
                continue;
            if (cli_join_path(dirpath, name, child, sizeof(child)) != 0)
                continue;
#if defined(DT_DIR) && defined(DT_REG) && defined(DT_LNK)
            if (ent->d_type == DT_DIR) {
                have_type = 1;
                is_dir = 1;
            } else if (ent->d_type == DT_REG) {
                have_type = 1;
            } else if (ent->d_type == DT_LNK) {
                have_type = 1;
                is_link = 1;
            }
#endif
            need_stat = !have_type || is_link || !is_dir ||
                        (is_dir && (!this->opts->chosen_apparent() ||
                                    this->opts->time_mode ||
                                    this->opts->one_fs ||
                                    this->opts->exclude_caches ||
                                    this->opts->follow == 2));
            if (need_stat) {
                if (fstatat(dfd, name, &lst, AT_SYMLINK_NOFOLLOW) != 0) {
                    cli_perror_path("bdu", child);
                    this->error_count++;
                    continue;
                }
                is_link = S_ISLNK(lst.st_mode) ? 1 : 0;
                if (is_link && this->opts->follow == 2) {
                    if (fstatat(dfd, name, &st, 0) != 0) {
                        cli_perror_path("bdu", child);
                        this->error_count++;
                        continue;
                    }
                } else {
                    st = lst;
                }
                is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
            } else {
                st.st_mode = is_dir ? (mode_t)S_IFDIR : (mode_t)S_IFREG;
                lst = st;
            }
            if (this->excluded(name, child))
                continue;
            if (is_dir) {
                int j;
                int cycle = 0;
                if (this->opts->exclude_kernfs && bdu_scanner_kernfs(child))
                    continue;
                if (this->opts->one_fs && st.st_dev != root_dev)
                    continue;
                if (this->opts->exclude_caches && this->has_cache_tag(child))
                    continue;
                if (this->opts->follow == 2) {
                    for (j = 0; j < anc_count; j++) {
                        if (this->anc_dev[j] == st.st_dev &&
                            this->anc_ino[j] == st.st_ino) {
                            cycle = 1;
                            break;
                        }
                    }
                    if (cycle)
                        continue;
                }
            }
            app = is_dir ? 0ull : (unsigned long long)st.st_size;
            disk = (unsigned long long)st.st_blocks * 512ull;
            if (!is_dir && !this->opts->count_links) {
                int fresh = this->inodes.add((unsigned long long)st.st_dev,
                                             (unsigned long long)st.st_ino);
                if (fresh == 0) {
                    app = 0;
                    disk = 0;
                    ino_count = 0;
                }
            }
            idx = this->entries.push(child, parent, depth, is_dir, is_link, app,
                                     disk, ino_count, (long long)st.st_mtime);
            if (idx < 0) {
                this->failed = 1;
                continue;
            }
            if (is_dir) {
                this->dir_count++;
                if (this->opts->follow == 2) {
                    if (this->anc_reserve((size_t)anc_count + 1u) != 0) {
                        this->failed = 1;
                    } else {
                        this->anc_dev[anc_count] = st.st_dev;
                        this->anc_ino[anc_count] = st.st_ino;
                        this->scan_dir(child, idx, depth + 1, root_dev,
                                       anc_count + 1);
                    }
                } else {
                    this->scan_dir(child, idx, depth + 1, root_dev,
                                   anc_count);
                }
            } else if (is_link) {
                this->symlink_count++;
            } else {
                this->file_count++;
            }
        }
        closedir(d);
    }

    int scan_operand(const char *path) {
        struct stat lst = {0};
        struct stat st = {0};
        int is_link = 0;
        int is_dir = 0;
        int idx = -1;
        unsigned long long app = 0;
        unsigned long long disk = 0;
        unsigned long long ino_count = 1;
        if (lstat(path, &lst) != 0) {
            cli_perror_path("bdu", path);
            this->error_count++;
            this->failed = 1;
            return -1;
        }
        is_link = S_ISLNK(lst.st_mode) ? 1 : 0;
        if (is_link && this->opts->follow >= 1) {
            if (stat(path, &st) != 0) {
                cli_perror_path("bdu", path);
                this->error_count++;
                this->failed = 1;
                return -1;
            }
        } else {
            st = lst;
        }
        is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
        app = is_dir ? 0ull : (unsigned long long)st.st_size;
        disk = (unsigned long long)st.st_blocks * 512ull;
        {
            int skip_tree = 0;
            if (is_dir && this->opts->exclude_caches &&
                this->has_cache_tag(path)) {
                app = 0;
                disk = 0;
                skip_tree = 1;
            }
            if (skip_tree) {
                idx = this->entries.push(path, -1, 0, is_dir, is_link, app,
                                         disk, 1, (long long)st.st_mtime);
                if (idx < 0) {
                    this->failed = 1;
                    return -1;
                }
                this->dir_count++;
                return idx;
            }
        }
        if (!is_dir && !this->opts->count_links) {
            int fresh = this->inodes.add((unsigned long long)st.st_dev,
                                         (unsigned long long)st.st_ino);
            if (fresh == 0) {
                app = 0;
                disk = 0;
                ino_count = 0;
            }
        }
        idx = this->entries.push(path, -1, 0, is_dir, is_link, app, disk,
                                 ino_count, (long long)st.st_mtime);
        if (idx < 0) {
            this->failed = 1;
            return -1;
        }
        if (is_dir) {
            this->dir_count++;
            if (this->anc_reserve(1u) != 0) {
                this->failed = 1;
            } else {
                this->anc_dev[0] = st.st_dev;
                this->anc_ino[0] = st.st_ino;
                this->scan_dir(path, idx, 1, st.st_dev, 1);
            }
        } else if (is_link) {
            this->symlink_count++;
        } else {
            this->file_count++;
        }
        return idx;
    }

    void finalize(void) {
        size_t n = this->entries.size();
        size_t i;
        for (i = n; i > 1u; i--) {
            bdu_entry *e = this->entries.at(i - 1u);
            bdu_entry *p;
            if (e->parent < 0)
                continue;
            p = this->entries.at((size_t)e->parent);
            p->apparent += e->apparent;
            p->disk += e->disk;
            p->inodes += e->inodes;
            p->items += e->items;
            if (e->mtime > p->mtime)
                p->mtime = e->mtime;
        }
        for (i = 0; i < n; i++) {
            bdu_entry *e = this->entries.at(i);
            if (e->is_dir)
                e->sep_bytes = e->own_apparent;
        }
        for (i = 1; i < n; i++) {
            bdu_entry *e = this->entries.at(i);
            bdu_entry *p;
            if (e->parent < 0)
                continue;
            p = this->entries.at((size_t)e->parent);
            if (!e->is_dir)
                p->sep_bytes += e->own_apparent;
        }
    }

    void run(void) {
        size_t i;
        time_t start = time((time_t *)0);
        for (i = 0; i < this->opts->paths.size(); i++)
            (void)this->scan_operand(this->opts->paths.at(i));
        this->finalize();
        this->scan_ms = (long long)(time((time_t *)0) - start) * 1000ll;
    }
};

static unsigned long long bdu_entry_value(BduOptions *o, bdu_entry *e) {
    return o->chosen_apparent() ? e->apparent : e->disk;
}

static void bdu_human_gnu(unsigned long long bytes, int si, char *out,
                          size_t cap) {
    double value = (double)bytes;
    double base = si ? 1000.0 : 1024.0;
    static const char *units = "KMGTPE";
    int unit = -1;
    char suffix = 'K';
    while (value >= base && unit < 5) {
        value /= base;
        unit++;
    }
    if (unit < 0) {
        snprintf(out, cap, "%llu", bytes);
        return;
    }
    if (unit == 0)
        suffix = 'K';
    else if (unit == 1)
        suffix = 'M';
    else if (unit == 2)
        suffix = 'G';
    else if (unit == 3)
        suffix = 'T';
    else if (unit == 4)
        suffix = 'P';
    else
        suffix = 'E';
    (void)units;
    if (value < 10.0)
        snprintf(out, cap, "%.1f%c", value, suffix);
    else
        snprintf(out, cap, "%.0f%c", value, suffix);
}

static void bdu_json_string(FILE *out, const char *text) {
    const char *p;
    fputc('"', out);
    for (p = text; *p != '\0'; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"')
            fputs("\\\"", out);
        else if (c == '\\')
            fputs("\\\\", out);
        else if (c == '\n')
            fputs("\\n", out);
        else if (c == '\r')
            fputs("\\r", out);
        else if (c == '\t')
            fputs("\\t", out);
        else if (c < 0x20u)
            fprintf(out, "\\u%04x", (unsigned)c);
        else
            fputc((int)c, out);
    }
    fputc('"', out);
}

static int bdu_compare_indices(BduOptions *o, bdu_entry *a, bdu_entry *b) {
    if (o->sort_mode == 1)
        return strcmp(a->path, b->path);
    if (o->sort_mode == 2) {
        if (a->items > b->items)
            return -1;
        if (a->items < b->items)
            return 1;
    } else {
        unsigned long long av = bdu_entry_value(o, a);
        unsigned long long bv = bdu_entry_value(o, b);
        if (av > bv)
            return -1;
        if (av < bv)
            return 1;
    }
    return strcmp(a->path, b->path);
}

static void bdu_merge_sort(BduOptions *o, EntryTable *t, SizeVec *idx,
                           SizeVec *tmp, size_t lo, size_t hi) {
    size_t mid;
    size_t i;
    size_t j;
    size_t k;
    if (hi - lo <= 1u)
        return;
    mid = lo + (hi - lo) / 2u;
    bdu_merge_sort(o, t, idx, tmp, lo, mid);
    bdu_merge_sort(o, t, idx, tmp, mid, hi);
    i = lo;
    j = mid;
    k = lo;
    while (i < mid && j < hi) {
        if (bdu_compare_indices(o, t->at(idx->at(i)), t->at(idx->at(j))) <= 0)
            tmp->set(k++, idx->at(i++));
        else
            tmp->set(k++, idx->at(j++));
    }
    while (i < mid)
        tmp->set(k++, idx->at(i++));
    while (j < hi)
        tmp->set(k++, idx->at(j++));
    for (i = lo; i < hi; i++)
        idx->set(i, tmp->at(i));
}

static int bdu_prepare_indices(BduOptions *o, EntryTable *t, SizeVec *idx,
                               SizeVec *tmp) {
    size_t n = t->size();
    size_t i;
    idx->init();
    tmp->init();
    for (i = 0; i < n; i++) {
        if (idx->push(i) != 0 || tmp->push((size_t)0) != 0)
            return -1;
    }
    bdu_merge_sort(o, t, idx, tmp, 0, n);
    return 0;
}

static unsigned long long bdu_total_roots(BduOptions *o, EntryTable *t) {
    size_t i;
    unsigned long long total = 0;
    for (i = 0; i < t->size(); i++) {
        bdu_entry *e = t->at(i);
        if (e->depth == 0)
            total += bdu_entry_value(o, e);
    }
    return total;
}

static void bdu_print_pct_bar(unsigned long long value,
                              unsigned long long total) {
    double pct = 0.0;
    int filled = 0;
    int i;
    if (total > 0u)
        pct = ((double)value * 100.0) / (double)total;
    filled = (int)((pct * 12.0) / 100.0);
    printf("  %.1f%%  [", pct);
    for (i = 0; i < 12; i++) {
        if (i < filled)
            fputs("\xe2\x96\x88", stdout);
        else
            fputc(' ', stdout);
    }
    fputc(']', stdout);
}

static int bdu_passes_filters(BduOptions *o, bdu_entry *e,
                              unsigned long long value) {
    if (e->depth == 0 && e->is_dir)
        return 0;
    if (o->max_depth_set && (unsigned long long)e->depth > o->max_depth)
        return 0;
    if (o->min_bytes_set && value < o->min_bytes)
        return 0;
    if (o->threshold_set) {
        if (o->threshold_sign < 0) {
            if (value > o->threshold_value)
                return 0;
        } else if (value < o->threshold_value) {
            return 0;
        }
    }
    return 1;
}

static void bdu_print_ranked_line(BduOptions *o, bdu_entry *e,
                                  unsigned long long total) {
    unsigned long long value = bdu_entry_value(o, e);
    char human[64];
    cli_human_iec(value, human, sizeof(human));
    printf("  %10s  ", human);
    bdu_print_pct_bar(value, total);
    printf("  %s%s", e->path, e->is_dir ? "/" : "");
    if (e->is_dir)
        printf(" (%llu)", e->items);
    fputc('\n', stdout);
}

static void bdu_print_ranked(BduOptions *o, BduScanner *s) {
    EntryTable *t = s->table();
    SizeVec idx = SizeVec();
    SizeVec tmp = SizeVec();
    size_t n = t->size();
    size_t i;
    unsigned long long total = bdu_total_roots(o, t);
    unsigned long long top_limit;
    size_t printed = 0;
    char human[64];
    if (n == 0u)
        return;
    if (bdu_prepare_indices(o, t, &idx, &tmp) != 0)
        return;
    if (o->top_set)
        top_limit = o->top;
    else if (o->paths_only || o->print0)
        top_limit = 0;
    else
        top_limit = 20;
    if (o->paths_only || o->print0) {
        for (i = 0; i < n; i++) {
            bdu_entry *e = t->at(idx.at(i));
            unsigned long long value = bdu_entry_value(o, e);
            if (!bdu_passes_filters(o, e, value))
                continue;
            {
                size_t n = strlen(e->path);
                size_t wrote = fwrite(e->path, 1, n, stdout);
                if (wrote != n)
                    break;
            }
            if (o->print0)
                fputc('\0', stdout);
            else
                fputc('\n', stdout);
            printed++;
            if (top_limit > 0u && printed >= top_limit)
                break;
        }
        return;
    }
    for (i = 0; i < t->size(); i++) {
        bdu_entry *root = t->at(i);
        if (root->depth != 0)
            continue;
        cli_human_iec(bdu_entry_value(o, root), human, sizeof(human));
        {
            char disk_h[64];
            cli_human_iec(root->disk, disk_h, sizeof(disk_h));
            if (o->chosen_apparent())
                printf("bdu: %s  total=%s (apparent; disk=%s)  files=%lu "
                       "symlinks=%lu dirs=%lu errors=%lu scan=%lldms\n",
                       root->path, human, disk_h, s->file_count,
                       s->symlink_count, s->dir_count, s->errors(),
                       s->elapsed_ms());
            else
                printf("bdu: %s  total=%s (disk)  files=%lu symlinks=%lu "
                       "dirs=%lu errors=%lu scan=%lldms\n",
                       root->path, human, s->file_count, s->symlink_count,
                       s->dir_count, s->errors(), s->elapsed_ms());
        }
    }
    if (o->flat_mode) {
        printf("\nTop entries:\n");
        for (i = 0; i < n; i++) {
            bdu_entry *e = t->at(idx.at(i));
            unsigned long long value = bdu_entry_value(o, e);
            if (!bdu_passes_filters(o, e, value))
                continue;
            bdu_print_ranked_line(o, e, total);
            printed++;
            if (top_limit > 0u && printed >= top_limit)
                break;
        }
        return;
    }
    printf("\nLargest directories:\n");
    for (i = 0; i < n; i++) {
        bdu_entry *e = t->at(idx.at(i));
        unsigned long long value = bdu_entry_value(o, e);
        if (!e->is_dir || !bdu_passes_filters(o, e, value))
            continue;
        bdu_print_ranked_line(o, e, total);
        printed++;
        if (top_limit > 0u && printed >= top_limit)
            break;
    }
    printed = 0;
    printf("\nLargest files:\n");
    for (i = 0; i < n; i++) {
        bdu_entry *e = t->at(idx.at(i));
        unsigned long long value = bdu_entry_value(o, e);
        if (e->is_dir || e->is_symlink || !bdu_passes_filters(o, e, value))
            continue;
        bdu_print_ranked_line(o, e, total);
        printed++;
        if (top_limit > 0u && printed >= top_limit)
            break;
    }
    printed = 0;
    {
        size_t start_printed = 0;
        int heading = 0;
        for (i = 0; i < n; i++) {
            bdu_entry *e = t->at(idx.at(i));
            unsigned long long value = bdu_entry_value(o, e);
            if (!e->is_symlink || !bdu_passes_filters(o, e, value))
                continue;
            if (!heading) {
                printf("\nLargest symlinks:\n");
                heading = 1;
            }
            bdu_print_ranked_line(o, e, total);
            printed++;
            if (top_limit > 0u && printed >= top_limit)
                break;
        }
        (void)start_printed;
    }
}

static void bdu_print_json(BduOptions *o, BduScanner *s) {
    EntryTable *t = s->table();
    SizeVec idx = SizeVec();
    SizeVec tmp = SizeVec();
    size_t n = t->size();
    size_t i;
    unsigned long long total = bdu_total_roots(o, t);
    unsigned long long top_limit = o->top_set ? o->top : 20u;
    size_t printed = 0;
    size_t total_entries = 0;
    size_t dirs_printed = 0;
    size_t files_printed = 0;
    if (bdu_prepare_indices(o, t, &idx, &tmp) != 0)
        return;
    for (i = 0; i < t->size(); i++) {
        if (t->at(i)->depth != 0)
            total_entries++;
    }
    printf("{\"root\":");
    {
        int have_root = 0;
        for (i = 0; i < t->size(); i++) {
            bdu_entry *r = t->at(i);
            if (r->depth == 0) {
                bdu_json_string(stdout, r->path);
                have_root = 1;
                break;
            }
        }
        if (!have_root)
            printf("null");
    }
    if (t->size() > 0u) {
        bdu_entry *root = t->at(0);
        printf(",\"total_bytes\":%llu,\"disk_bytes\":%llu,"
               "\"apparent_bytes\":%llu",
               bdu_entry_value(o, root), root->disk, root->apparent);
    } else {
        printf(",\"total_bytes\":0,\"disk_bytes\":0,\"apparent_bytes\":0");
    }
    printf(",\"file_count\":%lu,\"symlink_count\":%lu,\"dir_count\":%lu,"
           "\"error_count\":%lu,\"scan_ms\":%lld,\"top_dirs\":[",
           s->file_count, s->symlink_count, s->dir_count, s->errors(),
           s->elapsed_ms());
    for (i = 0; i < n; i++) {
        bdu_entry *e = t->at(idx.at(i));
        unsigned long long value = bdu_entry_value(o, e);
        const char *slash = strrchr(e->path, '/');
        const char *name = slash != (const char *)0 ? slash + 1 : e->path;
        double pct = total > 0u
                         ? ((double)value * 100.0) / (double)total
                         : 0.0;
        if (!e->is_dir || e->depth == 0)
            continue;
        if (dirs_printed > 0u)
            fputc(',', stdout);
        printf("{\"path\":");
        bdu_json_string(stdout, e->path);
        printf(",\"name\":");
        bdu_json_string(stdout, name);
        printf(",\"kind\":\"dir\",\"bytes\":%llu,\"disk_bytes\":%llu,"
               "\"apparent_bytes\":%llu,\"share_pct\":%.2f,\"items\":%llu,"
               "\"depth\":%d}",
               value, e->disk, e->apparent, pct, e->items, e->depth);
        dirs_printed++;
        if (top_limit > 0u && dirs_printed >= top_limit)
            break;
    }
    printf("],\"top_files\":[");
    for (i = 0; i < n; i++) {
        bdu_entry *e = t->at(idx.at(i));
        unsigned long long value = bdu_entry_value(o, e);
        const char *slash = strrchr(e->path, '/');
        const char *name = slash != (const char *)0 ? slash + 1 : e->path;
        double pct = total > 0u
                         ? ((double)value * 100.0) / (double)total
                         : 0.0;
        if (e->is_dir || e->depth == 0)
            continue;
        if (files_printed > 0u)
            fputc(',', stdout);
        printf("{\"path\":");
        bdu_json_string(stdout, e->path);
        printf(",\"name\":");
        bdu_json_string(stdout, name);
        printf(",\"kind\":\"%s\",\"bytes\":%llu,\"disk_bytes\":%llu,"
               "\"apparent_bytes\":%llu,\"share_pct\":%.2f,\"items\":%llu,"
               "\"depth\":%d}",
               e->is_symlink ? "symlink" : "file", value, e->disk,
               e->apparent, pct, e->items, e->depth);
        files_printed++;
        if (top_limit > 0u && files_printed >= top_limit)
            break;
    }
    printf("],\"entries\":[");
    for (i = 0; i < n; i++) {
        bdu_entry *e = t->at(idx.at(i));
        unsigned long long value = bdu_entry_value(o, e);
        const char *slash = strrchr(e->path, '/');
        const char *name = slash != (const char *)0 ? slash + 1 : e->path;
        double pct = total > 0u
                         ? ((double)value * 100.0) / (double)total
                         : 0.0;
        if (e->depth == 0)
            continue;
        if (printed > 0u)
            fputc(',', stdout);
        printf("{\"path\":");
        bdu_json_string(stdout, e->path);
        printf(",\"name\":");
        bdu_json_string(stdout, name);
        printf(",\"kind\":\"%s\",\"bytes\":%llu,\"disk_bytes\":%llu,"
               "\"apparent_bytes\":%llu,\"share_pct\":%.2f,\"items\":%llu,"
               "\"depth\":%d}",
               e->is_dir ? "dir" : (e->is_symlink ? "symlink" : "file"), value,
               e->disk, e->apparent, pct, e->items, e->depth);
        printed++;
        if (top_limit > 0u && printed >= top_limit)
            break;
    }
    printf("],\"total_entries\":%lu,\"truncated\":%s}\n",
           (unsigned long)total_entries,
           total_entries > printed ? "true" : "false");
}

static int bdu_is_gnu_mode(BduOptions *o) {
    if (o->json_mode || o->paths_only || o->print0 || o->flat_mode)
        return 0;
    return o->summarize || o->total || o->block_k || o->block_m ||
           o->block_b || o->block_size_set || o->separate_dirs ||
           o->inodes_mode || o->time_mode;
}

static unsigned long long bdu_ceildiv(unsigned long long value,
                                      unsigned long long unit) {
    if (unit <= 1ull)
        return value;
    return value / unit + (value % unit != 0ull ? 1ull : 0ull);
}

static void bdu_print_gnu(BduOptions *o, BduScanner *s) {
    EntryTable *t = s->table();
    size_t i;
    unsigned long long total_value = 0;
    unsigned long long block_size = 1024;
    if (o->block_b)
        block_size = 1;
    else if (o->block_k)
        block_size = 1024;
    else if (o->block_m)
        block_size = 1024ull * 1024ull;
    else if (o->block_size_set)
        block_size = o->block_size;
    for (i = 0; i < t->size(); i++) {
        bdu_entry *e = t->at(i);
        char value_buf[64];
        unsigned long long value;
        if (o->summarize && e->depth != 0)
            continue;
        if (e->depth > 0 && !e->is_dir)
            continue;
        if (o->max_depth_set && (unsigned long long)e->depth > o->max_depth)
            continue;
        if (o->inodes_mode)
            value = e->inodes;
        else if (o->separate_dirs && e->is_dir)
            value = o->chosen_apparent() ? e->sep_bytes
                                         : ((e->own_disk / 512ull) * 512ull);
        else
            value = bdu_entry_value(o, e);
        if (o->threshold_set) {
            if (o->threshold_sign < 0) {
                if (value > o->threshold_value)
                    continue;
            } else if (value < o->threshold_value) {
                continue;
            }
        }
        if (o->min_bytes_set && value < o->min_bytes)
            continue;
        if (o->human) {
            bdu_human_gnu(value, o->si, value_buf, sizeof(value_buf));
        } else if (o->inodes_mode) {
            snprintf(value_buf, sizeof(value_buf), "%llu", value);
        } else {
            unsigned long long blocks = bdu_ceildiv(value, block_size);
            snprintf(value_buf, sizeof(value_buf), "%llu", blocks);
        }
        if (o->time_mode) {
            time_t secs = (time_t)e->mtime;
            struct tm tmv = {0};
            char timebuf[32];
            localtime_r(&secs, &tmv);
            strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M", &tmv);
            printf("%s\t", timebuf);
        }
        printf("%s\t%s\n", value_buf, e->path);
        if (e->depth == 0)
            total_value += value;
    }
    if (o->total) {
        char value_buf[64];
        if (o->human)
            bdu_human_gnu(total_value, o->si, value_buf, sizeof(value_buf));
        else if (o->inodes_mode)
            snprintf(value_buf, sizeof(value_buf), "%llu", total_value);
        else {
            unsigned long long blocks = bdu_ceildiv(total_value, block_size);
            snprintf(value_buf, sizeof(value_buf), "%llu", blocks);
        }
        printf("%s\ttotal\n", value_buf);
    }
}


/* ---------- fast parallel summary (du -s) path ---------- */

#if defined(__APPLE__)
typedef struct __attribute__((aligned(4))) bdu_bulk_ent {
    u_int32_t length;
    u_int32_t returned_bits[5];
    attrreference_t name;
    dev_t devid;
    fsobj_type_t objtype;
    uint64_t fileid;
    off_t allocsize;
    off_t datalength;
} bdu_bulk_ent;

static void bdu_bulk_attrs(struct attrlist *alist) {
    memset(alist, 0, sizeof(*alist));
    alist->bitmapcount = ATTR_BIT_MAP_COUNT;
    alist->commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_NAME |
                        ATTR_CMN_DEVID | ATTR_CMN_OBJTYPE |
                        ATTR_CMN_FILEID;
    alist->fileattr = ATTR_FILE_ALLOCSIZE | ATTR_FILE_DATALENGTH;
}
#endif



class FastSum {
    unsigned long long app;
    unsigned long long disk;
    unsigned long long inodes;
    unsigned long long sep;
    unsigned long long files;
    unsigned long long symlinks;
    unsigned long long dirs;
    unsigned long long errors;

    void zero(void) {
        this->app = 0;
        this->disk = 0;
        this->inodes = 0;
        this->sep = 0;
        this->files = 0;
        this->symlinks = 0;
        this->dirs = 0;
        this->errors = 0;
    }

    void merge(const FastSum *src) {
        this->app += src->app;
        this->disk += src->disk;
        this->inodes += src->inodes;
        this->files += src->files;
        this->symlinks += src->symlinks;
        this->dirs += src->dirs;
        this->errors += src->errors;
    }
};

class FastCtx {
    BduOptions *opts;
    InodeSet *inodes;
    pthread_mutex_t lock;
};

class FastTask {
    FastCtx *ctx;
    char **paths;
    FastSum *sums;
    size_t count;
    size_t *next;
};

static int bdu_fast_excluded(BduOptions *o, const char *name, const char *path) {
    int i;
    for (i = 0; i < (int)o->excludes.size(); i++) {
        const char *pat = o->excludes.at(i);
        if (cli_glob_match(pat, name, 0) || cli_glob_match(pat, path, 0))
            return 1;
    }
    return 0;
}

static void bdu_fast_scan_dir(FastCtx *ctx, const char *dirpath,
                              FastSum *out);

static void bdu_fast_add_file(FastCtx *ctx, const struct stat *lst,
                              FastSum *out, int is_link, int add_sep) {
    unsigned long long app = (unsigned long long)lst->st_size;
    unsigned long long disk = (unsigned long long)lst->st_blocks * 512ull;
    unsigned long long ino_count = 1;
    if (!is_link && !ctx->opts->count_links) {
        int fresh;
        pthread_mutex_lock(&ctx->lock);
        fresh = ctx->inodes->add((unsigned long long)lst->st_dev,
                                 (unsigned long long)lst->st_ino);
        pthread_mutex_unlock(&ctx->lock);
        if (fresh == 0) {
            app = 0;
            disk = 0;
            ino_count = 0;
        }
    }
    out->app += app;
    out->disk += disk;
    out->inodes += ino_count;
    if (add_sep)
        out->sep += app;
    if (is_link)
        out->symlinks++;
    else
        out->files++;
}

static void bdu_fast_scan_dir(FastCtx *ctx, const char *dirpath,
                              FastSum *out) {
    DIR *d = opendir(dirpath);
    int dfd;
    out->zero();
    out->inodes = 1;
    out->dirs = 1;
    if (d == (DIR *)0) {
        cli_perror_path("bdu", dirpath);
        out->errors++;
        return;
    }
    dfd = dirfd(d);
#if defined(__APPLE__)
    {
        struct attrlist alist;
        char bulkbuf[65536] __attribute__((aligned(8)));
        bdu_bulk_attrs(&alist);
        for (;;) {
            int n = getattrlistbulk(dfd, &alist, bulkbuf, sizeof(bulkbuf), 0);
            int i;
            char *p;
            if (n <= 0)
                break;
            p = bulkbuf;
            for (i = 0; i < n; i++) {
                bdu_bulk_ent *be = (bdu_bulk_ent *)p;
                const char *name = (const char *)&be->name +
                                   be->name.attr_dataoffset;
                char child[PATH_MAX];
                int is_dir = be->objtype == VDIR ? 1 : 0;
                int is_link = be->objtype == VLNK ? 1 : 0;
                p += be->length;
                if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
                    continue;
                if (cli_join_path(dirpath, name, child, sizeof(child)) != 0)
                    continue;
                if (bdu_fast_excluded(ctx->opts, name, child))
                    continue;
                if (is_dir) {
                    FastSum sub;
                    bdu_fast_scan_dir(ctx, child, &sub);
                    out->merge(&sub);
                } else if (be->objtype == VREG || is_link) {
                    struct stat lst = {0};
                    lst.st_dev = be->devid;
                    lst.st_ino = (ino_t)be->fileid;
                    lst.st_size = (off_t)be->datalength;
                    lst.st_blocks = (blkcnt_t)(be->allocsize / 512);
                    bdu_fast_add_file(ctx, &lst, out, is_link, 1);
                } else {
                    struct stat lst = {0};
                    if (fstatat(dfd, name, &lst, AT_SYMLINK_NOFOLLOW) != 0) {
                        cli_perror_path("bdu", child);
                        out->errors++;
                        continue;
                    }
                    if (S_ISDIR(lst.st_mode)) {
                        FastSum sub;
                        bdu_fast_scan_dir(ctx, child, &sub);
                        out->merge(&sub);
                    } else {
                        bdu_fast_add_file(ctx, &lst, out,
                                          S_ISLNK(lst.st_mode) ? 1 : 0, 1);
                    }
                }
            }
        }
    }
#else
    {
        struct dirent *ent;
        while ((ent = readdir(d)) != (struct dirent *)0) {
            const char *name = ent->d_name;
            char child[PATH_MAX];
            struct stat lst = {0};
            int is_dir = 0;
            int is_link = 0;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
                continue;
            if (cli_join_path(dirpath, name, child, sizeof(child)) != 0)
                continue;
            if (bdu_fast_excluded(ctx->opts, name, child))
                continue;
#if defined(DT_DIR) && defined(DT_REG) && defined(DT_LNK)
            if (ent->d_type == DT_DIR)
                is_dir = 1;
            else if (ent->d_type == DT_LNK)
                is_link = 1;
#endif
            if (!is_dir) {
                if (fstatat(dfd, name, &lst, AT_SYMLINK_NOFOLLOW) != 0) {
                    cli_perror_path("bdu", child);
                    out->errors++;
                    continue;
                }
                is_link = S_ISLNK(lst.st_mode) ? 1 : 0;
                is_dir = S_ISDIR(lst.st_mode) ? 1 : 0;
            }
            if (is_dir) {
                FastSum sub;
                bdu_fast_scan_dir(ctx, child, &sub);
                out->merge(&sub);
            } else {
                bdu_fast_add_file(ctx, &lst, out, is_link, 1);
            }
        }
    }
#endif
    closedir(d);
}

static void *bdu_fast_worker(void *p) {
    FastTask *task = (FastTask *)p;
    for (;;) {
        size_t i = __atomic_fetch_add(task->next, 1u, __ATOMIC_RELAXED);
        if (i >= task->count)
            break;
        bdu_fast_scan_dir(task->ctx, task->paths[i], &task->sums[i]);
    }
    return p;
}

class RootDirList {
    char *items[2048];
    size_t count;

    RootDirList() {
        this->count = 0;
    }

    void add(const char *child) {
        size_t nl;
        char *copy;
        if (this->count >= 2048u)
            return;
        nl = strlen(child);
        copy = (char *)cplus_alloc(nl + 1u);
        if (copy == (char *)0)
            return;
        memcpy(copy, child, nl + 1u);
        this->items[this->count++] = copy;
    }

    void drop(void) {
        size_t i;
        for (i = 0; i < this->count; i++)
            cplus_release(this->items[i]);
        this->count = 0;
    }
};

static void bdu_fast_scan_root_dir(FastCtx *ctx, const char *root,
                                   FastSum *out) {
    DIR *d = opendir(root);
    int dfd;
    RootDirList dl;
    FastSum sums[2048];
    out->zero();
    out->inodes = 1;
    out->dirs = 1;
    if (d == (DIR *)0) {
        cli_perror_path("bdu", root);
        out->errors++;
        return;
    }
    dfd = dirfd(d);
#if defined(__APPLE__)
    {
        struct attrlist alist;
        char bulkbuf[65536] __attribute__((aligned(8)));
        bdu_bulk_attrs(&alist);
        for (;;) {
            int n = getattrlistbulk(dfd, &alist, bulkbuf, sizeof(bulkbuf), 0);
            int i;
            char *p;
            if (n <= 0)
                break;
            p = bulkbuf;
            for (i = 0; i < n; i++) {
                bdu_bulk_ent *be = (bdu_bulk_ent *)p;
                const char *name = (const char *)&be->name +
                                   be->name.attr_dataoffset;
                char child[PATH_MAX];
                int is_dir = be->objtype == VDIR ? 1 : 0;
                int is_link = be->objtype == VLNK ? 1 : 0;
                p += be->length;
                if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
                    continue;
                if (cli_join_path(root, name, child, sizeof(child)) != 0)
                    continue;
                if (bdu_fast_excluded(ctx->opts, name, child))
                    continue;
                if (is_dir) {
                    if (dl.count >= 2048u) {
                        FastSum sub;
                        bdu_fast_scan_dir(ctx, child, &sub);
                        out->merge(&sub);
                    } else {
                        dl.add(child);
                    }
                } else if (be->objtype == VREG || is_link) {
                    struct stat lst = {0};
                    lst.st_dev = be->devid;
                    lst.st_ino = (ino_t)be->fileid;
                    lst.st_size = (off_t)be->datalength;
                    lst.st_blocks = (blkcnt_t)(be->allocsize / 512);
                    bdu_fast_add_file(ctx, &lst, out, is_link, 1);
                } else {
                    struct stat lst = {0};
                    if (fstatat(dfd, name, &lst, AT_SYMLINK_NOFOLLOW) != 0) {
                        cli_perror_path("bdu", child);
                        out->errors++;
                        continue;
                    }
                    if (S_ISDIR(lst.st_mode)) {
                        dl.add(child);
                    } else {
                        bdu_fast_add_file(ctx, &lst, out,
                                          S_ISLNK(lst.st_mode) ? 1 : 0, 1);
                    }
                }
            }
        }
    }
#else
    {
        struct dirent *ent;
        while ((ent = readdir(d)) != (struct dirent *)0) {
            const char *name = ent->d_name;
            char child[PATH_MAX];
            struct stat lst = {0};
            int is_dir = 0;
            int is_link = 0;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
                continue;
            if (cli_join_path(root, name, child, sizeof(child)) != 0)
                continue;
            if (bdu_fast_excluded(ctx->opts, name, child))
                continue;
#if defined(DT_DIR) && defined(DT_REG) && defined(DT_LNK)
            if (ent->d_type == DT_DIR)
                is_dir = 1;
            else if (ent->d_type == DT_LNK)
                is_link = 1;
#endif
            if (!is_dir) {
                if (fstatat(dfd, name, &lst, AT_SYMLINK_NOFOLLOW) != 0) {
                    cli_perror_path("bdu", child);
                    out->errors++;
                    continue;
                }
                is_link = S_ISLNK(lst.st_mode) ? 1 : 0;
                is_dir = S_ISDIR(lst.st_mode) ? 1 : 0;
            }
            if (is_dir) {
                dl.add(child);
            } else {
                bdu_fast_add_file(ctx, &lst, out, is_link, 1);
            }
        }
    }
#endif
    closedir(d);
    if (dl.count > 0u) {
        if (dl.count >= 8u) {
            long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
            size_t threads = ncpu >= 2 ? (size_t)ncpu : 1u;
            size_t t;
            size_t next = 0;
            pthread_t tids[8];
            FastTask tasks[8];
            if (threads > 8u)
                threads = 8u;
            if (threads > dl.count)
                threads = dl.count;
            for (t = 0; t < threads; t++) {
                tasks[t].ctx = ctx;
                tasks[t].paths = dl.items;
                tasks[t].sums = sums;
                tasks[t].count = dl.count;
                tasks[t].next = &next;
            }
            for (t = 0; t + 1u < threads; t++)
                (void)pthread_create(&tids[t], (pthread_attr_t *)0,
                                     bdu_fast_worker, &tasks[t]);
            bdu_fast_worker(&tasks[threads - 1u]);
            for (t = 0; t + 1u < threads; t++)
                (void)pthread_join(tids[t], (void **)0);
        } else {
            size_t i;
            for (i = 0; i < dl.count; i++)
                bdu_fast_scan_dir(ctx, dl.items[i], &sums[i]);
        }
        {
            size_t i;
            for (i = 0; i < dl.count; i++)
                out->merge(&sums[i]);
        }
    }
    dl.drop();
}

static int FastSummary(BduOptions *o) {
    InodeSet inodes = InodeSet();
    FastCtx ctx;
    size_t nroots = o->paths.size();
    FastSum *sums = (FastSum *)cplus_alloc_array(
        nroots > 0u ? nroots : 1u, sizeof(FastSum));
    int *is_dirs = (int *)cplus_alloc_array(nroots > 0u ? nroots : 1u, sizeof(int));
    unsigned long long total_value = 0;
    unsigned long long block_size = 1024;
    int failed = 0;
    size_t i;
    inodes.init();
    memset(sums, 0, (nroots > 0u ? nroots : 1u) * sizeof(FastSum));
    memset(is_dirs, 0, (nroots > 0u ? nroots : 1u) * sizeof(int));
    ctx.opts = o;
    ctx.inodes = &inodes;
    pthread_mutex_init(&ctx.lock, (pthread_mutexattr_t *)0);
    for (i = 0; i < nroots; i++) {
        const char *path = o->paths.at(i);
        struct stat lst = {0};
        if (lstat(path, &lst) != 0) {
            cli_perror_path("bdu", path);
            sums[i].errors = 1;
            failed = 1;
            continue;
        }
        if (S_ISDIR(lst.st_mode)) {
            is_dirs[i] = 1;
            bdu_fast_scan_root_dir(&ctx, path, &sums[i]);
        } else {
            sums[i].zero();
            if (S_ISLNK(lst.st_mode))
                bdu_fast_add_file(&ctx, &lst, &sums[i], 1, 0);
            else
                bdu_fast_add_file(&ctx, &lst, &sums[i], 0, 0);
        }
    }
    if (o->block_b)
        block_size = 1;
    else if (o->block_k)
        block_size = 1024;
    else if (o->block_m)
        block_size = 1024ull * 1024ull;
    else if (o->block_size_set)
        block_size = o->block_size;
    for (i = 0; i < nroots; i++) {
        char value_buf[64];
        unsigned long long value;
        if (o->inodes_mode)
            value = sums[i].inodes;
        else if (o->separate_dirs && is_dirs[i])
            value = sums[i].sep;
        else
            value = o->chosen_apparent() ? sums[i].app : sums[i].disk;
        if (o->threshold_set) {
            if (o->threshold_sign < 0) {
                if (value > o->threshold_value)
                    continue;
            } else if (value < o->threshold_value) {
                continue;
            }
        }
        if (o->min_bytes_set && value < o->min_bytes)
            continue;
        if (o->human) {
            bdu_human_gnu(value, o->si, value_buf, sizeof(value_buf));
        } else if (o->inodes_mode) {
            snprintf(value_buf, sizeof(value_buf), "%llu", value);
        } else {
            unsigned long long blocks = bdu_ceildiv(value, block_size);
            snprintf(value_buf, sizeof(value_buf), "%llu", blocks);
        }
        printf("%s\t%s\n", value_buf, o->paths.at(i));
        total_value += value;
    }
    if (o->total) {
        char value_buf[64];
        if (o->human)
            bdu_human_gnu(total_value, o->si, value_buf, sizeof(value_buf));
        else if (o->inodes_mode)
            snprintf(value_buf, sizeof(value_buf), "%llu", total_value);
        else {
            unsigned long long blocks = bdu_ceildiv(total_value, block_size);
            snprintf(value_buf, sizeof(value_buf), "%llu", blocks);
        }
        printf("%s\ttotal\n", value_buf);
    }
    pthread_mutex_destroy(&ctx.lock);
    cplus_release(sums);
    cplus_release(is_dirs);
    inodes.drop();
    return failed ? 1 : 0;
}

static int bdu_fast_eligible(BduOptions *o) {
    if (!o->summarize)
        return 0;
    if (o->json_mode || o->paths_only || o->print0 || o->flat_mode)
        return 0;
    if (!bdu_is_gnu_mode(o))
        return 0;
    if (o->follow != 0 || o->time_mode || o->exclude_caches ||
        o->one_fs || o->exclude_kernfs)
        return 0;
    if (!o->chosen_apparent() && !o->inodes_mode)
        return 0;
    return 1;
}

static int bdu_parse_args(BduOptions *o, int argc, char **argv) {
    int i = 1;
    while (i < argc) {
        const char *arg = cli_argv_get(argv, i);
        if (strcmp(arg, "--") == 0) {
            i++;
            while (i < argc) {
                if (o->paths.push(cli_argv_get(argv, i)) != 0)
                    return -1;
                i++;
            }
            break;
        }
        if (arg[0] == '-' && arg[1] != '\0') {
            const char *value = arg;
            int has_value = 0;
            char name[256];
            const char *eq = strchr(arg, '=');
            size_t nlen;
            unsigned long long num = 0;
            if (arg[1] != '-' && arg[2] != '\0' &&
                strchr("dtBEj", arg[1]) != (char *)0) {
                name[0] = '-';
                name[1] = arg[1];
                name[2] = '\0';
                value = arg + 2;
                has_value = 1;
            } else if (eq != (const char *)0) {
                nlen = (size_t)(eq - arg);
                if (nlen >= sizeof(name))
                    return -1;
                memcpy(name, arg, nlen);
                name[nlen] = '\0';
                value = eq + 1;
                has_value = 1;
            } else {
                if (strlen(arg) >= sizeof(name))
                    return -1;
                memcpy(name, arg, strlen(arg) + 1u);
            }
            if (strcmp(name, "--help") == 0) {
                bdu_usage(stdout);
                return 1;
            }
            if (strcmp(name, "-V") == 0 || strcmp(name, "--version") == 0) {
                printf("bdu %s (C+ port)\n", BDU_VERSION);
                return 1;
            }
            if (strcmp(name, "-a") == 0 || strcmp(name, "--apparent") == 0) {
                o->apparent = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-h") == 0 || strcmp(name, "--human-readable") == 0) {
                o->human = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--si") == 0) {
                o->si = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-s") == 0 || strcmp(name, "--summarize") == 0) {
                o->summarize = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-c") == 0 || strcmp(name, "--total") == 0) {
                o->total = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-S") == 0 || strcmp(name, "--separate-dirs") == 0) {
                o->separate_dirs = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--inodes") == 0) {
                o->inodes_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--time") == 0) {
                o->time_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-l") == 0 || strcmp(name, "--count-links") == 0) {
                o->count_links = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-b") == 0) {
                o->block_b = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-k") == 0) {
                o->block_k = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-m") == 0) {
                o->block_m = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-H") == 0 || strcmp(name, "--dereference-args") == 0) {
                o->follow = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-L") == 0 || strcmp(name, "--dereference") == 0) {
                o->follow = 2;
                i++;
                continue;
            }
            if (strcmp(name, "-P") == 0 || strcmp(name, "--no-dereference") == 0) {
                o->follow = 0;
                i++;
                continue;
            }
            if (strcmp(name, "-x") == 0 || strcmp(name, "--one-file-system") == 0) {
                o->one_fs = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--exclude-caches") == 0) {
                o->exclude_caches = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--exclude-kernfs") == 0) {
                o->exclude_kernfs = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--json") == 0) {
                o->json_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--flat") == 0) {
                o->flat_mode = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--paths-only") == 0) {
                o->paths_only = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-0") == 0 || strcmp(name, "--print0") == 0) {
                o->print0 = 1;
                o->paths_only = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-r") == 0 || strcmp(name, "--read-only") == 0) {
                o->read_only = 1;
                i++;
                continue;
            }
            if (strcmp(name, "--no-tui") == 0) {
                o->no_tui = 1;
                i++;
                continue;
            }
            if (strcmp(name, "-d") == 0 || strcmp(name, "--max-depth") == 0 ||
                strcmp(name, "--min-bytes") == 0 ||
                strcmp(name, "-t") == 0 || strcmp(name, "--threshold") == 0 ||
                strcmp(name, "-B") == 0 || strcmp(name, "--block-size") == 0 ||
                strcmp(name, "-E") == 0 || strcmp(name, "--exclude") == 0 ||
                strcmp(name, "--top") == 0 || strcmp(name, "-j") == 0 ||
                strcmp(name, "--threads") == 0 || strcmp(name, "--sort") == 0) {
                if (!has_value) {
                    if (i + 1 >= argc)
                        return -1;
                    value = cli_argv_get(argv, i + 1);
                    i += 2;
                } else {
                    i++;
                }
                if (strcmp(name, "-d") == 0 || strcmp(name, "--max-depth") == 0) {
                    if (cli_parse_ullong(value, &num) != 0)
                        return -1;
                    o->max_depth = num;
                    o->max_depth_set = 1;
                } else if (strcmp(name, "--min-bytes") == 0) {
                    if (cli_parse_size(value, &num) != 0)
                        return -1;
                    o->min_bytes = num;
                    o->min_bytes_set = 1;
                } else if (strcmp(name, "-t") == 0 ||
                           strcmp(name, "--threshold") == 0) {
                    if (bdu_parse_threshold(value, &o->threshold_sign,
                                            &o->threshold_value) != 0)
                        return -1;
                    o->threshold_set = 1;
                } else if (strcmp(name, "-B") == 0 ||
                           strcmp(name, "--block-size") == 0) {
                    if (cli_parse_size(value, &num) != 0 || num == 0u)
                        return -1;
                    o->block_size = num;
                    o->block_size_set = 1;
                } else if (strcmp(name, "-E") == 0 ||
                           strcmp(name, "--exclude") == 0) {
                    if (o->excludes.push(value) != 0)
                        return -1;
                } else if (strcmp(name, "--top") == 0) {
                    if (cli_parse_ullong(value, &num) != 0)
                        return -1;
                    o->top = num;
                    o->top_set = 1;
                } else if (strcmp(name, "-j") == 0 ||
                           strcmp(name, "--threads") == 0) {
                    if (cli_parse_ullong(value, &num) != 0)
                        return -1;
                    o->threads = num;
                } else if (strcmp(name, "--sort") == 0) {
                    if (strcmp(value, "size") == 0)
                        o->sort_mode = 0;
                    else if (strcmp(value, "name") == 0)
                        o->sort_mode = 1;
                    else if (strcmp(value, "count") == 0)
                        o->sort_mode = 2;
                    else
                        return -1;
                }
                continue;
            }
            fprintf(stderr, "bdu: unexpected argument '%s'\n", arg);
            return -2;
        }
        if (o->paths.push(arg) != 0)
            return -1;
        i++;
    }
    if (o->paths.size() == 0u) {
        if (o->paths.push(".") != 0)
            return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    BduOptions opts = BduOptions();
    BduScanner scanner = BduScanner();
    int rc = bdu_parse_args(&opts, argc, argv);
    if (rc == 1)
        return 0;
    if (rc == -2)
        return 2;
    if (rc != 0) {
        fprintf(stderr, "bdu: invalid option value\n");
        return 2;
    }
    if (bdu_fast_eligible(&opts)) {
        int frc = FastSummary(&opts);
        opts.drop();
        return frc;
    }
    scanner.set_options(&opts);
    scanner.run();
    if (opts.json_mode)
        bdu_print_json(&opts, &scanner);
    else if (bdu_is_gnu_mode(&opts))
        bdu_print_gnu(&opts, &scanner);
    else
        bdu_print_ranked(&opts, &scanner);
    scanner.drop();
    opts.drop();
    return scanner.did_fail() ? 1 : 0;
}
