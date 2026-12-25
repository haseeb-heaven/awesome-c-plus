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
#include "cplus/cplus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* small string buffer                                                 */
/* ------------------------------------------------------------------ */

typedef struct { char *p; int len, cap; } Str;

static void str_init(Str *s) { s->p = nullptr; s->len = 0; s->cap = 0; }

static void str_reserve(Str *s, int extra) {
    if (s->len + extra + 1 > s->cap) {
        int nc = s->cap ? s->cap * 2 : 256;
        while (nc < s->len + extra + 1) nc *= 2;
        char *np = (char *)realloc(s->p, (size_t)nc);
        if (!np) { fprintf(stderr, "cplusdb: out of memory\n"); exit(2); }
        s->p = np;
        s->cap = nc;
    }
}
static void str_addn(Str *s, const char *p, int n) {
    str_reserve(s, n);
    memcpy(s->p + s->len, p, (size_t)n);
    s->len += n;
    s->p[s->len] = 0;
}
static void str_adds(Str *s, const char *p) { str_addn(s, p, (int)strlen(p)); }
static void str_addc(Str *s, char c) { str_addn(s, &c, 1); }
static void str_addint(Str *s, long v) {
    char tmp[24];
    int k = 0;
    unsigned long u;
    if (v < 0) { str_addc(s, '-'); u = (unsigned long)(-(v + 1)) + 1ul; } else u = (unsigned long)v;
    do { tmp[k++] = (char)('0' + (int)(u % 10ul)); u /= 10ul; } while (u);
    while (k > 0) str_addc(s, tmp[--k]);
}
static void str_clear(Str *s) { s->len = 0; if (s->p) s->p[0] = 0; }
static char *str_dup(Str *s) {
    char *r = (char *)malloc((size_t)s->len + 1);
    if (!r) { fprintf(stderr, "cplusdb: out of memory\n"); exit(2); }
    if (s->len) memcpy(r, s->p, (size_t)s->len);
    r[s->len] = 0;
    return r;
}

static char *xdup(const char *s) {
    size_t n = strlen(s);
    char *r = (char *)malloc(n + 1);
    if (!r) { fprintf(stderr, "cplusdb: out of memory\n"); exit(2); }
    memcpy(r, s, n + 1);
    return r;
}
static char *xdupn(const char *s, int n) {
    char *r = (char *)malloc((size_t)n + 1);
    if (!r) { fprintf(stderr, "cplusdb: out of memory\n"); exit(2); }
    memcpy(r, s, (size_t)n);
    r[n] = 0;
    return r;
}
static void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n);
    if (!q && n) { fprintf(stderr, "cplusdb: out of memory\n"); exit(2); }
    return q;
}

/* escaping for the line-oriented record log: no whitespace inside a field */
static void str_escape(Str *s, const char *p, int len) {
    static const char *hex = "0123456789ABCDEF";
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c <= 0x20 || c == 0x7f || c == '%') {
            str_addc(s, '%');
            str_addc(s, hex[c >> 4]);
            str_addc(s, hex[c & 15]);
        } else str_addc(s, (char)c);
    }
}

static char *str_unhex(const char *p, int len) {
    Str out;
    str_init(&out);
    for (int i = 0; i < len; i++) {
        if (p[i] == '%' && i + 2 < len) {
            int hi = -1, lo = -1;
            char a = p[i + 1], b = p[i + 2];
            if (a >= '0' && a <= '9') hi = a - '0'; else if (a >= 'A' && a <= 'F') hi = a - 'A' + 10;
            if (b >= '0' && b <= '9') lo = b - '0'; else if (b >= 'A' && b <= 'F') lo = b - 'A' + 10;
            if (hi >= 0 && lo >= 0) { str_addc(&out, (char)(hi * 16 + lo)); i += 2; continue; }
        }
        str_addc(&out, p[i]);
    }
    str_reserve(&out, 0);
    return str_dup(&out);
}

static void str_eadd(Str *s, const char *cstr) { str_escape(s, cstr, (int)strlen(cstr)); }

/* ------------------------------------------------------------------ */
/* model                                                               */
/* ------------------------------------------------------------------ */

#define SHA_LEN 16

static void write_all(FILE *fp, const void *p, size_t n);

typedef struct { char sha[SHA_LEN + 1]; char *data; int len; } Blob;
typedef struct { char *key; char blob[SHA_LEN + 1]; } Entry;
typedef struct {
    char sha[SHA_LEN + 1];
    char p1[SHA_LEN + 1];
    char p2[SHA_LEN + 1];
    long ts;
    char *branch;
    char *msg;
    Entry *ent;
    int nent, cent;
} Commit;
typedef struct { char *name; char sha[SHA_LEN + 1]; } Ref;
typedef struct { char *key; char blob[SHA_LEN + 1]; } Stage; /* blob "" = deleted */

typedef struct {
    char *path;
    Blob *blobs; int nblob, cblob;
    Commit *commits; int nc, cc;
    Ref *refs; int nr, cr;
    Stage *stage; int ns, cs;
    char head[128];
    int in_shell;
} Db;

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
    for (int i = 0; i < db->nblob; i++)
        if (strcmp(db->blobs[i].sha, sha) == 0) return i;
    return -1;
}

static const char *blob_intern(Db *db, const char *data, int len, char out[SHA_LEN + 1], int *is_new) {
    hash_hex(data, len, out);
    int idx = blob_find(db, out);
    if (idx >= 0) { if (is_new) *is_new = 0; return db->blobs[idx].sha; }
    if (db->nblob == db->cblob) {
        db->cblob = db->cblob ? db->cblob * 2 : 32;
        db->blobs = (Blob *)xrealloc(db->blobs, (size_t)db->cblob * sizeof(Blob));
    }
    Blob *b = &db->blobs[db->nblob++];
    memcpy(b->sha, out, SHA_LEN + 1);
    b->data = xdupn(data, len);
    b->len = len;
    if (is_new) *is_new = 1;
    return b->sha;
}

static int commit_find(Db *db, const char *sha) {
    for (int i = 0; i < db->nc; i++)
        if (strcmp(db->commits[i].sha, sha) == 0) return i;
    /* allow an unambiguous prefix */
    int found = -1, n = 0;
    size_t plen = strlen(sha);
    for (int i = 0; i < db->nc; i++) {
        if (strncmp(db->commits[i].sha, sha, plen) == 0) { found = i; n++; }
    }
    return n == 1 ? found : -1;
}

static int ref_find(Db *db, const char *name) {
    for (int i = 0; i < db->nr; i++)
        if (strcmp(db->refs[i].name, name) == 0) return i;
    return -1;
}

static Ref *ref_set(Db *db, const char *name, const char *sha) {
    int i = ref_find(db, name);
    if (i < 0) {
        if (db->nr == db->cr) {
            db->cr = db->cr ? db->cr * 2 : 8;
            db->refs = (Ref *)xrealloc(db->refs, (size_t)db->cr * sizeof(Ref));
        }
        i = db->nr++;
        db->refs[i].name = xdup(name);
    }
    if (sha) { memcpy(db->refs[i].sha, sha, SHA_LEN + 1); }
    else db->refs[i].sha[0] = 0;
    return &db->refs[i];
}

static int head_idx(Db *db) { return ref_find(db, db->head); }
static Commit *head_commit(Db *db) {
    int i = head_idx(db);
    if (i < 0 || db->refs[i].sha[0] == 0) return nullptr;
    int ci = commit_find(db, db->refs[i].sha);
    return ci >= 0 ? &db->commits[ci] : nullptr;
}

static const char *tree_get(Commit *c, const char *key) {
    if (!c) return nullptr;
    for (int i = 0; i < c->nent; i++)
        if (strcmp(c->ent[i].key, key) == 0) return c->ent[i].blob;
    return nullptr;
}

static void tree_put(Commit *c, const char *key, const char *blob) {
    for (int i = 0; i < c->nent; i++) {
        if (strcmp(c->ent[i].key, key) == 0) { memcpy(c->ent[i].blob, blob, SHA_LEN + 1); return; }
    }
    if (c->nent == c->cent) {
        c->cent = c->cent ? c->cent * 2 : 8;
        c->ent = (Entry *)xrealloc(c->ent, (size_t)c->cent * sizeof(Entry));
    }
    c->ent[c->nent].key = xdup(key);
    memcpy(c->ent[c->nent].blob, blob, SHA_LEN + 1);
    c->nent++;
}

static void tree_del(Commit *c, const char *key) {
    for (int i = 0; i < c->nent; i++) {
        if (strcmp(c->ent[i].key, key) == 0) {
            free(c->ent[i].key);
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
static Stage *stage_find(Db *db, const char *key) {
    for (int i = 0; i < db->ns; i++)
        if (strcmp(db->stage[i].key, key) == 0) return &db->stage[i];
    return nullptr;
}
static void stage_set(Db *db, const char *key, const char *blob) {
    Stage *s = stage_find(db, key);
    if (!s) {
        if (db->ns == db->cs) {
            db->cs = db->cs ? db->cs * 2 : 8;
            db->stage = (Stage *)xrealloc(db->stage, (size_t)db->cs * sizeof(Stage));
        }
        s = &db->stage[db->ns++];
        s->key = xdup(key);
    }
    if (blob) memcpy(s->blob, blob, SHA_LEN + 1); else s->blob[0] = 0;
}
static void stage_remove(Db *db, const char *key) {
    for (int i = 0; i < db->ns; i++) {
        if (strcmp(db->stage[i].key, key) == 0) {
            free(db->stage[i].key);
            for (int k = i + 1; k < db->ns; k++) db->stage[k - 1] = db->stage[k];
            db->ns--;
            return;
        }
    }
}
static void stage_clear(Db *db) {
    for (int i = 0; i < db->ns; i++) free(db->stage[i].key);
    db->ns = 0;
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
    const char *b = tree_get(head_commit(db), key);
    if (!b) return 0;
    memcpy((void *)blob_out, b, SHA_LEN + 1);
    return 1;
}

/* ------------------------------------------------------------------ */
/* file log: load + append                                             */
/* ------------------------------------------------------------------ */

static void append_line(Db *db, const Str *line) {
    FILE *fp = fopen(db->path, "ab");
    if (!fp) { fprintf(stderr, "%s: cannot open %s for append\n", g_prog, db->path); exit(2); }
    write_all(fp, line->p, (size_t)line->len);
    fputc('\n', fp);
    fclose(fp);
}

static void log_record(Db *db, Str *rec) { append_line(db, rec); }

static int is_sha(const char *s) {
    if ((int)strlen(s) != SHA_LEN) return 0;
    for (int i = 0; i < SHA_LEN; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

static void add_commit_record(Db *db, const char *sha, const char *p1, const char *p2,
                              long ts, const char *branch, const char *msg) {
    if (db->nc == db->cc) {
        db->cc = db->cc ? db->cc * 2 : 16;
        db->commits = (Commit *)xrealloc(db->commits, (size_t)db->cc * sizeof(Commit));
    }
    Commit *c = &db->commits[db->nc++];
    memset(c, 0, sizeof(*c));
    memcpy(c->sha, sha, SHA_LEN + 1);
    memcpy(c->p1, p1, SHA_LEN + 1);
    memcpy(c->p2, p2, SHA_LEN + 1);
    c->ts = ts;
    c->branch = xdup(branch);
    c->msg = xdup(msg);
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
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fprintf(stderr, "%s: out of memory\n", g_prog); exit(2); }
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
                free(buf);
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
            f[nf++] = xdupn(line + s, i - s);
            i++;
        }
        if (nf >= 2 && strcmp(f[0], "blob") == 0) {
            int data_len = nf > 2 ? (int)strlen(f[2]) : 0;
            char *data = data_len ? str_unhex(f[2], data_len) : xdup("");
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
                if (db->nblob == db->cblob) {
                    db->cblob = db->cblob ? db->cblob * 2 : 32;
                    db->blobs = (Blob *)xrealloc(db->blobs, (size_t)db->cblob * sizeof(Blob));
                }
                Blob *b = &db->blobs[db->nblob++];
                memcpy(b->sha, f[1], SHA_LEN + 1);
                b->data = data;
                b->len = dl;
            } else free(data);
        } else if (nf >= 7 && strcmp(f[0], "commit") == 0) {
            char *branch = str_unhex(f[5], (int)strlen(f[5]));
            char *msg = str_unhex(f[6], (int)strlen(f[6]));
            add_commit_record(db, f[1], f[2], f[3], atol(f[4]), branch, msg);
            free(branch);
            free(msg);
        } else if (nf >= 4 && strcmp(f[0], "entry") == 0) {
            int ci = commit_find(db, f[1]);
            if (ci >= 0) {
                char *key = str_unhex(f[2], (int)strlen(f[2]));
                tree_put(&db->commits[ci], key, f[3]);
                free(key);
            }
        } else if (nf >= 3 && strcmp(f[0], "ref") == 0) {
            ref_set(db, f[1], f[2]);
        } else if (nf >= 2 && strcmp(f[0], "head") == 0) {
            snprintf(db->head, sizeof(db->head), "%s", f[1]);
        } else if (nf >= 3 && strcmp(f[0], "stage") == 0) {
            char *key = str_unhex(f[1], (int)strlen(f[1]));
            if (strcmp(f[2], "-") == 0) stage_set(db, key, nullptr);
            else stage_set(db, key, f[2]);
            free(key);
        } else if (nf >= 1 && strcmp(f[0], "clear") == 0) {
            stage_clear(db);
        } else if (nf >= 2 && strcmp(f[0], "unref") == 0) {
            int ri = ref_find(db, f[1]);
            if (ri >= 0) {
                free(db->refs[ri].name);
                for (int k = ri + 1; k < db->nr; k++) db->refs[k - 1] = db->refs[k];
                db->nr--;
            }
        } else if (nf >= 2 && strcmp(f[0], "unstage") == 0) {
            char *key = str_unhex(f[1], (int)strlen(f[1]));
            stage_remove(db, key);
            free(key);
        }
        for (int k = 0; k < nf; k++) free(f[k]);
    }
    free(buf);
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
    if (len) *len = db->blobs[i].len;
    return db->blobs[i].data;
}

static void print_escaped_line(const char *s, int len) {
    write_all(stdout, s, (size_t)len);
    if (len == 0 || s[len - 1] != '\n') fputc('\n', stdout);
}

/* ------------------------------------------------------------------ */
/* line diff (LCS)                                                     */
/* ------------------------------------------------------------------ */

typedef struct { const char *p; int len; } Line;

static void split_lines(const char *s, int len, Line **out, int *n) {
    int cap = 16, k = 0;
    Line *v = (Line *)malloc((size_t)cap * sizeof(Line));
    int i = 0;
    while (i < len) {
        int st = i;
        while (i < len && s[i] != '\n') i++;
        if (k == cap) { cap *= 2; v = (Line *)xrealloc(v, (size_t)cap * sizeof(Line)); }
        v[k].p = s + st;
        v[k].len = i - st;
        k++;
        if (i < len) i++;
    }
    *out = v;
    *n = k;
}

static int line_eq(Line a, Line b) {
    return a.len == b.len && (a.len == 0 || memcmp(a.p, b.p, (size_t)a.len) == 0);
}

/* emits a unified-style hunk body for one key; returns lines added/removed */
static void diff_one(Str *out, const char *key, const char *a, int alen, const char *b, int blen) {
    Line *la = nullptr, *lb = nullptr;
    int na = 0, nb = 0;
    split_lines(a, alen, &la, &na);
    split_lines(b, blen, &lb, &nb);
    str_adds(out, "diff --cplusdb a/");
    str_adds(out, key);
    str_adds(out, " b/");
    str_adds(out, key);
    str_addc(out, '\n');
    str_adds(out, "--- a/");
    str_adds(out, key);
    str_addc(out, '\n');
    str_adds(out, "+++ b/");
    str_adds(out, key);
    str_addc(out, '\n');

    long cells = (long)(na + 1) * (long)(nb + 1);
    if (cells > 4000000L) {
        /* too large for the DP table: replace the whole block */
        str_adds(out, "@@ -1,");
        str_addint(out, na);
        str_adds(out, " +1,");
        str_addint(out, nb);
        str_adds(out, " @@\n");
        for (int i = 0; i < na; i++) { str_addc(out, '-'); str_addn(out, la[i].p, la[i].len); str_addc(out, '\n'); }
        for (int i = 0; i < nb; i++) { str_addc(out, '+'); str_addn(out, lb[i].p, lb[i].len); str_addc(out, '\n'); }
        free(la); free(lb);
        return;
    }
    int w = nb + 1;
    int *dp = (int *)calloc((size_t)(na + 1) * (size_t)(nb + 1), sizeof(int));
    if (!dp) { free(la); free(lb); return; }
    for (int i = na - 1; i >= 0; i--)
        for (int j = nb - 1; j >= 0; j--)
            dp[i * w + j] = line_eq(la[i], lb[j]) ? dp[(i + 1) * w + j + 1] + 1
                                                   : (dp[(i + 1) * w + j] > dp[i * w + j + 1] ? dp[(i + 1) * w + j] : dp[i * w + j + 1]);
    /* walk the table, emitting ops */
    int i = 0, j = 0;
    int ctx = 3;
    int *ops = (int *)malloc((size_t)(na + nb + 1) * sizeof(int)); /* 0 = ctx/equal, 1 = del, 2 = add */
    int *li = (int *)malloc((size_t)(na + nb + 1) * sizeof(int));
    int *lj = (int *)malloc((size_t)(na + nb + 1) * sizeof(int));
    int nops = 0;
    while (i < na || j < nb) {
        if (i < na && j < nb && line_eq(la[i], lb[j])) { ops[nops] = 0; li[nops] = i; lj[nops] = j; nops++; i++; j++; }
        else if (j < nb && (i == na || dp[i * w + j + 1] > dp[(i + 1) * w + j])) { ops[nops] = 2; li[nops] = i; lj[nops] = j; nops++; j++; }
        else { ops[nops] = 1; li[nops] = i; lj[nops] = j; nops++; i++; }
    }
    free(dp);
    /* find changed ranges and emit hunks with context */
    int k = 0;
    while (k < nops) {
        while (k < nops && ops[k] == 0) k++;
        if (k >= nops) break;
        int start = k - ctx; if (start < 0) start = 0;
        int end = k;
        while (end < nops) {
            if (ops[end] != 0) { end++; continue; }
            int run = 0;
            while (end + run < nops && ops[end + run] == 0) run++;
            if (run > ctx * 2 && end + run < nops) { end += ctx; break; }
            end += run;
        }
        if (end > nops) end = nops;
        int a0 = li[start], b0 = lj[start];
        int acount = 0, bcount = 0;
        for (int z = start; z < end; z++) {
            if (ops[z] == 0) { acount++; bcount++; }
            else if (ops[z] == 1) acount++;
            else bcount++;
        }
        str_adds(out, "@@ -");
        str_addint(out, a0 + 1);
        str_addc(out, ',');
        str_addint(out, acount);
        str_adds(out, " +");
        str_addint(out, b0 + 1);
        str_addc(out, ',');
        str_addint(out, bcount);
        str_adds(out, " @@\n");
        for (int z = start; z < end; z++) {
            if (ops[z] == 0) { str_addc(out, ' '); str_addn(out, la[li[z]].p, la[li[z]].len); }
            else if (ops[z] == 1) { str_addc(out, '-'); str_addn(out, la[li[z]].p, la[li[z]].len); }
            else { str_addc(out, '+'); str_addn(out, lb[lj[z]].p, lb[lj[z]].len); }
            str_addc(out, '\n');
        }
        k = end;
    }
    free(ops); free(li); free(lj);
    free(la); free(lb);
}

/* ------------------------------------------------------------------ */
/* commands                                                            */
/* ------------------------------------------------------------------ */

static int cmd_init(Db *db) {
    FILE *probe = fopen(db->path, "rb");
    if (probe) { fclose(probe); return fail("'%s' already exists", db->path); }
    write_init_file(db);
    snprintf(db->head, sizeof(db->head), "main");
    Str r; str_init(&r);
    str_adds(&r, "head main");
    log_record(db, &r);
    printf("Initialized empty cplusdb database in %s (branch 'main')\n", db->path);
    return 0;
}

static int cmd_set(Db *db, int argc, char **argv) {
    if (argc < 2) return fail("usage: set <key> <value...> | set <key> --from-file <path>");
    const char *key = argv[0];
    Str val; str_init(&val);
    if (argc >= 3 && strcmp(argv[1], "--from-file") == 0) {
        FILE *fp = fopen(argv[2], "rb");
        if (!fp) return fail("cannot read '%s'", argv[2]);
        char buf[4096];
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), fp)) > 0) str_addn(&val, buf, (int)got);
        fclose(fp);
    } else {
        for (int i = 1; i < argc; i++) {
            if (i > 1) str_addc(&val, ' ');
            str_adds(&val, argv[i]);
        }
    }
    char sha[SHA_LEN + 1];
    blob_intern(db, val.p ? val.p : "", val.len, sha, nullptr);
    Str r; str_init(&r);
    str_adds(&r, "blob ");
    str_adds(&r, sha);
    str_addc(&r, ' ');
    str_escape(&r, val.p ? val.p : "", val.len);
    log_record(db, &r);

    Str r2; str_init(&r2);
    str_adds(&r2, "stage ");
    str_eadd(&r2, key);
    str_addc(&r2, ' ');
    str_adds(&r2, sha);
    log_record(db, &r2);
    stage_set(db, key, sha);
    printf("staged %s (%d bytes, %s)\n", key, val.len, sha);
    return 0;
}

static int cmd_rm(Db *db, int argc, char **argv) {
    if (argc < 1) return fail("usage: rm <key>");
    const char *key = argv[0];
    char blob[SHA_LEN + 1];
    int exists = tree_get(head_commit(db), key) != nullptr || stage_find(db, key) != nullptr;
    if (!exists) return fail("no such record: %s", key);
    Str r; str_init(&r);
    str_adds(&r, "stage ");
    str_eadd(&r, key);
    str_adds(&r, " -");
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
    Str r; str_init(&r);
    str_adds(&r, "unstage ");
    str_eadd(&r, key);
    log_record(db, &r);
    stage_remove(db, key);
    printf("unstaged %s\n", key);
    return 0;
}

/* collect the union of keys from HEAD and the stage, sorted */
typedef struct { char **keys; int n, cap; } Keys;

static void keys_add(Keys *k, const char *key) {
    for (int i = 0; i < k->n; i++) if (strcmp(k->keys[i], key) == 0) return;
    if (k->n == k->cap) {
        k->cap = k->cap ? k->cap * 2 : 16;
        k->keys = (char **)xrealloc(k->keys, (size_t)k->cap * sizeof(char *));
    }
    k->keys[k->n++] = xdup(key);
}
static int cmp_keyptr(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void keys_sort(Keys *k) { qsort(k->keys, (size_t)k->n, sizeof(char *), cmp_keyptr); }
static void keys_free(Keys *k) { for (int i = 0; i < k->n; i++) free(k->keys[i]); free(k->keys); k->keys = nullptr; k->n = 0; k->cap = 0; }

static int cmd_status(Db *db) {
    Commit *h = head_commit(db);
    Keys kk; memset(&kk, 0, sizeof(kk));
    for (int i = 0; i < db->ns; i++) keys_add(&kk, db->stage[i].key);
    if (h) for (int i = 0; i < h->nent; i++) keys_add(&kk, h->ent[i].key);
    keys_sort(&kk);
    printf("On branch %s\n", db->head[0] ? db->head : "(no branch)");
    Commit *hc = head_commit(db);
    if (!hc) { printf("\nNo commits yet\n"); }
    int n = 0;
    for (int i = 0; i < kk.n; i++) {
        const char *key = kk.keys[i];
        Stage *st = stage_find(db, key);
        if (!st) continue;
        const char *hb = tree_get(hc, key);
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
    for (int i = 0; i < db->ns; i++) {
        Stage *st = &db->stage[i];
        const char *hb = tree_get(h, st->key);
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
        for (int i = 0; i < h->nent; i++) tree_put(&snap, h->ent[i].key, h->ent[i].blob);
    }
    for (int i = 0; i < db->ns; i++) {
        Stage *st = &db->stage[i];
        if (st->blob[0] == 0) tree_del(&snap, st->key);
        else tree_put(&snap, st->key, st->blob);
    }
    if (h && snap.nent == h->nent) {
        int same = 1;
        for (int i = 0; i < snap.nent && same; i++) {
            const char *hb = tree_get(h, snap.ent[i].key);
            if (!hb || strcmp(hb, snap.ent[i].blob) != 0) same = 0;
        }
        if (same) {
            printf("nothing to commit, working tree clean\n");
            return 0;
        }
    }
    qsort(snap.ent, (size_t)snap.nent, sizeof(Entry), cmp_entry);
    long ts = (long)time(nullptr);
    Str hb; str_init(&hb);
    str_adds(&hb, "commit\n");
    str_adds(&hb, h ? h->sha : "-");
    str_addc(&hb, '\n');
    str_addint(&hb, ts);
    str_addc(&hb, '\n');
    str_adds(&hb, msg);
    str_addc(&hb, '\n');
    for (int i = 0; i < snap.nent; i++) {
        str_adds(&hb, snap.ent[i].key);
        str_addc(&hb, '=');
        str_adds(&hb, snap.ent[i].blob);
        str_addc(&hb, '\n');
    }
    char sha[SHA_LEN + 1];
    hash_hex(hb.p, hb.len, sha);

    char p1[SHA_LEN + 1], p2[SHA_LEN + 1];
    if (h) memcpy(p1, h->sha, SHA_LEN + 1); else memcpy(p1, "-", 2);
    memcpy(p2, "-", 2);

    Str r; str_init(&r);
    str_adds(&r, "commit ");
    str_adds(&r, sha);
    str_addc(&r, ' ');
    str_adds(&r, p1);
    str_addc(&r, ' ');
    str_adds(&r, p2);
    str_addc(&r, ' ');
    str_addint(&r, ts);
    str_addc(&r, ' ');
    str_eadd(&r, db->head);
    str_addc(&r, ' ');
    str_eadd(&r, msg);
    log_record(db, &r);
    for (int i = 0; i < snap.nent; i++) {
        Str e; str_init(&e);
        str_adds(&e, "entry ");
        str_adds(&e, sha);
        str_addc(&e, ' ');
        str_eadd(&e, snap.ent[i].key);
        str_addc(&e, ' ');
        str_adds(&e, snap.ent[i].blob);
        log_record(db, &e);
        free(e.p);
    }
    Str rr; str_init(&rr);
    str_adds(&rr, "ref ");
    str_eadd(&rr, db->head);
    str_addc(&rr, ' ');
    str_adds(&rr, sha);
    log_record(db, &rr);
    Str cl; str_init(&cl);
    str_adds(&cl, "clear");
    log_record(db, &cl);

    add_commit_record(db, sha, p1, p2, ts, db->head, msg);
    Commit *nc = &db->commits[db->nc - 1];
    for (int i = 0; i < snap.nent; i++) tree_put(nc, snap.ent[i].key, snap.ent[i].blob);
    ref_set(db, db->head, sha);
    stage_clear(db);

    char tbuf[64];
    fmt_time(ts, tbuf, sizeof(tbuf));
    printf("[%s %.7s] %s\n", db->head, sha, msg);
    printf(" %d file(s), %s\n", nc->nent, tbuf);
    free(snap.ent);
    return 0;
}

static void print_commit_header(Db *db, Commit *c, int oneline) {
    char tbuf[64];
    fmt_time(c->ts, tbuf, sizeof(tbuf));
    if (oneline) {
        printf("%.7s ", c->sha);
        for (int i = 0; i < db->nr; i++) {
            if (strcmp(db->refs[i].sha, c->sha) == 0) {
                if (strcmp(db->refs[i].name, db->head) == 0) printf("(HEAD -> %s) ", db->refs[i].name);
                else printf("(%s) ", db->refs[i].name);
            }
        }
        printf("%s\n", c->msg);
    } else {
        printf("commit %s", c->sha);
        for (int i = 0; i < db->nr; i++) {
            if (strcmp(db->refs[i].sha, c->sha) == 0) {
                if (strcmp(db->refs[i].name, db->head) == 0) printf(" (HEAD -> %s)", db->refs[i].name);
                else printf(" (%s)", db->refs[i].name);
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
        for (int i = db->nc - 1; i >= 0; i--) print_commit_header(db, &db->commits[i], oneline);
        return 0;
    }
    Commit *c = head_commit(db);
    if (!c) { printf("no commits yet on '%s'\n", db->head[0] ? db->head : "(none)"); return 0; }
    /* every commit reachable from HEAD (first and second parents), newest first */
    char seen[8192];
    int stack[8192];
    memset(seen, 0, sizeof(seen));
    int limit = db->nc < 8192 ? db->nc : 8192;
    int sp = 0;
    stack[sp++] = (int)(c - db->commits);
    while (sp > 0) {
        int i = stack[--sp];
        if (i < 0 || i >= limit || seen[i]) continue;
        seen[i] = 1;
        Commit *cc = &db->commits[i];
        const char *ps[2] = { cc->p1, cc->p2 };
        for (int k = 0; k < 2; k++) {
            if (ps[k][0] == 0 || strcmp(ps[k], "-") == 0) continue;
            int pi = commit_find(db, ps[k]);
            if (pi >= 0 && sp < 8192) stack[sp++] = pi;
        }
    }
    for (int i = limit - 1; i >= 0; i--)
        if (seen[i]) print_commit_header(db, &db->commits[i], oneline);
    return 0;
}

static int resolve_commit(Db *db, const char *spec) {
    if (strcmp(spec, "HEAD") == 0) return head_idx(db) >= 0 ? commit_find(db, db->refs[head_idx(db)].sha) : -1;
    int ri = ref_find(db, spec);
    if (ri >= 0) return commit_find(db, db->refs[ri].sha);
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
    Commit *c = &db->commits[ci];
    if (argc >= 2) {
        const char *b = tree_get(c, argv[1]);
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
static int diff_trees(Db *db, Commit *a, Commit *b, Str *out) {
    Keys kk; memset(&kk, 0, sizeof(kk));
    if (a) for (int i = 0; i < a->nent; i++) keys_add(&kk, a->ent[i].key);
    for (int i = 0; i < b->nent; i++) keys_add(&kk, b->ent[i].key);
    keys_sort(&kk);
    int changed = 0;
    for (int i = 0; i < kk.n; i++) {
        const char *key = kk.keys[i];
        const char *ba = tree_get(a, key);
        const char *bb = tree_get(b, key);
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
    if (w.ent) { for (int i = 0; i < w.nent; i++) free(w.ent[i].key); free(w.ent); }
    memset(&w, 0, sizeof(w));
    Commit *h = head_commit(db);
    if (h) for (int i = 0; i < h->nent; i++) tree_put(&w, h->ent[i].key, h->ent[i].blob);
    for (int i = 0; i < db->ns; i++) {
        Stage *st = &db->stage[i];
        if (st->blob[0] == 0) tree_del(&w, st->key);
        else tree_put(&w, st->key, st->blob);
    }
    qsort(w.ent, (size_t)w.nent, sizeof(Entry), cmp_entry);
    return &w;
}

static int cmd_diff(Db *db, int argc, char **argv) {
    Str out; str_init(&out);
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
        changed = diff_trees(db, &db->commits[ci], w, &out);
        if (changed == 0) printf("no changes between %s and the working tree\n", argv[0]);
    } else {
        int ai = resolve_commit(db, argv[0]);
        int bi = resolve_commit(db, argv[1]);
        if (ai < 0) return fail("unknown commit or branch: %s", argv[0]);
        if (bi < 0) return fail("unknown commit or branch: %s", argv[1]);
        changed = diff_trees(db, &db->commits[ai], &db->commits[bi], &out);
        if (changed == 0) printf("no changes between %s and %s\n", argv[0], argv[1]);
    }
    if (out.len) write_all(stdout, out.p, (size_t)out.len);
    return 0;
}

static int cmd_branch(Db *db, int argc, char **argv) {
    if (argc == 0) {
        for (int i = 0; i < db->nr; i++) {
            printf("%s%s\n", strcmp(db->refs[i].name, db->head) == 0 ? "* " : "  ", db->refs[i].name);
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
        Str r; str_init(&r);
        str_adds(&r, "unref ");
        str_adds(&r, argv[1]);
        log_record(db, &r);
        free(db->refs[i].name);
        for (int k = i + 1; k < db->nr; k++) db->refs[k - 1] = db->refs[k];
        db->nr--;
        printf("Deleted branch %s\n", argv[1]);
        return 0;
    }
    if (argc > 1) return fail("usage: branch [name | -d name]");
    Commit *h = head_commit(db);
    if (!h) return fail("no commits yet: nothing to branch from");
    if (ref_find(db, argv[0]) >= 0) return fail("branch '%s' already exists", argv[0]);
    Str r; str_init(&r);
    str_adds(&r, "ref ");
    str_eadd(&r, argv[0]);
    str_addc(&r, ' ');
    str_adds(&r, h->sha);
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
    if (db->refs[i].sha[0] == 0) return fail("branch '%s' has no commits", name);
    if (strcmp(name, db->head) == 0) { printf("Already on '%s'\n", name); return 0; }
    if (!force && !stage_is_clean(db)) {
        return fail("you have staged changes; commit them or use 'checkout %s --force'", name);
    }
    if (db->ns) {
        Str r; str_init(&r);
        str_adds(&r, "clear");
        log_record(db, &r);
        stage_clear(db);
    }
    snprintf(db->head, sizeof(db->head), "%s", name);
    Str r; str_init(&r);
    str_adds(&r, "head ");
    str_eadd(&r, name);
    log_record(db, &r);
    printf("Switched to branch '%s' (%.7s)\n", name, db->refs[i].sha);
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
        Commit *c = &db->commits[ci];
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
        Commit *c = &db->commits[ci];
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
        Commit *c = &db->commits[ci];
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
    Commit *theirs = &db->commits[commit_find(db, db->refs[ri].sha)];
    if (!stage_is_clean(db)) return fail("you have staged changes; commit or unstage them first");

    if (strcmp(ours->sha, theirs->sha) == 0) { printf("Already up to date.\n"); return 0; }
    if (is_ancestor(db, theirs->sha, ours->sha)) {
        printf("Already up to date (%s is an ancestor of %s).\n", them_name, db->head);
        return 0;
    }
    if (is_ancestor(db, ours->sha, theirs->sha)) {
        /* fast-forward */
        Str r; str_init(&r);
        str_adds(&r, "ref ");
        str_eadd(&r, db->head);
        str_addc(&r, ' ');
        str_adds(&r, theirs->sha);
        log_record(db, &r);
        ref_set(db, db->head, theirs->sha);
        printf("Fast-forward %s -> %.7s\n", db->head, theirs->sha);
        printf(" %d record(s) now visible\n", theirs->nent);
        return 0;
    }

    int basei = find_merge_base(db, ours->sha, theirs->sha);
    Commit *base = basei >= 0 ? &db->commits[basei] : nullptr;
    if (base) printf("Merge base: %.7s\n", base->sha);

    Keys kk; memset(&kk, 0, sizeof(kk));
    if (base) for (int i = 0; i < base->nent; i++) keys_add(&kk, base->ent[i].key);
    for (int i = 0; i < ours->nent; i++) keys_add(&kk, ours->ent[i].key);
    for (int i = 0; i < theirs->nent; i++) keys_add(&kk, theirs->ent[i].key);
    keys_sort(&kk);

    /* first pass: find conflicts */
    int nconf = 0, ntake = 0;
    for (int i = 0; i < kk.n; i++) {
        const char *key = kk.keys[i];
        const char *b = tree_get(base, key);
        const char *o = tree_get(ours, key);
        const char *t = tree_get(theirs, key);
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
    Keys k2; memset(&k2, 0, sizeof(k2));
    if (base) for (int i = 0; i < base->nent; i++) keys_add(&k2, base->ent[i].key);
    for (int i = 0; i < ours->nent; i++) keys_add(&k2, ours->ent[i].key);
    for (int i = 0; i < theirs->nent; i++) keys_add(&k2, theirs->ent[i].key);
    keys_sort(&k2);
    for (int i = 0; i < k2.n; i++) {
        const char *key = k2.keys[i];
        const char *b = tree_get(base, key);
        const char *o = tree_get(ours, key);
        const char *t = tree_get(theirs, key);
        int ob = o && b ? strcmp(o, b) == 0 : (o == nullptr && b == nullptr);
        int tb = t && b ? strcmp(t, b) == 0 : (t == nullptr && b == nullptr);
        int ot = o && t ? strcmp(o, t) == 0 : (o == nullptr && t == nullptr);
        if (ot) { if (o) tree_put(&m2, key, o); }
        else if (ob) { if (t) tree_put(&m2, key, t); }
        else if (tb) { if (o) tree_put(&m2, key, o); }
    }
    keys_free(&k2);
    qsort(m2.ent, (size_t)m2.nent, sizeof(Entry), cmp_entry);
    long ts = (long)time(nullptr);
    char msg[256];
    snprintf(msg, sizeof(msg), "Merge branch '%s' into %s", them_name, db->head);
    Str hb; str_init(&hb);
    str_adds(&hb, "merge\n");
    str_adds(&hb, ours->sha);
    str_addc(&hb, '\n');
    str_adds(&hb, theirs->sha);
    str_addc(&hb, '\n');
    str_addint(&hb, ts);
    str_addc(&hb, '\n');
    str_adds(&hb, msg);
    str_addc(&hb, '\n');
    for (int i = 0; i < m2.nent; i++) {
        str_adds(&hb, m2.ent[i].key);
        str_addc(&hb, '=');
        str_adds(&hb, m2.ent[i].blob);
        str_addc(&hb, '\n');
    }
    char sha[SHA_LEN + 1];
    hash_hex(hb.p, hb.len, sha);

    Str r; str_init(&r);
    str_adds(&r, "commit ");
    str_adds(&r, sha);
    str_addc(&r, ' ');
    str_adds(&r, ours->sha);
    str_addc(&r, ' ');
    str_adds(&r, theirs->sha);
    str_addc(&r, ' ');
    str_addint(&r, ts);
    str_addc(&r, ' ');
    str_eadd(&r, db->head);
    str_addc(&r, ' ');
    str_eadd(&r, msg);
    log_record(db, &r);
    for (int i = 0; i < m2.nent; i++) {
        Str e; str_init(&e);
        str_adds(&e, "entry ");
        str_adds(&e, sha);
        str_addc(&e, ' ');
        str_eadd(&e, m2.ent[i].key);
        str_addc(&e, ' ');
        str_adds(&e, m2.ent[i].blob);
        log_record(db, &e);
        free(e.p);
    }
    Str rr;
    str_init(&rr);
    str_adds(&rr, "ref ");
    str_eadd(&rr, db->head);
    str_addc(&rr, ' ');
    str_adds(&rr, sha);
    log_record(db, &rr);
    add_commit_record(db, sha, ours->sha, theirs->sha, ts, db->head, msg);
    Commit *nc = &db->commits[db->nc - 1];
    for (int i = 0; i < m2.nent; i++) tree_put(nc, m2.ent[i].key, m2.ent[i].blob);
    ref_set(db, db->head, sha);
    printf("Merge made by 3-way merge: %d record(s), %d taken from '%s'\n", nc->nent, ntake, them_name);
    printf("[%s %.7s] %s\n", db->head, sha, msg);
    free(m2.ent);
    return 0;
}

static int cmd_restore(Db *db, int argc, char **argv) {
    if (argc < 1) return fail("usage: restore <commit> [key]");
    int ci = resolve_commit(db, argv[0]);
    if (ci < 0) return fail("unknown commit or branch: %s", argv[0]);
    Commit *c = &db->commits[ci];
    int n = 0;
    if (argc >= 2) {
        const char *b = tree_get(c, argv[1]);
        Stage *st = stage_find(db, argv[1]);
        Str r; str_init(&r);
        str_adds(&r, "stage ");
        str_eadd(&r, argv[1]);
        if (b) { str_addc(&r, ' '); str_adds(&r, b); stage_set(db, argv[1], b); }
        else { str_adds(&r, " -"); stage_set(db, argv[1], nullptr); }
        log_record(db, &r);
        printf("Restored %s from %.7s\n", argv[1], c->sha);
        return 0;
    }
    /* whole tree: stage every difference between the target tree and the working tree */
    Keys kk; memset(&kk, 0, sizeof(kk));
    for (int i = 0; i < c->nent; i++) keys_add(&kk, c->ent[i].key);
    Commit *h = head_commit(db);
    if (h) for (int i = 0; i < h->nent; i++) keys_add(&kk, h->ent[i].key);
    for (int i = 0; i < db->ns; i++) keys_add(&kk, db->stage[i].key);
    keys_sort(&kk);
    for (int i = 0; i < kk.n; i++) {
        const char *key = kk.keys[i];
        const char *want = tree_get(c, key);
        Stage *st = stage_find(db, key);
        const char *have = st ? (st->blob[0] ? st->blob : nullptr) : tree_get(h, key);
        if (want == have || (want && have && strcmp(want, have) == 0)) continue;
        Str r; str_init(&r);
        str_adds(&r, "stage ");
        str_eadd(&r, key);
        if (want) { str_addc(&r, ' '); str_adds(&r, want); stage_set(db, key, want); }
        else { str_adds(&r, " -"); stage_set(db, key, nullptr); }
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
    Str out; str_init(&out);
    str_adds(&out, "CDB1\n");
    /* blobs referenced by any commit tree */
    for (int i = 0; i < db->nblob; i++) {
        int used = 0;
        for (int c = 0; c < db->nc && !used; c++)
            for (int e = 0; e < db->commits[c].nent; e++)
                if (strcmp(db->commits[c].ent[e].blob, db->blobs[i].sha) == 0) { used = 1; break; }
        if (!used) continue;
        str_adds(&out, "blob ");
        str_adds(&out, db->blobs[i].sha);
        str_addc(&out, ' ');
        str_escape(&out, db->blobs[i].data, db->blobs[i].len);
        str_addc(&out, '\n');
    }
    for (int i = 0; i < db->nc; i++) {
        Commit *c = &db->commits[i];
        Str line; str_init(&line);
        str_adds(&line, "commit ");
        str_adds(&line, c->sha);
        str_addc(&line, ' ');
        str_adds(&line, c->p1[0] ? c->p1 : "-");
        str_addc(&line, ' ');
        str_adds(&line, c->p2[0] ? c->p2 : "-");
        str_addc(&line, ' ');
        str_addint(&line, c->ts);
        str_addc(&line, ' ');
        str_eadd(&line, c->branch);
        str_addc(&line, ' ');
        str_eadd(&line, c->msg);
        str_addc(&line, '\n');
        str_addn(&out, line.p, line.len);
        free(line.p);
        for (int e = 0; e < c->nent; e++) {
            Str el; str_init(&el);
            str_adds(&el, "entry ");
            str_adds(&el, c->sha);
            str_addc(&el, ' ');
            str_eadd(&el, c->ent[e].key);
            str_addc(&el, ' ');
            str_adds(&el, c->ent[e].blob);
            str_addc(&el, '\n');
            str_addn(&out, el.p, el.len);
            free(el.p);
        }
    }
    for (int i = 0; i < db->nr; i++) {
        if (db->refs[i].sha[0] == 0) continue;
        str_adds(&out, "ref ");
        str_adds(&out, db->refs[i].name);
        str_addc(&out, ' ');
        str_adds(&out, db->refs[i].sha);
        str_addc(&out, '\n');
    }
    str_adds(&out, "head ");
    str_adds(&out, db->head);
    str_addc(&out, '\n');
    for (int i = 0; i < db->ns; i++) {
        Str sl; str_init(&sl);
        str_adds(&sl, "stage ");
        str_eadd(&sl, db->stage[i].key);
        str_addc(&sl, ' ');
        str_adds(&sl, db->stage[i].blob[0] ? db->stage[i].blob : "-");
        str_addc(&sl, '\n');
        str_addn(&out, sl.p, sl.len);
        free(sl.p);
    }
    FILE *fp = fopen(db->path, "wb");
    if (!fp) return fail("cannot rewrite %s", db->path);
    write_all(fp, out.p, (size_t)out.len);
    fclose(fp);
    printf("compacted %s: %ld -> %d bytes\n", db->path, before, out.len);
    return 0;
}

static int cmd_verify(Db *db) {
    int problems = 0;
    for (int i = 0; i < db->nc; i++) {
        Commit *c = &db->commits[i];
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
    for (int i = 0; i < db->nr; i++) {
        if (db->refs[i].sha[0] && commit_find(db, db->refs[i].sha) < 0) {
            printf("branch %s points at a missing commit\n", db->refs[i].name);
            problems++;
        }
    }
    printf("verified %d commit(s), %d blob(s), %d branch(es): %s\n", db->nc, db->nblob, db->nr,
           problems == 0 ? "OK" : "PROBLEMS");
    return problems == 0 ? 0 : 1;
}

static int cmd_stats(Db *db) {
    printf("database: %s\n", db->path);
    printf("head:     %s\n", db->head);
    printf("commits:  %d\n", db->nc);
    printf("blobs:    %d\n", db->nblob);
    printf("branches: %d\n", db->nr);
    printf("staged:   %d\n", db->ns);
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

typedef struct { char **v; int n, cap; } Argv;
static void av_push(Argv *a, char *s) {
    if (a->n == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 16;
        a->v = (char **)xrealloc(a->v, (size_t)a->cap * sizeof(char *));
    }
    a->v[a->n++] = s;
}

static int run_command(Db *db, Argv *av);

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
        Argv av; memset(&av, 0, sizeof(av));
        int i = 0;
        while (i < n) {
            while (i < n && (line[i] == ' ' || line[i] == '\t')) i++;
            if (i >= n) break;
            Str tok; str_init(&tok);
            if (line[i] == '"') {
                i++;
                while (i < n && line[i] != '"') { str_addc(&tok, line[i]); i++; }
                if (i < n) i++;
            } else {
                while (i < n && line[i] != ' ' && line[i] != '\t') { str_addc(&tok, line[i]); i++; }
            }
            av_push(&av, str_dup(&tok));
            free(tok.p);
        }
        if (av.n == 0) { free(av.v); continue; }
        if (strcmp(av.v[0], "exit") == 0 || strcmp(av.v[0], "quit") == 0) { free(av.v); break; }
        run_command(db, &av);
        for (int k = 0; k < av.n; k++) free(av.v[k]);
        free(av.v);
    }
    db->in_shell = 0;
    printf("bye\n");
    return 0;
}

static int run_command(Db *db, Argv *av) {
    const char *cmd = av->v[0];
    int argc = av->n - 1;
    char **argv = av->v + 1;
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

    Db db;
    memset(&db, 0, sizeof(db));
    db.path = argv[1];
    snprintf(db.head, sizeof(db.head), "main");

    int is_init = (argc >= 3 && strcmp(argv[2], "init") == 0);
    if (!is_init) {
        int r = load_db(&db, argv[1]);
        if (r == 0) return fail("'%s' does not exist (run 'cplusdb %s init')", argv[1], argv[1]);
        if (r < 0) return 1;
    }
    if (argc < 3) { usage(); return 2; }

    Argv av; memset(&av, 0, sizeof(av));
    for (int i = 2; i < argc; i++) av_push(&av, argv[i]);
    int rc = run_command(&db, &av);
    return rc;
}
