/*
 * cplusdb — a single-file Git-style record database written in C+.
 *
 * One .cdb file holds content-addressed blobs, snapshots ("commits") of a
 * key -> blob tree, branch refs, HEAD and the staging area.  The file is an
 * append-only text log (records are replayed on open); `compact` rewrites it
 * down to the live state.
 *
 *   cplusdb <file.cdb> <command> [args]
 *
 * Commands: init set rm unstage status commit log show diff branch checkout
 *           merge restore compact verify stats shell help
 */
#include <cplus/cplus.h>

#include "stdlib/arena.hp"
#include "stdlib/error.hp"
#include "stdlib/ctl/vector.hp"
#include "stdlib/ctl/string.hp"
#include "stdlib/string.hp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

#define SHA_LEN 16
#define DB_ARENA_BYTES ((size_t)16u * 1024u * 1024u)

static void write_all(FILE *fp, const void *p, size_t n);

typedef struct Blob { char sha[SHA_LEN + 1]; char *data; int len; } Blob;
typedef struct Entry { char *key; char blob[SHA_LEN + 1]; } Entry;
typedef struct Commit {
    char sha[SHA_LEN + 1];
    char p1[SHA_LEN + 1];
    char p2[SHA_LEN + 1];
    long ts;
    char *branch;
    char *msg;
    Entry *ent;
    int nent, cent;
} Commit;
typedef struct Ref { char *name; char sha[SHA_LEN + 1]; } Ref;
typedef struct Stage { char *key; char blob[SHA_LEN + 1]; } Stage; /* blob "" = deleted */
typedef struct Line { const char *p; int len; } Line;

/* ------------------------------------------------------------------ */
/* text buffers: arena-backed CTL string<arena>                       */
/* ------------------------------------------------------------------ */

static void sb_adds(string<arena> *s, const char *p) { s->append(p); }
static void sb_addc(string<arena> *s, char c) { s->push(c); }
static void sb_addn(string<arena> *s, const char *p, int n) {
    for (int i = 0; i < n; i++) s->push(p[i]);
}
static void sb_addint(string<arena> *s, long v) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%ld", v);
    s->append(tmp);
}

/* escaping for the line-oriented record log: no whitespace inside a field */
static void str_escape(string<arena> *s, const char *p, int len) {
    static const char *hex = "0123456789ABCDEF";
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c <= 0x20 || c == 0x7f || c == '%') {
            sb_addc(s, '%');
            sb_addc(s, hex[c >> 4]);
            sb_addc(s, hex[c & 15]);
        } else sb_addc(s, (char)c);
    }
}

static void str_eadd(string<arena> *s, const char *cstr) { str_escape(s, cstr, (int)strlen(cstr)); }

/* ------------------------------------------------------------------ */
/* model                                                               */
/* ------------------------------------------------------------------ */

/* the database: every string in the model is owned by the stdlib_arena and
   the tables are CTL vectors of arena-allocated records (stable addresses) */
class Db {
    stdlib_arena mem;
    vector<Blob*, arena> blobs;
    vector<Commit*, arena> commits;
    vector<Ref*, arena> refs;
    vector<Stage*, arena> stage;
    char path[512];
    char head[128];
    int in_shell;
    int ready;

    Db(void) {
        error e = error();
        this->path[0] = 0;
        snprintf(this->head, sizeof(this->head), "main");
        this->in_shell = 0;
        this->ready = 0;
        if (stdlib_arena_init(&this->mem, DB_ARENA_BYTES, &e) == STDLIB_OK) this->ready = 1;
    }

    int is_ready(void) { return this->ready; }

    char *alloc(size_t n) {
        error e = error();
        char *p = (char *)stdlib_arena_alloc(&this->mem, n, 8, &e);
        if (p == nullptr) { fprintf(stderr, "cplusdb: out of memory\n"); exit(2); }
        return p;
    }

    char *dupn(const char *s, int n) {
        char *r = this->alloc((size_t)n + 1);
        memcpy(r, s, (size_t)n);
        r[n] = 0;
        return r;
    }

    char *dup(const char *s) { return this->dupn(s, (int)strlen(s)); }

    int nblobs(void) { return (int)this->blobs.length(); }
    int ncommits(void) { return (int)this->commits.length(); }
    int nrefs(void) { return (int)this->refs.length(); }
    int nstage(void) { return (int)this->stage.length(); }

    Blob *blob_at(int i) { return this->blobs.at((size_t)i); }
    Commit *commit_at(int i) { return this->commits.at((size_t)i); }
    Ref *ref_at(int i) { return this->refs.at((size_t)i); }
    Stage *stage_at(int i) { return this->stage.at((size_t)i); }

    void drop(void) {
        this->blobs.drop();
        this->commits.drop();
        this->refs.drop();
        this->stage.drop();
        error e = error();
        stdlib_arena_destroy(&this->mem, &e);
    }
};

static const char *g_prog = "cplusdb";

static int fail(const char *fmt, ...) {
    va_list ap;
    fprintf(stderr, "%s: ", g_prog);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return 1;
}

/* ------------------------------------------------------------------ */
/* hashing + tree helpers                                              */
/* ------------------------------------------------------------------ */

static void hash_hex(const char *data, int len, char out[SHA_LEN + 1]) {
    unsigned long long h = 1469598103934665603ull;
    for (int i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= 1099511628211ull;
    }
    static const char *hex = "0123456789abcdef";
    for (int i = 0; i < SHA_LEN; i++) out[i] = hex[(h >> (60 - i * 4)) & 15];
    out[SHA_LEN] = 0;
}

static int blob_find(Db *db, const char *sha) {
    for (int i = 0; i < db->nblobs(); i++) {
        Blob *b = db->blob_at(i);
        if (strcmp(b->sha, sha) == 0) return i;
    }
    return -1;
}

static Blob *blob_new(Db *db) {
    Blob *b = (Blob *)db->alloc(sizeof(Blob));
    memset(b, 0, sizeof(Blob));
    db->blobs.push(b);
    return b;
}

static const char *blob_intern(Db *db, const char *data, int len, char out[SHA_LEN + 1], CPLUS_NULLABLE int *is_new) {
    hash_hex(data, len, out);
    int idx = blob_find(db, out);
    if (idx >= 0) {
        if (is_new) *is_new = 0;
        Blob *old = db->blob_at(idx);
        return old->sha;
    }
    Blob *b = blob_new(db);
    memcpy(b->sha, out, SHA_LEN + 1);
    b->data = db->dupn(data, len);
    b->len = len;
    if (is_new) *is_new = 1;
    return b->sha;
}

static int commit_find(Db *db, const char *sha) {
    for (int i = 0; i < db->ncommits(); i++) {
        Commit *c = db->commit_at(i);
        if (strcmp(c->sha, sha) == 0) return i;
    }
    /* allow an unambiguous prefix */
    int found = -1, n = 0;
    size_t plen = strlen(sha);
    for (int i = 0; i < db->ncommits(); i++) {
        Commit *c = db->commit_at(i);
        if (strncmp(c->sha, sha, plen) == 0) { found = i; n++; }
    }
    return n == 1 ? found : -1;
}

static int ref_find(Db *db, const char *name) {
    for (int i = 0; i < db->nrefs(); i++) {
        Ref *r = db->ref_at(i);
        if (strcmp(r->name, name) == 0) return i;
    }
    return -1;
}

static void ref_set(Db *db, const char *name, CPLUS_NULLABLE const char *sha) {
    int i = ref_find(db, name);
    if (i < 0) {
        Ref *r = (Ref *)db->alloc(sizeof(Ref));
        memset(r, 0, sizeof(Ref));
        r->name = db->dup(name);
        if (sha) memcpy(r->sha, sha, SHA_LEN + 1); else r->sha[0] = 0;
        db->refs.push(r);
        return;
    }
    Ref *r = db->ref_at(i);
    if (sha) memcpy(r->sha, sha, SHA_LEN + 1); else r->sha[0] = 0;
}

static int head_idx(Db *db) { return ref_find(db, db->head); }

static CPLUS_NULLABLE Commit *head_commit(Db *db) {
    int i = head_idx(db);
    if (i < 0) return nullptr;
    Ref *r = db->ref_at(i);
    if (r->sha[0] == 0) return nullptr;
    int ci = commit_find(db, r->sha);
    return ci >= 0 ? db->commit_at(ci) : nullptr;
}

static CPLUS_NULLABLE const char *tree_get(Db *db, CPLUS_NULLABLE Commit *c, const char *key) {
    (void)db;
    if (!c) return nullptr;
    for (int i = 0; i < c->nent; i++)
        if (strcmp(c->ent[i].key, key) == 0) return c->ent[i].blob;
    return nullptr;
}

static void tree_put(Db *db, Commit *c, const char *key, const char *blob) {
    for (int i = 0; i < c->nent; i++) {
        if (strcmp(c->ent[i].key, key) == 0) { memcpy(c->ent[i].blob, blob, SHA_LEN + 1); return; }
    }
    if (c->nent == c->cent) {
        int nc = c->cent ? c->cent * 2 : 8;
        Entry *ne = (Entry *)db->alloc((size_t)nc * sizeof(Entry));
        if (c->nent) memcpy(ne, c->ent, (size_t)c->nent * sizeof(Entry));
        c->ent = ne;
        c->cent = nc;
    }
    c->ent[c->nent].key = db->dup(key);
    memcpy(c->ent[c->nent].blob, blob, SHA_LEN + 1);
    c->nent++;
}

static void tree_del(Commit *c, const char *key) {
    for (int i = 0; i < c->nent; i++) {
        if (strcmp(c->ent[i].key, key) == 0) {
            for (int k = i + 1; k < c->nent; k++) c->ent[k - 1] = c->ent[k];
            c->nent--;
            return;
        }
    }
}

static int cmp_entry(const void *a, const void *b) {
    return strcmp(((const Entry *)a)->key, ((const Entry *)b)->key);
}

/* staging helpers */
static CPLUS_NULLABLE Stage *stage_find(Db *db, const char *key) {
    for (int i = 0; i < db->nstage(); i++) {
        Stage *s = db->stage_at(i);
        if (strcmp(s->key, key) == 0) return s;
    }
    return nullptr;
}

static void stage_set(Db *db, const char *key, CPLUS_NULLABLE const char *blob) {
    Stage *s = stage_find(db, key);
    if (!s) {
        s = (Stage *)db->alloc(sizeof(Stage));
        memset(s, 0, sizeof(Stage));
        s->key = db->dup(key);
        db->stage.push(s);
    }
    if (blob) memcpy(s->blob, blob, SHA_LEN + 1); else s->blob[0] = 0;
}

static void stage_remove(Db *db, const char *key) {
    for (int i = 0; i < db->nstage(); i++) {
        Stage *s = db->stage_at(i);
        if (strcmp(s->key, key) == 0) {
            db->stage.erase((size_t)i);
            return;
        }
    }
}

static void stage_clear(Db *db) {
    db->stage.clear();
}

/* working tree = HEAD tree with the staged entries applied.
   returns 1 when the key exists and sets *blob, 0 otherwise. */
static int working_get(Db *db, const char *key, const char *blob_out) {
    Stage *st = stage_find(db, key);
    if (st) {
        if (st->blob[0] == 0) return 0;
        memcpy((void *)blob_out, st->blob, SHA_LEN + 1);
        return 1;
    }
    const char *b = tree_get(db, head_commit(db), key);
    if (!b) return 0;
    memcpy((void *)blob_out, b, SHA_LEN + 1);
    return 1;
}

/* ------------------------------------------------------------------ */
/* file log: load + append                                             */
/* ------------------------------------------------------------------ */

static char *str_unhex(Db *db, const char *p, int len) {
    string<arena> out = "";
    for (int i = 0; i < len; i++) {
        if (p[i] == '%' && i + 2 < len) {
            int hi = -1, lo = -1;
            char a = p[i + 1], b = p[i + 2];
            if (a >= '0' && a <= '9') hi = a - '0'; else if (a >= 'A' && a <= 'F') hi = a - 'A' + 10;
            if (b >= '0' && b <= '9') lo = b - '0'; else if (b >= 'A' && b <= 'F') lo = b - 'A' + 10;
            if (hi >= 0 && lo >= 0) { sb_addc(&out, (char)(hi * 16 + lo)); i += 2; continue; }
        }
        sb_addc(&out, p[i]);
    }
    char *r = db->dupn(out.c_str(), (int)(int)out.length());
    out.drop();
    return r;
}

static void append_line(Db *db, string<arena> *line) {
    FILE *fp = fopen(db->path, "ab");
    if (!fp) { fprintf(stderr, "%s: cannot open %s for append\n", g_prog, db->path); exit(2); }
    write_all(fp, line->c_str(), line->length());
    fputc('\n', fp);
    fclose(fp);
}

static void log_record(Db *db, string<arena> *rec) { append_line(db, rec); }

static int is_sha(const char *s) {
    if ((int)strlen(s) != SHA_LEN) return 0;
    for (int i = 0; i < SHA_LEN; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

static Commit *add_commit_record(Db *db, const char *sha, const char *p1, const char *p2,
                                 long ts, const char *branch, const char *msg) {
    Commit *c = (Commit *)db->alloc(sizeof(Commit));
    memset(c, 0, sizeof(Commit));
    memcpy(c->sha, sha, SHA_LEN + 1);
    memcpy(c->p1, p1, SHA_LEN + 1);
    memcpy(c->p2, p2, SHA_LEN + 1);
    c->ts = ts;
    c->branch = db->dup(branch);
    c->msg = db->dup(msg);
    c->ent = (Entry *)0;
    c->nent = 0;
    c->cent = 0;
    db->commits.push(c);
    return c;
}

static void write_all(FILE *fp, const void *p, size_t n) {
    if (n && fwrite(p, 1, n, fp) != n) {
        fprintf(stderr, "%s: write failed\n", g_prog);
        exit(2);
    }
}

static int load_db(Db *db, const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    long sz = 0;
    if (fseek(fp, 0, SEEK_END) == 0) sz = ftell(fp);
    if (sz < 0) sz = 0;
    fseek(fp, 0, SEEK_SET);
    char *buf = db->alloc((size_t)sz + 1);
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[got] = 0;

    int pos = 0;
    int len = (int)got;
    int first = 1;
    while (pos < len) {
        int e = pos;
        while (e < len && buf[e] != '\n') e++;
        int ll = e - pos;
        char *line = buf + pos;
        pos = e + 1;
        if (ll == 0) continue;
        if (first) {
            first = 0;
            if (ll < 4 || memcmp(line, "CDB1", 4) != 0) {
                fprintf(stderr, "%s: %s is not a cplusdb file\n", g_prog, path);
                return -1;
            }
            continue;
        }
        /* split into fields on spaces */
        char *f[8];
        int nf = 0;
        int i = 0;
        while (i < ll && nf < 8) {
            int s = i;
            while (i < ll && line[i] != ' ') i++;
            f[nf++] = db->dupn(line + s, i - s);
            i++;
        }
        if (nf >= 2 && strcmp(f[0], "blob") == 0) {
            int data_len = nf > 2 ? (int)strlen(f[2]) : 0;
            char *data = data_len ? str_unhex(db, f[2], data_len) : db->dup("");
            int dl = 0;
            if (data_len) {
                /* decoded length is not strlen-safe for NUL bytes: recompute */
                dl = 0;
                for (int k = 0; k < data_len; k++) {
                    if (f[2][k] == '%' && k + 2 < data_len) { dl++; k += 2; } else dl++;
                }
            }
            int idx = blob_find(db, f[1]);
            if (idx < 0) {
                Blob *b = blob_new(db);
                memcpy(b->sha, f[1], SHA_LEN + 1);
                b->data = data;
                b->len = dl;
            }
        } else if (nf >= 7 && strcmp(f[0], "commit") == 0) {
            char *branch = str_unhex(db, f[5], (int)strlen(f[5]));
            char *msg = str_unhex(db, f[6], (int)strlen(f[6]));
            add_commit_record(db, f[1], f[2], f[3], atol(f[4]), branch, msg);
        } else if (nf >= 4 && strcmp(f[0], "entry") == 0) {
            int ci = commit_find(db, f[1]);
            if (ci >= 0) {
                char *key = str_unhex(db, f[2], (int)strlen(f[2]));
                tree_put(db, db->commit_at(ci), key, f[3]);
            }
        } else if (nf >= 3 && strcmp(f[0], "ref") == 0) {
            ref_set(db, f[1], f[2]);
        } else if (nf >= 2 && strcmp(f[0], "head") == 0) {
            snprintf(db->head, sizeof(db->head), "%s", f[1]);
        } else if (nf >= 3 && strcmp(f[0], "stage") == 0) {
            char *key = str_unhex(db, f[1], (int)strlen(f[1]));
            if (strcmp(f[2], "-") == 0) stage_set(db, key, nullptr);
            else stage_set(db, key, f[2]);
        } else if (nf >= 1 && strcmp(f[0], "clear") == 0) {
            stage_clear(db);
        } else if (nf >= 2 && strcmp(f[0], "unref") == 0) {
            int ri = ref_find(db, f[1]);
            if (ri >= 0) db->refs.erase((size_t)ri);
        } else if (nf >= 2 && strcmp(f[0], "unstage") == 0) {
            char *key = str_unhex(db, f[1], (int)strlen(f[1]));
            stage_remove(db, key);
        }
    }
    return 1;
}

static void write_init_file(Db *db) {
    FILE *fp = fopen(db->path, "wb");
    if (!fp) { fprintf(stderr, "%s: cannot create %s\n", g_prog, db->path); exit(2); }
    fputs("CDB1\n", fp);
    fclose(fp);
}

/* ------------------------------------------------------------------ */
/* output helpers                                                      */
/* ------------------------------------------------------------------ */

static void fmt_time(long ts, char *out, size_t n) {
    time_t t = (time_t)ts;
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
#ifdef _WIN32
    struct tm *tp = gmtime(&t);
    if (tp) tmv = *tp;
#else
    gmtime_r(&t, &tmv);
#endif
    strftime(out, n, "%Y-%m-%d %H:%M:%S UTC", &tmv);
}

static const char *blob_data(Db *db, const char *sha, int *len) {
    int i = blob_find(db, sha);
    if (i < 0) { if (len) *len = 0; return ""; }
    Blob *b = db->blob_at(i);
    if (len) *len = b->len;
    return b->data;
}

static void print_escaped_line(const char *s, int len) {
    write_all(stdout, s, (size_t)len);
    if (len == 0 || s[len - 1] != '\n') fputc('\n', stdout);
}

/* ------------------------------------------------------------------ */
/* line diff (LCS)                                                     */
/* ------------------------------------------------------------------ */



/* split a blob into line slices (a CTL vector of borrowed line views) */
static void split_lines(const char *s, int len, vector<Line, arena> *out) {
    int i = 0;
    while (i < len) {
        int st = i;
        while (i < len && s[i] != '\n') i++;
        Line ln;
        ln.p = s + st;
        ln.len = i - st;
        out->push(ln);
        if (i < len) i++;
    }
}

static int line_eq(Line a, Line b) {
    return a.len == b.len && (a.len == 0 || memcmp(a.p, b.p, (size_t)a.len) == 0);
}

/* emits a unified-style hunk body for one key */
static void diff_one(string<arena> *out, const char *key, const char *a, int alen, const char *b, int blen) {
    vector<Line, arena> la;
    vector<Line, arena> lb;
    split_lines(a, alen, &la);
    split_lines(b, blen, &lb);
    int na = (int)la.length();
    int nb = (int)lb.length();
    sb_adds(out, "diff --cplusdb a/");
    sb_adds(out, key);
    sb_adds(out, " b/");
    sb_adds(out, key);
    sb_addc(out, '\n');
    sb_adds(out, "--- a/");
    sb_adds(out, key);
    sb_addc(out, '\n');
    sb_adds(out, "+++ b/");
    sb_adds(out, key);
    sb_addc(out, '\n');

    long cells = (long)(na + 1) * (long)(nb + 1);
    if (cells > 4000000L) {
        /* too large for the DP table: replace the whole block */
        sb_adds(out, "@@ -1,");
        sb_addint(out, na);
        sb_adds(out, " +1,");
        sb_addint(out, nb);
        sb_adds(out, " @@\n");
        for (int i = 0; i < na; i++) { Line ln = la.at((size_t)i); sb_addc(out, '-'); sb_addn(out, ln.p, ln.len); sb_addc(out, '\n'); }
        for (int i = 0; i < nb; i++) { Line ln = lb.at((size_t)i); sb_addc(out, '+'); sb_addn(out, ln.p, ln.len); sb_addc(out, '\n'); }
        la.drop();
        lb.drop();
        return;
    }
    int w = nb + 1;
    vector<int, arena> dp;
    for (size_t z = 0; z < (size_t)(na + 1) * (size_t)(nb + 1); z++) dp.push(0);
    for (int i = na - 1; i >= 0; i--)
        for (int j = nb - 1; j >= 0; j--) {
            Line x = la.at((size_t)i);
            Line y = lb.at((size_t)j);
            int v;
            if (line_eq(x, y)) v = dp.at((size_t)((i + 1) * w + j + 1)) + 1;
            else {
                int d1 = dp.at((size_t)((i + 1) * w + j));
                int d2 = dp.at((size_t)(i * w + j + 1));
                v = d1 > d2 ? d1 : d2;
            }
            dp.set((size_t)(i * w + j), v);
        }
    /* walk the table, emitting ops */
    int i = 0, j = 0;
    int ctx = 3;
    vector<int, arena> ops;  /* 0 = ctx/equal, 1 = del, 2 = add */
    vector<int, arena> li;
    vector<int, arena> lj;
    int nops = 0;
    while (i < na || j < nb) {
        if (i < na && j < nb && line_eq(la.at((size_t)i), lb.at((size_t)j))) { ops.push(0); li.push(i); lj.push(j); nops++; i++; j++; }
        else if (j < nb && (i == na || dp.at((size_t)(i * w + j + 1)) > dp.at((size_t)((i + 1) * w + j)))) { ops.push(2); li.push(i); lj.push(j); nops++; j++; }
        else { ops.push(1); li.push(i); lj.push(j); nops++; i++; }
    }
    /* find changed ranges and emit hunks with context */
    int k = 0;
    while (k < nops) {
        while (k < nops && ops.at((size_t)k) == 0) k++;
        if (k >= nops) break;
        int start = k - ctx; if (start < 0) start = 0;
        int end = k;
        while (end < nops) {
            if (ops.at((size_t)end) != 0) { end++; continue; }
            int run = 0;
            while (end + run < nops && ops.at((size_t)(end + run)) == 0) run++;
            if (run > ctx * 2 && end + run < nops) { end += ctx; break; }
            end += run;
        }
        if (end > nops) end = nops;
        int a0 = li.at((size_t)start), b0 = lj.at((size_t)start);
        int acount = 0, bcount = 0;
        for (int z = start; z < end; z++) {
            if (ops.at((size_t)z) == 0) { acount++; bcount++; }
            else if (ops.at((size_t)z) == 1) acount++;
            else bcount++;
        }
        sb_adds(out, "@@ -");
        sb_addint(out, a0 + 1);
        sb_addc(out, ',');
        sb_addint(out, acount);
        sb_adds(out, " +");
        sb_addint(out, b0 + 1);
        sb_addc(out, ',');
        sb_addint(out, bcount);
        sb_adds(out, " @@\n");
        for (int z = start; z < end; z++) {
            if (ops.at((size_t)z) == 0) {
                Line ln = la.at((size_t)li.at((size_t)z));
                sb_addc(out, ' '); sb_addn(out, ln.p, ln.len);
            } else if (ops.at((size_t)z) == 1) {
                Line ln = la.at((size_t)li.at((size_t)z));
                sb_addc(out, '-'); sb_addn(out, ln.p, ln.len);
            } else {
                Line ln = lb.at((size_t)lj.at((size_t)z));
                sb_addc(out, '+'); sb_addn(out, ln.p, ln.len);
            }
            sb_addc(out, '\n');
        }
        k = end;
    }
    ops.drop(); li.drop(); lj.drop(); dp.drop();
    la.drop(); lb.drop();
}

/* ------------------------------------------------------------------ */
/* commands                                                            */
/* ------------------------------------------------------------------ */

static int cmd_init(Db *db) {
    FILE *probe = fopen(db->path, "rb");
    if (probe) { fclose(probe); return fail("'%s' already exists", db->path); }
    write_init_file(db);
    snprintf(db->head, sizeof(db->head), "main");
    string<arena> r = "";
    sb_adds(&r, "head main");
    log_record(db, &r);
    printf("Initialized empty cplusdb database in %s (branch 'main')\n", db->path);
    return 0;
}

static int cmd_set(Db *db, int argc, char **argv) {
    if (argc < 2) return fail("usage: set <key> <value...> | set <key> --from-file <path>");
    const char *key = argv[0];
    string<arena> val = "";
    if (argc >= 3 && strcmp(argv[1], "--from-file") == 0) {
        FILE *fp = fopen(argv[2], "rb");
        if (!fp) return fail("cannot read '%s'", argv[2]);
        char buf[4096];
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), fp)) > 0) sb_addn(&val, buf, (int)got);
        fclose(fp);
    } else {
        for (int i = 1; i < argc; i++) {
            if (i > 1) sb_addc(&val, ' ');
            sb_adds(&val, argv[i]);
        }
    }
    char sha[SHA_LEN + 1];
    blob_intern(db, val.c_str(), (int)val.length(), sha, nullptr);
    string<arena> r = "";
    sb_adds(&r, "blob ");
    sb_adds(&r, sha);
    sb_addc(&r, ' ');
    str_escape(&r, val.c_str(), (int)val.length());
    log_record(db, &r);

    string<arena> r2 = "";
    sb_adds(&r2, "stage ");
    str_eadd(&r2, key);
    sb_addc(&r2, ' ');
    sb_adds(&r2, sha);
    log_record(db, &r2);
    stage_set(db, key, sha);
    printf("staged %s (%d bytes, %s)\n", key, (int)val.length(), sha);
    return 0;
}

static int cmd_rm(Db *db, int argc, char **argv) {
    if (argc < 1) return fail("usage: rm <key>");
    const char *key = argv[0];
    char blob[SHA_LEN + 1];
    int exists = tree_get(db, head_commit(db), key) != nullptr || stage_find(db, key) != nullptr;
    if (!exists) return fail("no such record: %s", key);
    string<arena> r = "";
    sb_adds(&r, "stage ");
    str_eadd(&r, key);
    sb_adds(&r, " -");
    log_record(db, &r);
    stage_set(db, key, nullptr);
    (void)blob;
    printf("staged deletion of %s\n", key);
    return 0;
}

static int cmd_unstage(Db *db, int argc, char **argv) {
    if (argc < 1) return fail("usage: unstage <key>");
    const char *key = argv[0];
    if (!stage_find(db, key)) return fail("'%s' is not staged", key);
    string<arena> r = "";
    sb_adds(&r, "unstage ");
    str_eadd(&r, key);
    log_record(db, &r);
    stage_remove(db, key);
    printf("unstaged %s\n", key);
    return 0;
}

/* collect the union of keys from HEAD and the stage, sorted: a CTL vector */

static void keys_add(Db *db, vector<char*, arena> *k, const char *key) {
    for (int i = 0; i < (int)k->length(); i++)
        if (strcmp(k->at((size_t)i), key) == 0) return;
    k->push(db->dup(key));
}

/* insertion sort by key; trees are small */
static void keys_sort(vector<char*, arena> *k) {
    int n = (int)k->length();
    for (int i = 1; i < n; i++) {
        char *cur = k->at((size_t)i);
        int j = i - 1;
        while (j >= 0 && strcmp(k->at((size_t)j), cur) > 0) {
            k->set((size_t)(j + 1), k->at((size_t)j));
            j--;
        }
        k->set((size_t)(j + 1), cur);
    }
}

static void keys_free(vector<char*, arena> *k) { k->drop(); }

static int cmd_status(Db *db) {
    Commit *h = head_commit(db);
    vector<char*, arena> kk;
    for (int i = 0; i < db->nstage(); i++) keys_add(db, &kk, db->stage_at(i)->key);
    if (h) for (int i = 0; i < h->nent; i++) keys_add(db, &kk, h->ent[i].key);
    keys_sort(&kk);
    printf("On branch %s\n", db->head[0] ? db->head : "(no branch)");
    Commit *hc = head_commit(db);
    if (!hc) { printf("\nNo commits yet\n"); }
    int n = 0;
    for (int i = 0; i < (int)kk.length(); i++) {
        const char *key = kk.at((size_t)i);
        Stage *st = stage_find(db, key);
        if (!st) continue;
        const char *hb = tree_get(db, hc, key);
        if (st->blob[0] == 0) {
            if (hb) { printf("  deleted:   %s\n", key); n++; }
            continue;
        }
        if (!hb) { printf("  new file:  %s\n", key); n++; }
        else if (strcmp(hb, st->blob) != 0) { printf("  modified:  %s\n", key); n++; }
    }
    if (n == 0) printf("\nNothing staged (working tree matches HEAD)\n");
    else printf("\n%d change(s) staged for commit\n", n);
    keys_free(&kk);
    return 0;
}

static int stage_is_clean(Db *db) {
    Commit *h = head_commit(db);
    for (int i = 0; i < db->nstage(); i++) {
        Stage *st = db->stage_at(i);
        const char *hb = tree_get(db, h, st->key);
        if (st->blob[0] == 0) { if (hb) return 0; continue; }
        if (!hb || strcmp(hb, st->blob) != 0) return 0;
    }
    return 1;
}

static int cmd_commit(Db *db, int argc, char **argv) {
    const char *msg = nullptr;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) { msg = argv[++i]; }
        else if (!msg) msg = argv[i];
    }
    if (!msg) return fail("usage: commit -m <message>");
    Commit *h = head_commit(db);
    /* build the new snapshot in memory */
    Commit snap;
    memset(&snap, 0, sizeof(snap));
    if (h) {
        for (int i = 0; i < h->nent; i++) tree_put(db, &snap, h->ent[i].key, h->ent[i].blob);
    }
    for (int i = 0; i < db->nstage(); i++) {
        Stage *st = db->stage_at(i);
        if (st->blob[0] == 0) tree_del(&snap, st->key);
        else tree_put(db, &snap, st->key, st->blob);
    }
    if (h && snap.nent == h->nent) {
        int same = 1;
        for (int i = 0; i < snap.nent && same; i++) {
            const char *hb = tree_get(db, h, snap.ent[i].key);
            if (!hb || strcmp(hb, snap.ent[i].blob) != 0) same = 0;
        }
        if (same) {
            printf("nothing to commit, working tree clean\n");
            return 0;
        }
    }
    qsort(snap.ent, (size_t)snap.nent, sizeof(Entry), cmp_entry);
    long ts = (long)time(nullptr);
    string<arena> hb = "";
    sb_adds(&hb, "commit\n");
    sb_adds(&hb, h ? h->sha : "-");
    sb_addc(&hb, '\n');
    sb_addint(&hb, ts);
    sb_addc(&hb, '\n');
    sb_adds(&hb, msg);
    sb_addc(&hb, '\n');
    for (int i = 0; i < snap.nent; i++) {
        sb_adds(&hb, snap.ent[i].key);
        sb_addc(&hb, '=');
        sb_adds(&hb, snap.ent[i].blob);
        sb_addc(&hb, '\n');
    }
    char sha[SHA_LEN + 1];
    hash_hex(hb.c_str(), (int)hb.length(), sha);

    char p1[SHA_LEN + 1], p2[SHA_LEN + 1];
    if (h) memcpy(p1, h->sha, SHA_LEN + 1); else memcpy(p1, "-", 2);
    memcpy(p2, "-", 2);

    string<arena> r = "";
    sb_adds(&r, "commit ");
    sb_adds(&r, sha);
    sb_addc(&r, ' ');
    sb_adds(&r, p1);
    sb_addc(&r, ' ');
    sb_adds(&r, p2);
    sb_addc(&r, ' ');
    sb_addint(&r, ts);
    sb_addc(&r, ' ');
    str_eadd(&r, db->head);
    sb_addc(&r, ' ');
    str_eadd(&r, msg);
    log_record(db, &r);
    for (int i = 0; i < snap.nent; i++) {
        string<arena> e = "";
        sb_adds(&e, "entry ");
        sb_adds(&e, sha);
        sb_addc(&e, ' ');
        str_eadd(&e, snap.ent[i].key);
        sb_addc(&e, ' ');
        sb_adds(&e, snap.ent[i].blob);
        log_record(db, &e);
        
    }
    string<arena> rr = "";
    sb_adds(&rr, "ref ");
    str_eadd(&rr, db->head);
    sb_addc(&rr, ' ');
    sb_adds(&rr, sha);
    log_record(db, &rr);
    string<arena> cl = "";
    sb_adds(&cl, "clear");
    log_record(db, &cl);

    add_commit_record(db, sha, p1, p2, ts, db->head, msg);
    Commit *nc = db->commit_at(db->ncommits() - 1);
    for (int i = 0; i < snap.nent; i++) tree_put(db, nc, snap.ent[i].key, snap.ent[i].blob);
    ref_set(db, db->head, sha);
    stage_clear(db);

    char tbuf[64];
    fmt_time(ts, tbuf, sizeof(tbuf));
    printf("[%s %.7s] %s\n", db->head, sha, msg);
    printf(" %d file(s), %s\n", nc->nent, tbuf);
    
    return 0;
}

static void print_commit_header(Db *db, Commit *c, int oneline) {
    char tbuf[64];
    fmt_time(c->ts, tbuf, sizeof(tbuf));
    if (oneline) {
        printf("%.7s ", c->sha);
        for (int i = 0; i < db->nrefs(); i++) {
            if (strcmp(db->ref_at(i)->sha, c->sha) == 0) {
                if (strcmp(db->ref_at(i)->name, db->head) == 0) printf("(HEAD -> %s) ", db->ref_at(i)->name);
                else printf("(%s) ", db->ref_at(i)->name);
            }
        }
        printf("%s\n", c->msg);
    } else {
        printf("commit %s", c->sha);
        for (int i = 0; i < db->nrefs(); i++) {
            if (strcmp(db->ref_at(i)->sha, c->sha) == 0) {
                if (strcmp(db->ref_at(i)->name, db->head) == 0) printf(" (HEAD -> %s)", db->ref_at(i)->name);
                else printf(" (%s)", db->ref_at(i)->name);
            }
        }
        printf("\nDate:   %s\nBranch: %s\n", tbuf, c->branch);
        if (c->p2[0] != 0 && strcmp(c->p2, "-") != 0) printf("Merge:  %.7s %.7s\n", c->p1, c->p2);
        printf("\n    %s\n\n", c->msg);
    }
}

static int cmd_log(Db *db, int argc, char **argv) {
    int oneline = 0, all = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--oneline") == 0) oneline = 1;
        else if (strcmp(argv[i], "--all") == 0) all = 1;
        else return fail("usage: log [--oneline] [--all]");
    }
    if (all) {
        for (int i = db->ncommits() - 1; i >= 0; i--) print_commit_header(db, db->commit_at(i), oneline);
        return 0;
    }
    Commit *c = head_commit(db);
    if (!c) { printf("no commits yet on '%s'\n", db->head[0] ? db->head : "(none)"); return 0; }
    /* every commit reachable from HEAD (first and second parents), newest first */
    char seen[8192];
    int stack[8192];
    memset(seen, 0, sizeof(seen));
    int limit = db->ncommits() < 8192 ? db->ncommits() : 8192;
    int sp = 0;
    stack[sp++] = commit_find(db, c->sha);
    while (sp > 0) {
        int i = stack[--sp];
        if (i < 0 || i >= limit || seen[i]) continue;
        seen[i] = 1;
        Commit *cc = db->commit_at(i);
        const char *ps[2] = { cc->p1, cc->p2 };
        for (int k = 0; k < 2; k++) {
            if (ps[k][0] == 0 || strcmp(ps[k], "-") == 0) continue;
            int pi = commit_find(db, ps[k]);
            if (pi >= 0 && sp < 8192) stack[sp++] = pi;
        }
    }
    for (int i = limit - 1; i >= 0; i--)
        if (seen[i]) print_commit_header(db, db->commit_at(i), oneline);
    return 0;
}

static int resolve_commit(Db *db, const char *spec) {
    if (strcmp(spec, "HEAD") == 0) return head_idx(db) >= 0 ? commit_find(db, db->ref_at(head_idx(db))->sha) : -1;
    int ri = ref_find(db, spec);
    if (ri >= 0) return commit_find(db, db->ref_at(ri)->sha);
    if (is_sha(spec)) return commit_find(db, spec);
    /* short hex prefix */
    size_t n = strlen(spec);
    int hexish = n >= 4 && n <= SHA_LEN;
    for (size_t i = 0; i < n && hexish; i++) {
        char c = spec[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) hexish = 0;
    }
    if (hexish) return commit_find(db, spec);
    return -1;
}

static int cmd_show(Db *db, int argc, char **argv) {
    if (argc < 1) return fail("usage: show <commit> [key]");
    int ci = resolve_commit(db, argv[0]);
    if (ci < 0) return fail("unknown commit or branch: %s", argv[0]);
    Commit *c = db->commit_at(ci);
    if (argc >= 2) {
        const char *b = tree_get(db, c, argv[1]);
        if (!b) return fail("no such record '%s' in %.7s", argv[1], c->sha);
        int len = 0;
        const char *data = blob_data(db, b, &len);
        write_all(stdout, data, (size_t)len);
        if (len == 0 || data[len - 1] != '\n') fputc('\n', stdout);
        return 0;
    }
    print_commit_header(db, c, 0);
    printf("Tree (%d record(s)):\n", c->nent);
    for (int i = 0; i < c->nent; i++) {
        int len = 0;
        blob_data(db, c->ent[i].blob, &len);
        printf("  %s  %6d  %s\n", c->ent[i].blob, len, c->ent[i].key);
    }
    return 0;
}

/* diff two trees (a may be null = empty tree) */
static int diff_trees(Db *db, Commit *a, Commit *b, string<arena> *out) {
    vector<char*, arena> kk;
    if (a) for (int i = 0; i < a->nent; i++) keys_add(db, &kk, a->ent[i].key);
    for (int i = 0; i < b->nent; i++) keys_add(db, &kk, b->ent[i].key);
    keys_sort(&kk);
    int changed = 0;
    for (int i = 0; i < (int)kk.length(); i++) {
        const char *key = kk.at((size_t)i);
        const char *ba = tree_get(db, a, key);
        const char *bb = tree_get(db, b, key);
        if (ba && bb && strcmp(ba, bb) == 0) continue;
        changed++;
        int la = 0, lb = 0;
        const char *da = ba ? blob_data(db, ba, &la) : "";
        const char *dbb = bb ? blob_data(db, bb, &lb) : "";
        diff_one(out, key, da, la, dbb, lb);
    }
    keys_free(&kk);
    return changed;
}

static Commit *working_tree(Db *db) {
    static Commit w;
    memset(&w, 0, sizeof(w));
    Commit *h = head_commit(db);
    if (h) for (int i = 0; i < h->nent; i++) tree_put(db, &w, h->ent[i].key, h->ent[i].blob);
    for (int i = 0; i < db->nstage(); i++) {
        Stage *st = db->stage_at(i);
        if (st->blob[0] == 0) tree_del(&w, st->key);
        else tree_put(db, &w, st->key, st->blob);
    }
    qsort(w.ent, (size_t)w.nent, sizeof(Entry), cmp_entry);
    return &w;
}

static int cmd_diff(Db *db, int argc, char **argv) {
    string<arena> out = "";
    int changed = 0;
    if (argc == 0) {
        Commit *h = head_commit(db);
        Commit *w = working_tree(db);
        changed = diff_trees(db, h, w, &out);
        if (changed == 0) printf("no changes between HEAD and the working tree\n");
    } else if (argc == 1) {
        int ci = resolve_commit(db, argv[0]);
        if (ci < 0) return fail("unknown commit or branch: %s", argv[0]);
        Commit *w = working_tree(db);
        changed = diff_trees(db, db->commit_at(ci), w, &out);
        if (changed == 0) printf("no changes between %s and the working tree\n", argv[0]);
    } else {
        int ai = resolve_commit(db, argv[0]);
        int bi = resolve_commit(db, argv[1]);
        if (ai < 0) return fail("unknown commit or branch: %s", argv[0]);
        if (bi < 0) return fail("unknown commit or branch: %s", argv[1]);
        changed = diff_trees(db, db->commit_at(ai), db->commit_at(bi), &out);
        if (changed == 0) printf("no changes between %s and %s\n", argv[0], argv[1]);
    }
    if ((int)out.length()) write_all(stdout, out.c_str(), (size_t)(int)out.length());
    return 0;
}

static int cmd_branch(Db *db, int argc, char **argv) {
    if (argc == 0) {
        for (int i = 0; i < db->nrefs(); i++) {
            printf("%s%s\n", strcmp(db->ref_at(i)->name, db->head) == 0 ? "* " : "  ", db->ref_at(i)->name);
        }
        return 0;
    }
    if (strcmp(argv[0], "-d") == 0) {
        if (argc < 2) return fail("usage: branch -d <name>");
        if (strcmp(argv[1], db->head) == 0) return fail("cannot delete the checked-out branch '%s'", argv[1]);
        int i = ref_find(db, argv[1]);
        if (i < 0) return fail("no such branch: %s", argv[1]);
        /* the ref can only be removed by a tombstone in the log */
        Stage tmp;
        (void)tmp;
        string<arena> r = "";
        sb_adds(&r, "unref ");
        sb_adds(&r, argv[1]);
        log_record(db, &r);
        db->refs.erase((size_t)i);
        printf("Deleted branch %s\n", argv[1]);
        return 0;
    }
    if (argc > 1) return fail("usage: branch [name | -d name]");
    Commit *h = head_commit(db);
    if (!h) return fail("no commits yet: nothing to branch from");
    if (ref_find(db, argv[0]) >= 0) return fail("branch '%s' already exists", argv[0]);
    string<arena> r = "";
    sb_adds(&r, "ref ");
    str_eadd(&r, argv[0]);
    sb_addc(&r, ' ');
    sb_adds(&r, h->sha);
    log_record(db, &r);
    ref_set(db, argv[0], h->sha);
    printf("Created branch %s at %.7s\n", argv[0], h->sha);
    return 0;
}

static int cmd_checkout(Db *db, int argc, char **argv) {
    int force = 0;
    const char *name = nullptr;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--force") == 0) force = 1;
        else if (!name) name = argv[i];
        else return fail("usage: checkout <branch> [--force]");
    }
    if (!name) return fail("usage: checkout <branch> [--force]");
    int i = ref_find(db, name);
    if (i < 0) return fail("no such branch: %s", name);
    if (db->ref_at(i)->sha[0] == 0) return fail("branch '%s' has no commits", name);
    if (strcmp(name, db->head) == 0) { printf("Already on '%s'\n", name); return 0; }
    if (!force && !stage_is_clean(db)) {
        return fail("you have staged changes; commit them or use 'checkout %s --force'", name);
    }
    if (db->nstage()) {
        string<arena> r = "";
        sb_adds(&r, "clear");
        log_record(db, &r);
        stage_clear(db);
    }
    snprintf(db->head, sizeof(db->head), "%s", name);
    string<arena> r = "";
    sb_adds(&r, "head ");
    str_eadd(&r, name);
    log_record(db, &r);
    printf("Switched to branch '%s' (%.7s)\n", name, db->ref_at(i)->sha);
    return 0;
}

static int is_ancestor(Db *db, const char *anc, const char *desc) {
    if (strcmp(anc, desc) == 0) return 1;
    /* BFS up from desc */
    const char *queue[4096];
    int qn = 0;
    queue[qn++] = desc;
    int seen = 0;
    while (seen < qn) {
        const char *cur = queue[seen++];
        int ci = commit_find(db, cur);
        if (ci < 0) continue;
        Commit *c = db->commit_at(ci);
        const char *ps[2] = { c->p1, c->p2 };
        for (int k = 0; k < 2; k++) {
            if (ps[k][0] == 0 || strcmp(ps[k], "-") == 0) continue;
            if (strcmp(ps[k], anc) == 0) return 1;
            if (qn < 4096) queue[qn++] = ps[k];
        }
    }
    return 0;
}

static int find_merge_base(Db *db, const char *a, const char *b) {
    /* all ancestors of a */
    static char set[4096][SHA_LEN + 1];
    int nset = 0;
    const char *queue[4096];
    int qn = 0;
    queue[qn++] = a;
    int seen = 0;
    while (seen < qn) {
        const char *cur = queue[seen++];
        int dup = 0;
        for (int i = 0; i < nset; i++) if (strcmp(set[i], cur) == 0) { dup = 1; break; }
        if (dup) continue;
        snprintf(set[nset++], SHA_LEN + 1, "%s", cur);
        int ci = commit_find(db, cur);
        if (ci < 0) continue;
        Commit *c = db->commit_at(ci);
        if (c->p1[0] && strcmp(c->p1, "-") != 0 && qn < 4096) queue[qn++] = c->p1;
        if (c->p2[0] && strcmp(c->p2, "-") != 0 && qn < 4096) queue[qn++] = c->p2;
    }
    /* BFS from b to the nearest common ancestor */
    qn = 0;
    seen = 0;
    queue[qn++] = b;
    while (seen < qn) {
        const char *cur = queue[seen++];
        for (int i = 0; i < nset; i++)
            if (strcmp(set[i], cur) == 0) return commit_find(db, cur);
        int ci = commit_find(db, cur);
        if (ci < 0) continue;
        Commit *c = db->commit_at(ci);
        if (c->p1[0] && strcmp(c->p1, "-") != 0 && qn < 4096) queue[qn++] = c->p1;
        if (c->p2[0] && strcmp(c->p2, "-") != 0 && qn < 4096) queue[qn++] = c->p2;
    }
    return -1;
}

static int cmd_merge(Db *db, int argc, char **argv) {
    if (argc < 1) return fail("usage: merge <branch>");
    const char *them_name = argv[0];
    int ri = ref_find(db, them_name);
    if (ri < 0) return fail("no such branch: %s", them_name);
    Commit *ours = head_commit(db);
    if (!ours) return fail("no commits on the current branch");
    Commit *theirs = db->commit_at(commit_find(db, db->ref_at(ri)->sha));
    if (!stage_is_clean(db)) return fail("you have staged changes; commit or unstage them first");

    if (strcmp(ours->sha, theirs->sha) == 0) { printf("Already up to date.\n"); return 0; }
    if (is_ancestor(db, theirs->sha, ours->sha)) {
        printf("Already up to date (%s is an ancestor of %s).\n", them_name, db->head);
        return 0;
    }
    if (is_ancestor(db, ours->sha, theirs->sha)) {
        /* fast-forward */
        string<arena> r = "";
        sb_adds(&r, "ref ");
        str_eadd(&r, db->head);
        sb_addc(&r, ' ');
        sb_adds(&r, theirs->sha);
        log_record(db, &r);
        ref_set(db, db->head, theirs->sha);
        printf("Fast-forward %s -> %.7s\n", db->head, theirs->sha);
        printf(" %d record(s) now visible\n", theirs->nent);
        return 0;
    }

    int basei = find_merge_base(db, ours->sha, theirs->sha);
    Commit *base = basei >= 0 ? db->commit_at(basei) : nullptr;
    if (base) printf("Merge base: %.7s\n", base->sha);

    vector<char*, arena> kk;
    if (base) for (int i = 0; i < base->nent; i++) keys_add(db, &kk, base->ent[i].key);
    for (int i = 0; i < ours->nent; i++) keys_add(db, &kk, ours->ent[i].key);
    for (int i = 0; i < theirs->nent; i++) keys_add(db, &kk, theirs->ent[i].key);
    keys_sort(&kk);

    /* first pass: find conflicts */
    int nconf = 0, ntake = 0;
    for (int i = 0; i < (int)kk.length(); i++) {
        const char *key = kk.at((size_t)i);
        const char *b = tree_get(db, base, key);
        const char *o = tree_get(db, ours, key);
        const char *t = tree_get(db, theirs, key);
        int ob = o && b ? strcmp(o, b) == 0 : (o == nullptr && b == nullptr);
        int tb = t && b ? strcmp(t, b) == 0 : (t == nullptr && b == nullptr);
        int ot = o && t ? strcmp(o, t) == 0 : (o == nullptr && t == nullptr);
        if (ot) continue;
        if (ob) { ntake++; continue; }
        if (tb) continue;
        /* conflict: both sides changed the record differently */
        nconf++;
        printf("CONFLICT (content): %s\n", key);
        int bl = 0, ol = 0, tl = 0;
        const char *bd = b ? blob_data(db, b, &bl) : nullptr;
        const char *od = o ? blob_data(db, o, &ol) : nullptr;
        const char *td = t ? blob_data(db, t, &tl) : nullptr;
        printf("  base  : %s", bd ? "" : "(absent)\n");
        if (bd) print_escaped_line(bd, bl);
        printf("  ours  : %s", od ? "" : "(absent)\n");
        if (od) print_escaped_line(od, ol);
        printf("  theirs: %s", td ? "" : "(absent)\n");
        if (td) print_escaped_line(td, tl);
    }
    keys_free(&kk);
    if (nconf > 0) {
        printf("Automatic merge failed; %d conflict(s). Resolve with 'set'/'rm' and commit.\n", nconf);
        return 1;
    }

    /* clean 3-way merge: rebuild merged tree and commit with two parents */
    Commit m2;
    memset(&m2, 0, sizeof(m2));
    vector<char*, arena> k2;
    if (base) for (int i = 0; i < base->nent; i++) keys_add(db, &k2, base->ent[i].key);
    for (int i = 0; i < ours->nent; i++) keys_add(db, &k2, ours->ent[i].key);
    for (int i = 0; i < theirs->nent; i++) keys_add(db, &k2, theirs->ent[i].key);
    keys_sort(&k2);
    for (int i = 0; i < (int)k2.length(); i++) {
        const char *key = k2.at((size_t)i);
        const char *b = tree_get(db, base, key);
        const char *o = tree_get(db, ours, key);
        const char *t = tree_get(db, theirs, key);
        int ob = o && b ? strcmp(o, b) == 0 : (o == nullptr && b == nullptr);
        int tb = t && b ? strcmp(t, b) == 0 : (t == nullptr && b == nullptr);
        int ot = o && t ? strcmp(o, t) == 0 : (o == nullptr && t == nullptr);
        if (ot) { if (o) tree_put(db, &m2, key, o); }
        else if (ob) { if (t) tree_put(db, &m2, key, t); }
        else if (tb) { if (o) tree_put(db, &m2, key, o); }
    }
    keys_free(&k2);
    qsort(m2.ent, (size_t)m2.nent, sizeof(Entry), cmp_entry);
    long ts = (long)time(nullptr);
    char msg[256];
    snprintf(msg, sizeof(msg), "Merge branch '%s' into %s", them_name, db->head);
    string<arena> hb = "";
    sb_adds(&hb, "merge\n");
    sb_adds(&hb, ours->sha);
    sb_addc(&hb, '\n');
    sb_adds(&hb, theirs->sha);
    sb_addc(&hb, '\n');
    sb_addint(&hb, ts);
    sb_addc(&hb, '\n');
    sb_adds(&hb, msg);
    sb_addc(&hb, '\n');
    for (int i = 0; i < m2.nent; i++) {
        sb_adds(&hb, m2.ent[i].key);
        sb_addc(&hb, '=');
        sb_adds(&hb, m2.ent[i].blob);
        sb_addc(&hb, '\n');
    }
    char sha[SHA_LEN + 1];
    hash_hex(hb.c_str(), (int)hb.length(), sha);

    string<arena> r = "";
    sb_adds(&r, "commit ");
    sb_adds(&r, sha);
    sb_addc(&r, ' ');
    sb_adds(&r, ours->sha);
    sb_addc(&r, ' ');
    sb_adds(&r, theirs->sha);
    sb_addc(&r, ' ');
    sb_addint(&r, ts);
    sb_addc(&r, ' ');
    str_eadd(&r, db->head);
    sb_addc(&r, ' ');
    str_eadd(&r, msg);
    log_record(db, &r);
    for (int i = 0; i < m2.nent; i++) {
        string<arena> e = "";
        sb_adds(&e, "entry ");
        sb_adds(&e, sha);
        sb_addc(&e, ' ');
        str_eadd(&e, m2.ent[i].key);
        sb_addc(&e, ' ');
        sb_adds(&e, m2.ent[i].blob);
        log_record(db, &e);
        
    }
    string<arena> rr = "";
    sb_adds(&rr, "ref ");
    str_eadd(&rr, db->head);
    sb_addc(&rr, ' ');
    sb_adds(&rr, sha);
    log_record(db, &rr);
    add_commit_record(db, sha, ours->sha, theirs->sha, ts, db->head, msg);
    Commit *nc = db->commit_at(db->ncommits() - 1);
    for (int i = 0; i < m2.nent; i++) tree_put(db, nc, m2.ent[i].key, m2.ent[i].blob);
    ref_set(db, db->head, sha);
    printf("Merge made by 3-way merge: %d record(s), %d taken from '%s'\n", nc->nent, ntake, them_name);
    printf("[%s %.7s] %s\n", db->head, sha, msg);
    
    return 0;
}

static int cmd_restore(Db *db, int argc, char **argv) {
    if (argc < 1) return fail("usage: restore <commit> [key]");
    int ci = resolve_commit(db, argv[0]);
    if (ci < 0) return fail("unknown commit or branch: %s", argv[0]);
    Commit *c = db->commit_at(ci);
    int n = 0;
    if (argc >= 2) {
        const char *b = tree_get(db, c, argv[1]);
        Stage *st = stage_find(db, argv[1]);
        string<arena> r = "";
        sb_adds(&r, "stage ");
        str_eadd(&r, argv[1]);
        if (b) { sb_addc(&r, ' '); sb_adds(&r, b); stage_set(db, argv[1], b); }
        else { sb_adds(&r, " -"); stage_set(db, argv[1], nullptr); }
        log_record(db, &r);
        printf("Restored %s from %.7s\n", argv[1], c->sha);
        return 0;
    }
    /* whole tree: stage every difference between the target tree and the working tree */
    vector<char*, arena> kk;
    for (int i = 0; i < c->nent; i++) keys_add(db, &kk, c->ent[i].key);
    Commit *h = head_commit(db);
    if (h) for (int i = 0; i < h->nent; i++) keys_add(db, &kk, h->ent[i].key);
    for (int i = 0; i < db->nstage(); i++) keys_add(db, &kk, db->stage_at(i)->key);
    keys_sort(&kk);
    for (int i = 0; i < (int)kk.length(); i++) {
        const char *key = kk.at((size_t)i);
        const char *want = tree_get(db, c, key);
        Stage *st = stage_find(db, key);
        const char *have = st ? (st->blob[0] ? st->blob : nullptr) : tree_get(db, h, key);
        if (want == have || (want && have && strcmp(want, have) == 0)) continue;
        string<arena> r = "";
        sb_adds(&r, "stage ");
        str_eadd(&r, key);
        if (want) { sb_addc(&r, ' '); sb_adds(&r, want); stage_set(db, key, want); }
        else { sb_adds(&r, " -"); stage_set(db, key, nullptr); }
        log_record(db, &r);
        n++;
    }
    keys_free(&kk);
    printf("Restored %d record(s) from %.7s into the staging area\n", n, c->sha);
    return 0;
}

static int cmd_compact(Db *db) {
    FILE *probe = fopen(db->path, "rb");
    long before = 0;
    if (probe) { fseek(probe, 0, SEEK_END); before = ftell(probe); fclose(probe); }
    string<arena> out = "";
    sb_adds(&out, "CDB1\n");
    /* blobs referenced by any commit tree */
    for (int i = 0; i < db->nblobs(); i++) {
        int used = 0;
        for (int c = 0; c < db->ncommits() && !used; c++) {
            Commit *cc = db->commit_at(c);
            for (int e = 0; e < cc->nent; e++)
                if (strcmp(cc->ent[e].blob, db->blob_at(i)->sha) == 0) { used = 1; break; }
        }
        if (!used) continue;
        sb_adds(&out, "blob ");
        sb_adds(&out, db->blob_at(i)->sha);
        sb_addc(&out, ' ');
        str_escape(&out, db->blob_at(i)->data, db->blob_at(i)->len);
        sb_addc(&out, '\n');
    }
    for (int i = 0; i < db->ncommits(); i++) {
        Commit *c = db->commit_at(i);
        string<arena> line = "";
        sb_adds(&line, "commit ");
        sb_adds(&line, c->sha);
        sb_addc(&line, ' ');
        sb_adds(&line, c->p1[0] ? c->p1 : "-");
        sb_addc(&line, ' ');
        sb_adds(&line, c->p2[0] ? c->p2 : "-");
        sb_addc(&line, ' ');
        sb_addint(&line, c->ts);
        sb_addc(&line, ' ');
        str_eadd(&line, c->branch);
        sb_addc(&line, ' ');
        str_eadd(&line, c->msg);
        sb_addc(&line, '\n');
        sb_addn(&out, line.c_str(), (int)line.length());
        
        for (int e = 0; e < c->nent; e++) {
            string<arena> el = "";
            sb_adds(&el, "entry ");
            sb_adds(&el, c->sha);
            sb_addc(&el, ' ');
            str_eadd(&el, c->ent[e].key);
            sb_addc(&el, ' ');
            sb_adds(&el, c->ent[e].blob);
            sb_addc(&el, '\n');
            sb_addn(&out, el.c_str(), (int)el.length());
            
        }
    }
    for (int i = 0; i < db->nrefs(); i++) {
        if (db->ref_at(i)->sha[0] == 0) continue;
        sb_adds(&out, "ref ");
        sb_adds(&out, db->ref_at(i)->name);
        sb_addc(&out, ' ');
        sb_adds(&out, db->ref_at(i)->sha);
        sb_addc(&out, '\n');
    }
    sb_adds(&out, "head ");
    sb_adds(&out, db->head);
    sb_addc(&out, '\n');
    for (int i = 0; i < db->nstage(); i++) {
        string<arena> sl = "";
        sb_adds(&sl, "stage ");
        str_eadd(&sl, db->stage_at(i)->key);
        sb_addc(&sl, ' ');
        sb_adds(&sl, db->stage_at(i)->blob[0] ? db->stage_at(i)->blob : "-");
        sb_addc(&sl, '\n');
        sb_addn(&out, sl.c_str(), (int)sl.length());
        
    }
    FILE *fp = fopen(db->path, "wb");
    if (!fp) return fail("cannot rewrite %s", db->path);
    write_all(fp, out.c_str(), (size_t)(int)out.length());
    fclose(fp);
    printf("compacted %s: %ld -> %d bytes\n", db->path, before, (int)out.length());
    return 0;
}

static int cmd_verify(Db *db) {
    int problems = 0;
    for (int i = 0; i < db->ncommits(); i++) {
        Commit *c = db->commit_at(i);
        for (int e = 0; e < c->nent; e++) {
            if (blob_find(db, c->ent[e].blob) < 0) {
                printf("missing blob %s for %s in commit %.7s\n", c->ent[e].blob, c->ent[e].key, c->sha);
                problems++;
            }
        }
        if (c->p1[0] && strcmp(c->p1, "-") != 0 && commit_find(db, c->p1) < 0) {
            printf("commit %.7s has a missing parent %.7s\n", c->sha, c->p1);
            problems++;
        }
    }
    for (int i = 0; i < db->nrefs(); i++) {
        if (db->ref_at(i)->sha[0] && commit_find(db, db->ref_at(i)->sha) < 0) {
            printf("branch %s points at a missing commit\n", db->ref_at(i)->name);
            problems++;
        }
    }
    printf("verified %d commit(s), %d blob(s), %d branch(es): %s\n", db->ncommits(), db->nblobs(), db->nrefs(),
           problems == 0 ? "OK" : "PROBLEMS");
    return problems == 0 ? 0 : 1;
}

static int cmd_stats(Db *db) {
    printf("database: %s\n", db->path);
    printf("head:     %s\n", db->head);
    printf("commits:  %d\n", db->ncommits());
    printf("blobs:    %d\n", db->nblobs());
    printf("branches: %d\n", db->nrefs());
    printf("staged:   %d\n", db->nstage());
    return 0;
}

static void usage(void) {
    printf(
        "cplusdb — a single-file Git-style record database (C+)\n"
        "\n"
        "usage: cplusdb <file.cdb> <command> [args]\n"
        "\n"
        "  init                          create a new database\n"
        "  set <key> <value...>          stage a record (or --from-file <path>)\n"
        "  rm <key>                      stage a deletion\n"
        "  unstage <key>                 drop a staged change\n"
        "  status                        show staged changes\n"
        "  commit -m <msg>               snapshot the working tree\n"
        "  log [--oneline] [--all]       commit history\n"
        "  show <commit> [key]           commit header + tree, or one record's content\n"
        "  diff [<a> [<b>]]              working tree vs HEAD, or commit vs commit\n"
        "  branch [name | -d name]       list / create / delete branches\n"
        "  checkout <branch> [--force]   switch branches\n"
        "  merge <branch>                fast-forward or 3-way merge with conflict report\n"
        "  restore <commit> [key]        stage a record (or whole tree) from a commit\n"
        "  compact                       rewrite the log down to live state\n"
        "  verify                        check blob/parent/ref integrity\n"
        "  stats                         database counters\n"
        "  shell                         interactive shell (also: help, exit)\n");
}

/* shell arguments: a CTL vector of borrowed/arena-owned strings */

static void av_push(vector<char*, arena> *a, char *s) { a->push(s); }

static int run_command(Db *db, vector<char*, arena> *av);

static int cmd_shell(Db *db) {
    char line[4096];
    db->in_shell = 1;
    printf("cplusdb shell on %s (branch %s). Type 'help' or 'exit'.\n", db->path, db->head);
    for (;;) {
        printf("cplusdb> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        int n = (int)strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        /* tokenize with double-quote support */
        vector<char*, arena> av;
        int i = 0;
        while (i < n) {
            while (i < n && (line[i] == ' ' || line[i] == '\t')) i++;
            if (i >= n) break;
            string<arena> tok = "";
            if (line[i] == '"') {
                i++;
                while (i < n && line[i] != '"') { sb_addc(&tok, line[i]); i++; }
                if (i < n) i++;
            } else {
                while (i < n && line[i] != ' ' && line[i] != '\t') { sb_addc(&tok, line[i]); i++; }
            }
            av_push(&av, db->dup(tok.c_str()));
            tok.drop();
        }
        if (av.length() == 0) { av.drop(); continue; }
        if (strcmp(av.at(0), "exit") == 0 || strcmp(av.at(0), "quit") == 0) { av.drop(); break; }
        run_command(db, &av);
        av.drop();
    }
    db->in_shell = 0;
    printf("bye\n");
    return 0;
}

static int run_command(Db *db, vector<char*, arena> *av) {
    const char *cmd = av->at(0);
    int argc = (int)av->length() - 1;
    char *argv[64];
    for (int k = 0; k < argc && k < 64; k++) argv[k] = av->at((size_t)(k + 1));
    if (strcmp(cmd, "init") == 0) return cmd_init(db);
    if (strcmp(cmd, "set") == 0) return cmd_set(db, argc, argv);
    if (strcmp(cmd, "rm") == 0) return cmd_rm(db, argc, argv);
    if (strcmp(cmd, "unstage") == 0) return cmd_unstage(db, argc, argv);
    if (strcmp(cmd, "status") == 0) return cmd_status(db);
    if (strcmp(cmd, "commit") == 0) return cmd_commit(db, argc, argv);
    if (strcmp(cmd, "log") == 0) return cmd_log(db, argc, argv);
    if (strcmp(cmd, "show") == 0) return cmd_show(db, argc, argv);
    if (strcmp(cmd, "diff") == 0) return cmd_diff(db, argc, argv);
    if (strcmp(cmd, "branch") == 0) return cmd_branch(db, argc, argv);
    if (strcmp(cmd, "checkout") == 0) return cmd_checkout(db, argc, argv);
    if (strcmp(cmd, "merge") == 0) return cmd_merge(db, argc, argv);
    if (strcmp(cmd, "restore") == 0) return cmd_restore(db, argc, argv);
    if (strcmp(cmd, "compact") == 0) return cmd_compact(db);
    if (strcmp(cmd, "verify") == 0) return cmd_verify(db);
    if (strcmp(cmd, "stats") == 0) return cmd_stats(db);
    if (strcmp(cmd, "shell") == 0) return cmd_shell(db);
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0) { usage(); return 0; }
    return fail("unknown command '%s' (try 'help')", cmd);
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(); return 2; }
    if (strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--help") == 0) { usage(); return 0; }
    if (strcmp(argv[1], "--version") == 0) { printf("cplusdb 0.1.0\n"); return 0; }

    Db db = Db();
    if (!db.is_ready()) { fprintf(stderr, "cplusdb: cannot allocate the database arena\n"); return 2; }
    snprintf(db.path, sizeof(db.path), "%s", argv[1]);
    snprintf(db.head, sizeof(db.head), "main");

    int is_init = (argc >= 3 && strcmp(argv[2], "init") == 0);
    if (!is_init) {
        int r = load_db(&db, argv[1]);
        if (r == 0) return fail("'%s' does not exist (run 'cplusdb %s init')", argv[1], argv[1]);
        if (r < 0) return 1;
    }
    if (argc < 3) { usage(); return 2; }

    vector<char*, arena> av;
    for (int i = 2; i < argc; i++) av_push(&av, argv[i]);
    int rc = run_command(&db, &av);
    av.drop();
    return rc;
}
