/*
 * cplusdb — a single-file, revisioned, branchable record database in C+.
 *
 * The command vocabulary follows BloodDB (init, put, get, delete, history,
 * restore, snapshot, branch, diff, merge, log, status, verify, scan,
 * get-many, search, batch, compact, import, export).  Storage stays an
 * append-only text log (replayed on open): blobs, numbered revisions,
 * commits with trees and change lists, branch/snapshot refs and the active
 * branch.  `compact` writes a fresh canonical log to a new file.
 *
 *   cplusdb <file.cdb> <command> [args]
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
#include <math.h>
#include <errno.h>

#define SHA_LEN 16
#define DB_ARENA_BYTES ((size_t)32u * 1024u * 1024u)
#define MAX_DOC ((long)16 * 1024 * 1024)

static void write_all(FILE *fp, const void *p, size_t n);

typedef struct Blob Blob;
typedef struct Rev Rev;
typedef struct Entry Entry;
typedef struct Commit Commit;
typedef struct Ref Ref;
typedef struct Pend Pend;
typedef struct Choice Choice;
typedef struct Tok Tok;
typedef struct TokList TokList;
typedef struct SDoc SDoc;

class JField {
    char *name;
    const char *raw;
    int raw_len;

    JField(void) { this->name = nullptr; this->raw = ""; this->raw_len = 0; }
    JField(char *name, const char *raw, int raw_len) {
        this->name = name;
        this->raw = raw;
        this->raw_len = raw_len;
    }
    void drop(void) {}
};

class Tok {
    char *w;
    int n;

    Tok(char *w, int n) {
        this->w = w;
        this->n = n;
    }
};

class Blob {
    char sha[SHA_LEN + 1];
    char kind;
    char *data;
    int len;

    Blob(const char *sha, char kind, char *data, int len) {
        snprintf(this->sha, sizeof(this->sha), "%s", sha);
        this->kind = kind;
        this->data = data;
        this->len = len;
    }
    void drop(void) {}
};

class Rev {
    long rev;
    char *id;
    char kind;
    char blob[SHA_LEN + 1];

    Rev(long rev, char *id, char kind, const char *blob) {
        this->rev = rev;
        this->id = id;
        this->kind = kind;
        if (blob) snprintf(this->blob, sizeof(this->blob), "%s", blob);
        else this->blob[0] = 0;
    }
    void drop(void) {}
};

class Entry {
    char *key;
    long rev;

    Entry(char *key, long rev) {
        this->key = key;
        this->rev = rev;
    }
    Entry(void) { this->key = nullptr; this->rev = 0; }
    void drop(void) {}
};

/* Per-commit entry/change lists.  These grow geometrically on the heap
   instead of through CTL vector<..., arena>: the STL policy arena allows at
   most 128 live scopes, and one vector per commit exhausts that at ~60
   commits in one process. */
class EntryList {
    Entry *items;
    int n;
    int cap;

    EntryList(void) { this->items = nullptr; this->n = 0; this->cap = 0; }
    void drop(void) {
        if (this->items) free(this->items);
        this->items = nullptr;
        this->n = 0;
        this->cap = 0;
    }
    int size(void) { return this->n; }
    void push(char *key, long rev) {
        if (this->n == this->cap) {
            int nc = this->cap ? this->cap * 2 : 8;
            Entry *grown = (Entry *)realloc(this->items, sizeof(Entry) * (size_t)nc);
            if (!grown) return;
            this->items = grown;
            this->cap = nc;
        }
        this->items[this->n] = Entry(key, rev);
        this->n++;
    }
    void erase_at(int i) {
        for (int k = i + 1; k < this->n; k++) this->items[k - 1] = this->items[k];
        this->n--;
    }
};

class ChangeList {
    long *items;
    int n;
    int cap;

    ChangeList(void) { this->items = nullptr; this->n = 0; this->cap = 0; }
    void drop(void) {
        if (this->items) free(this->items);
        this->items = nullptr;
        this->n = 0;
        this->cap = 0;
    }
    int size(void) { return this->n; }
    long at(int i) { return this->items[i]; }
    void push(long rev) {
        if (this->n == this->cap) {
            int nc = this->cap ? this->cap * 2 : 8;
            long *grown = (long *)realloc(this->items, sizeof(long) * (size_t)nc);
            if (!grown) return;
            this->items = grown;
            this->cap = nc;
        }
        this->items[this->n] = rev;
        this->n++;
    }
};

class Commit {
    long gen;
    long p1, p2;
    long ts;
    long latest;
    long nchanges;
    char *branch;
    char *msg;
    EntryList ent;
    ChangeList chg;

    Commit(void) {
        this->gen = 0;
        this->p1 = 0;
        this->p2 = 0;
        this->ts = 0;
        this->latest = 0;
        this->nchanges = 0;
        this->branch = nullptr;
        this->msg = nullptr;
    }
    void drop(void) {
        this->ent.drop();
        this->chg.drop();
    }
    int nent(void) { return this->ent.size(); }
    int nchg(void) { return this->chg.size(); }
    char *entry_key(int i) { return this->ent.items[i].key; }
    long entry_rev(int i) { return this->ent.items[i].rev; }
    long chg_at(int i) { return this->chg.at(i); }
    int find_entry(const char *key) {
        for (int i = 0; i < this->ent.size(); i++) {
            if (strcmp(this->ent.items[i].key, key) == 0) return i;
        }
        return -1;
    }
    void set_entry_rev(int i, long rev) {
        if (i < 0 || i >= this->ent.n) return;
        this->ent.items[i].rev = rev;
    }
    void set_entry(char *key, long rev) {
        int i = this->find_entry(key);
        if (i >= 0) { this->set_entry_rev(i, rev); return; }
        this->ent.push(key, rev);
    }
    void del_entry(const char *key) {
        int i = this->find_entry(key);
        if (i >= 0) this->ent.erase_at(i);
    }
    void add_change(long rev) { this->chg.push(rev); }
    void sort_entries(void) {
        int n = this->ent.size();
        for (int i = 1; i < n; i++) {
            Entry cur = this->ent.items[i];
            int j = i - 1;
            while (j >= 0 && strcmp(this->ent.items[j].key, cur.key) > 0) {
                this->ent.items[j + 1] = this->ent.items[j];
                j--;
            }
            this->ent.items[j + 1] = cur;
        }
    }
};

class Ref {
    char type;
    char *name;
    long gen;

    Ref(char type, char *name, long gen) {
        this->type = type;
        this->name = name;
        this->gen = gen;
    }
    void drop(void) {}
};

class Pend {
    char *id;
    char kind;
    char blob[SHA_LEN + 1];

    Pend(char *id, char kind, const char *blob) {
        this->id = id;
        this->kind = kind;
        if (blob) snprintf(this->blob, sizeof(this->blob), "%s", blob);
        else this->blob[0] = 0;
    }
    void drop(void) {}
};

class Choice {
    char *key;
    char *choice;

    Choice(char *key, char *choice) {
        this->key = key;
        this->choice = choice;
    }
    void drop(void) {}
};

/* ------------------------------------------------------------------ */
/* error state                                                         */
/* ------------------------------------------------------------------ */

static const char *g_code = nullptr;
static char g_details[4096];
static int g_file_bytes = 0;

static int set_err(const char *code) {
    g_code = code;
    g_details[0] = 0;
    return -1;
}

static int set_err_details(const char *code, const char *details) {
    g_code = code;
    snprintf(g_details, sizeof(g_details), "%s", details ? details : "");
    return -1;
}

static int exit_for_code(const char *code) {
    if (strcmp(code, "ERR_CONFLICT") == 0 || strcmp(code, "ERR_PINNED") == 0 ||
        strcmp(code, "ERR_AMBIGUOUS_BASE") == 0 || strcmp(code, "ERR_HEAD_CHANGED") == 0) return 5;
    if (strcmp(code, "ERR_NOT_FOUND") == 0 || strcmp(code, "ERR_HISTORY_PRUNED") == 0 ||
        strcmp(code, "ERR_REV_OUT_OF_RANGE") == 0 || strcmp(code, "ERR_NO_INDEX") == 0) return 3;
    if (strcmp(code, "ERR_CORRUPT") == 0 || strcmp(code, "ERR_TORN_TAIL") == 0 ||
        strcmp(code, "ERR_UNSUPPORTED_VERSION") == 0) return 4;
    if (strcmp(code, "ERR_INVALID_ARG") == 0 || strcmp(code, "ERR_INVALID_ID") == 0 ||
        strcmp(code, "ERR_INVALID_JSON") == 0 || strcmp(code, "ERR_DUPLICATE_KEY") == 0 ||
        strcmp(code, "ERR_LIMIT_EXCEEDED") == 0 || strcmp(code, "ERR_ALREADY_EXISTS") == 0 ||
        strcmp(code, "ERR_INVALID_TEXT") == 0 || strcmp(code, "ERR_MEMORY_DISABLED") == 0 ||
        strcmp(code, "ERR_INVALID_VECTOR") == 0 || strcmp(code, "ERR_INVALID_EDGE") == 0 ||
        strcmp(code, "ERR_RESERVED_KEY") == 0) return 2;
    return 1;
}

static const char *message_for_code(const char *code) {
    if (strcmp(code, "ERR_HISTORY_PRUNED") == 0) return "Requested revision predates the retained window";
    if (strcmp(code, "ERR_PINNED") == 0) return "Retention would remove other branches or snapshots";
    if (strcmp(code, "ERR_CONFLICT") == 0) return "Resolve the listed keys before merging";
    if (strcmp(code, "ERR_AMBIGUOUS_BASE") == 0) return "Choose one of the common ancestors with --base";
    if (strcmp(code, "ERR_HEAD_CHANGED") == 0) return "The selected branch has advanced";
    if (strcmp(code, "ERR_MEMORY_DISABLED") == 0) return "Use init DB --memory or compact DB --output NEW_DB --memory";
    if (strcmp(code, "ERR_INVALID_TEXT") == 0) return "Expected valid UTF-8 text";
    if (strcmp(code, "ERR_RESERVED_KEY") == 0) return "Existing history uses a reserved memory key";
    if (strcmp(code, "ERR_INVALID_ID") == 0) return "Expected a nonempty ID without NUL, CR or LF";
    if (strcmp(code, "ERR_INVALID_JSON") == 0) return "Expected a valid UTF-8 JSON object with supported numbers";
    if (strcmp(code, "ERR_DUPLICATE_KEY") == 0) return "Repeated JSON object key";
    if (strcmp(code, "ERR_LIMIT_EXCEEDED") == 0) return "Input exceeds a size, nesting or number limit";
    if (strcmp(code, "ERR_INVALID_ARG") == 0) return "Invalid arguments. Run cplusdb --help";
    if (strcmp(code, "ERR_ALREADY_EXISTS") == 0) return "Destination already exists";
    if (strcmp(code, "ERR_NOT_FOUND") == 0) return "No live document at this revision";
    if (strcmp(code, "ERR_REV_OUT_OF_RANGE") == 0) return "Revision is newer than the database";
    if (strcmp(code, "ERR_CORRUPT") == 0) return "Invalid database or damaged record";
    if (strcmp(code, "ERR_TORN_TAIL") == 0) return "Incomplete last record";
    if (strcmp(code, "ERR_IO") == 0) return "File, lock, sync or stream operation failed";
    return "Internal error";
}

static void print_diagnostic(int with_line, long line, long imported) {
    const char *code = g_code ? g_code : "ERR_INTERNAL";
    fprintf(stderr, "{\"error\":{\"code\":\"%s\",\"message\":\"%s\"", code, message_for_code(code));
    if (with_line && line != 0) fprintf(stderr, ",\"line\":%ld,\"imported\":%ld", line, imported);
    if (g_details[0]) fprintf(stderr, "%s", g_details);
    fprintf(stderr, "}}\n");
}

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
static void sb_add_double(string<arena> *s, double v) {
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%.10g", v);
    s->append(tmp);
}
static void sb_out(string<arena> *s) {
    write_all(stdout, s->c_str(), (size_t)s->length());
}
/* escape for the line-oriented record log: no whitespace inside a field */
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
static void sb_add_esc(string<arena> *s, const char *p, int len) { str_escape(s, p, len); }
static void sb_add_escs(string<arena> *s, const char *p) { str_escape(s, p, (int)strlen(p)); }

/* JSON string quoting */
static void sb_json_quote(string<arena> *s, const char *p, int len) {
    static const char *hex = "0123456789abcdef";
    sb_addc(s, '"');
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == '"') sb_adds(s, "\\\"");
        else if (c == '\\') sb_adds(s, "\\\\");
        else if (c == '\n') sb_adds(s, "\\n");
        else if (c == '\r') sb_adds(s, "\\r");
        else if (c == '\t') sb_adds(s, "\\t");
        else if (c == '\b') sb_adds(s, "\\b");
        else if (c == '\f') sb_adds(s, "\\f");
        else if (c < 0x20 || c == 0x7f) {
            sb_adds(s, "\\u00");
            sb_addc(s, hex[(c >> 4) & 15]);
            sb_addc(s, hex[c & 15]);
        } else sb_addc(s, (char)c);
    }
    sb_addc(s, '"');
}
static void sb_json_quote_cstr(string<arena> *s, const char *p) { sb_json_quote(s, p, (int)strlen(p)); }

/* ------------------------------------------------------------------ */
/* base64                                                              */
/* ------------------------------------------------------------------ */

static void sb_base64(string<arena> *s, const char *p, int len) {
    static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int i = 0;
    while (i + 2 < len) {
        unsigned int v = ((unsigned char)p[i] << 16) | ((unsigned char)p[i + 1] << 8) | (unsigned char)p[i + 2];
        sb_addc(s, tbl[(v >> 18) & 63]);
        sb_addc(s, tbl[(v >> 12) & 63]);
        sb_addc(s, tbl[(v >> 6) & 63]);
        sb_addc(s, tbl[v & 63]);
        i += 3;
    }
    if (i < len) {
        unsigned int v = (unsigned char)p[i] << 16;
        int have = 1;
        if (i + 1 < len) { v |= (unsigned char)p[i + 1] << 8; have = 2; }
        sb_addc(s, tbl[(v >> 18) & 63]);
        sb_addc(s, tbl[(v >> 12) & 63]);
        if (have == 2) sb_addc(s, tbl[(v >> 6) & 63]); else sb_addc(s, '=');
        sb_addc(s, '=');
    }
}

static int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int base64_decode(const char *p, int len, char **out, int *outlen) {
    char *buf = (char *)malloc((size_t)(len / 4 + 2) * 3 + 4);
    if (!buf) return 0;
    int n = 0, i = 0;
    if (len % 4 != 0) { free(buf); return 0; }
    while (i < len) {
        int a = b64val(p[i]), b = b64val(p[i + 1]);
        int c = p[i + 2] == '=' ? -2 : b64val(p[i + 2]);
        int d = p[i + 3] == '=' ? -2 : b64val(p[i + 3]);
        if (a < 0 || b < 0) { free(buf); return 0; }
        if (c == -2 && d != -2) { free(buf); return 0; }
        if (c != -2 && c < 0) { free(buf); return 0; }
        if (d != -2 && d < 0) { free(buf); return 0; }
        buf[n++] = (char)((a << 2) | (b >> 4));
        if (c != -2) buf[n++] = (char)(((b & 15) << 4) | (c >> 2));
        if (d != -2 && c != -2) buf[n++] = (char)(((c & 3) << 6) | d);
        i += 4;
    }
    *out = buf;
    *outlen = n;
    return 1;
}

/* ------------------------------------------------------------------ */
/* utf-8 + ids/names                                                   */
/* ------------------------------------------------------------------ */

static int utf8_valid(const char *s, int len) {
    const unsigned char *p = (const unsigned char *)s;
    int i = 0;
    while (i < len) {
        unsigned char c = p[i];
        if (c < 0x80) { i++; continue; }
        int n;
        unsigned int cp;
        if ((c & 0xE0) == 0xC0) { n = 2; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { n = 3; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { n = 4; cp = c & 0x07; }
        else return 0;
        if (i + n > len) return 0;
        for (int k = 1; k < n; k++) {
            if ((p[i + k] & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (p[i + k] & 0x3F);
        }
        if (n == 2 && cp < 0x80) return 0;
        if (n == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return 0;
        if (n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return 0;
        i += n;
    }
    return 1;
}

static int check_id(const char *id) {
    int len = (int)strlen(id);
    if (len < 1 || len > 256) return set_err("ERR_INVALID_ID");
    for (int i = 0; i < len; i++) {
        if (id[i] == 0 || id[i] == '\r' || id[i] == '\n') return set_err("ERR_INVALID_ID");
    }
    if (!utf8_valid(id, len)) return set_err("ERR_INVALID_ID");
    return 0;
}

static int valid_name(const char *name) {
    int len = (int)strlen(name);
    if (len < 1 || len > 96) return 0;
    for (int i = 0; i < len; i++) {
        if (name[i] == 0 || name[i] == '\r' || name[i] == '\n' || name[i] == ':') return 0;
    }
    if (!utf8_valid(name, len)) return 0;
    return 1;
}

static int parse_u64_strict(const char *s, long *out, int allow_zero) {
    int len = (int)strlen(s);
    if (len == 0 || len > 18) return 0;
    long v = 0;
    for (int i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10 + (s[i] - '0');
    }
    if (!allow_zero && v == 0) return 0;
    *out = v;
    return 1;
}

/* ------------------------------------------------------------------ */
/* JSON validation, decoding, splitting                                */
/* ------------------------------------------------------------------ */

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char *js_decode_token(const char *p, int len, int *outlen);

class Jp {
    const char *p;
    int len;
    int pos;
    int err;
    int depth;

    Jp(const char *p, int len) {
        this->p = p;
        this->len = len;
        this->pos = 0;
        this->err = 0;
        this->depth = 0;
    }
    void drop(void) {}

    void ws(void) {
        while (this->pos < this->len) {
            char c = this->p[this->pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') this->pos++;
            else break;
        }
    }

    /* returns 0 ok, 1 invalid string */
    int string(void) {
        if (this->pos >= this->len || this->p[this->pos] != '"') return 1;
        this->pos++;
        while (this->pos < this->len) {
            unsigned char c = (unsigned char)this->p[this->pos];
            if (c == '"') { this->pos++; return 0; }
            if (c == '\\') {
                this->pos++;
                if (this->pos >= this->len) return 1;
                char e = this->p[this->pos++];
                if (e == 'u') {
                    if (this->pos + 4 > this->len) return 1;
                    int cp = 0;
                    for (int k = 0; k < 4; k++) {
                        int hv = hexval(this->p[this->pos + k]);
                        if (hv < 0) return 1;
                        cp = cp * 16 + hv;
                    }
                    this->pos += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (this->pos + 6 > this->len || this->p[this->pos] != '\\' || this->p[this->pos + 1] != 'u') return 1;
                        int lo = 0;
                        for (int k = 0; k < 4; k++) {
                            int hv = hexval(this->p[this->pos + 2 + k]);
                            if (hv < 0) return 1;
                            lo = lo * 16 + hv;
                        }
                        if (lo < 0xDC00 || lo > 0xDFFF) return 1;
                        this->pos += 6;
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) return 1;
                } else if (e != '"' && e != '\\' && e != '/' && e != 'b' && e != 'f' && e != 'n' && e != 'r' && e != 't') {
                    return 1;
                }
                continue;
            }
            if (c < 0x20) return 1;
            if (c < 0x80) { this->pos++; continue; }
            int n;
            unsigned int cp;
            if ((c & 0xE0) == 0xC0) { n = 2; cp = c & 0x1F; }
            else if ((c & 0xF0) == 0xE0) { n = 3; cp = c & 0x0F; }
            else if ((c & 0xF8) == 0xF0) { n = 4; cp = c & 0x07; }
            else return 1;
            if (this->pos + n > this->len) return 1;
            for (int k = 1; k < n; k++) {
                unsigned char cc = (unsigned char)this->p[this->pos + k];
                if ((cc & 0xC0) != 0x80) return 1;
                cp = (cp << 6) | (cc & 0x3F);
            }
            if (n == 2 && cp < 0x80) return 1;
            if (n == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return 1;
            if (n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return 1;
            this->pos += n;
        }
        return 1;
    }

    int number(void) {
        int start = this->pos;
        int p = this->pos;
        if (p < this->len && this->p[p] == '-') p++;
        if (p >= this->len) return 1;
        if (this->p[p] == '0') p++;
        else if (this->p[p] >= '1' && this->p[p] <= '9') {
            p++;
            while (p < this->len && this->p[p] >= '0' && this->p[p] <= '9') p++;
        } else return 1;
        if (p < this->len && this->p[p] == '.') {
            p++;
            if (p >= this->len || this->p[p] < '0' || this->p[p] > '9') return 1;
            while (p < this->len && this->p[p] >= '0' && this->p[p] <= '9') p++;
        }
        if (p < this->len && (this->p[p] == 'e' || this->p[p] == 'E')) {
            p++;
            if (p < this->len && (this->p[p] == '+' || this->p[p] == '-')) p++;
            if (p >= this->len || this->p[p] < '0' || this->p[p] > '9') return 1;
            while (p < this->len && this->p[p] >= '0' && this->p[p] <= '9') p++;
        }
        int nlen = p - start;
        if (nlen > 128) { this->err = 3; return 3; }
        char tmp[160];
        memcpy(tmp, this->p + start, (size_t)nlen);
        tmp[nlen] = 0;
        errno = 0;
        char *endp = nullptr;
        double dv = strtod(tmp, &endp);
        if (!isfinite(dv) || errno == ERANGE) { this->err = 1; return 1; }
        this->pos = p;
        return 0;
    }

    int literal(const char *lit) {
        int n = (int)strlen(lit);
        if (this->pos + n > this->len) return 1;
        if (memcmp(this->p + this->pos, lit, (size_t)n) != 0) return 1;
        this->pos += n;
        return 0;
    }

    int value(void) {
        this->ws();
        if (this->pos >= this->len) return 1;
        char c = this->p[this->pos];
        if (c == '{') {
            this->depth++;
            if (this->depth > 64) { this->err = 3; return 3; }
            this->pos++;
            this->ws();
            if (this->pos < this->len && this->p[this->pos] == '}') { this->pos++; this->depth--; return 0; }
            vector<char*, arena> names;
            int bad = 0;
            for (;;) {
                this->ws();
                if (this->pos >= this->len || this->p[this->pos] != '"') { bad = 1; break; }
                int ks = this->pos;
                if (this->string()) { bad = 1; break; }
                int nlen = 0;
                char *nm = js_decode_token(this->p + ks, this->pos - ks, &nlen);
                if (!nm) { bad = 1; break; }
                int dup = 0;
                for (int k = 0; k < (int)names.length(); k++) {
                    if (strcmp(names.at((size_t)k), nm) == 0) { dup = 1; break; }
                }
                if (dup) {
                    free(nm);
                    for (int q = 0; q < (int)names.length(); q++) free(names.at((size_t)q));
                    names.drop();
                    this->depth--;
                    return 2;
                }
                names.push(nm);
                this->ws();
                if (this->pos >= this->len || this->p[this->pos] != ':') { bad = 1; break; }
                this->pos++;
                int r = this->value();
                if (r) {
                    for (int q = 0; q < (int)names.length(); q++) free(names.at((size_t)q));
                    names.drop();
                    this->depth--;
                    return r;
                }
                this->ws();
                if (this->pos < this->len && this->p[this->pos] == ',') { this->pos++; continue; }
                if (this->pos < this->len && this->p[this->pos] == '}') { this->pos++; break; }
                bad = 1;
                break;
            }
            for (int q = 0; q < (int)names.length(); q++) free(names.at((size_t)q));
            names.drop();
            this->depth--;
            return bad ? 1 : 0;
        }
        if (c == '[') {
            this->depth++;
            if (this->depth > 64) { this->err = 3; return 3; }
            this->pos++;
            this->ws();
            if (this->pos < this->len && this->p[this->pos] == ']') { this->pos++; this->depth--; return 0; }
            for (;;) {
                int r = this->value();
                if (r) { this->depth--; return r; }
                this->ws();
                if (this->pos < this->len && this->p[this->pos] == ',') { this->pos++; continue; }
                if (this->pos < this->len && this->p[this->pos] == ']') { this->pos++; break; }
                this->depth--;
                return 1;
            }
            this->depth--;
            return 0;
        }
        if (c == '"') return this->string();
        if (c == '-' || (c >= '0' && c <= '9')) return this->number();
        if (c == 't') return this->literal("true");
        if (c == 'f') return this->literal("false");
        if (c == 'n') return this->literal("null");
        return 1;
    }

    void split_object(vector<JField, arena> *fields) {
        this->ws();
        if (this->pos >= this->len || this->p[this->pos] != '{') return;
        this->pos++;
        this->ws();
        if (this->pos < this->len && this->p[this->pos] == '}') return;
        for (;;) {
            this->ws();
            if (this->pos >= this->len || this->p[this->pos] != '"') return;
            int ks = this->pos;
            if (this->string()) return;
            int nlen = 0;
            char *nm = js_decode_token(this->p + ks, this->pos - ks, &nlen);
            if (!nm) return;
            this->ws();
            if (this->pos >= this->len || this->p[this->pos] != ':') { free(nm); return; }
            this->pos++;
            this->ws();
            int vs = this->pos;
            if (this->value()) { free(nm); return; }
            int ve = this->pos;
            JField f = JField(nm, this->p + vs, ve - vs);
            fields->push(f);
            this->ws();
            if (this->pos < this->len && this->p[this->pos] == ',') { this->pos++; continue; }
            if (this->pos < this->len && this->p[this->pos] == '}') break;
            break;
        }
    }

    /* 0 ok; 1 invalid json; 2 duplicate key; 3 limit exceeded */
    int validate(void) {
        if (this->len > MAX_DOC) return 3;
        this->ws();
        if (this->pos >= this->len || this->p[this->pos] != '{') return 1;
        int r = this->value();
        if (r) return r;
        this->ws();
        if (this->pos != this->len) return 1;
        return 0;
    }
};

static int js_validate(const char *p, int len) {
    Jp j = Jp(p, len);
    return j.validate();
}

static const char *json_err_code(int v) {
    if (v == 2) return "ERR_DUPLICATE_KEY";
    if (v == 3) return "ERR_LIMIT_EXCEEDED";
    return "ERR_INVALID_JSON";
}

static void sb_add_cp(string<arena> *s, unsigned int cp) {
    if (cp < 0x80) sb_addc(s, (char)cp);
    else if (cp < 0x800) {
        sb_addc(s, (char)(0xC0 | (cp >> 6)));
        sb_addc(s, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        sb_addc(s, (char)(0xE0 | (cp >> 12)));
        sb_addc(s, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_addc(s, (char)(0x80 | (cp & 0x3F)));
    } else {
        sb_addc(s, (char)(0xF0 | (cp >> 18)));
        sb_addc(s, (char)(0x80 | ((cp >> 12) & 0x3F)));
        sb_addc(s, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_addc(s, (char)(0x80 | (cp & 0x3F)));
    }
}

/* decode a JSON string token p[0..len) including its quotes into a
   NUL-terminated heap buffer; *outlen receives the byte length */
static char *js_decode_token(const char *p, int len, int *outlen) {
    if (len < 2 || p[0] != '"' || p[len - 1] != '"') return nullptr;
    char *buf = (char *)malloc((size_t)len + 8);
    if (!buf) return nullptr;
    int n = 0;
    int i = 1;
    while (i < len - 1) {
        unsigned char c = (unsigned char)p[i];
        if (c == '\\' && i + 1 < len - 1) {
            char e = p[i + 1];
            i += 2;
            if (e == '"') buf[n++] = '"';
            else if (e == '\\') buf[n++] = '\\';
            else if (e == '/') buf[n++] = '/';
            else if (e == 'b') buf[n++] = '\b';
            else if (e == 'f') buf[n++] = '\f';
            else if (e == 'n') buf[n++] = '\n';
            else if (e == 'r') buf[n++] = '\r';
            else if (e == 't') buf[n++] = '\t';
            else if (e == 'u' && i + 4 <= len - 1) {
                int cp = 0;
                for (int k = 0; k < 4; k++) {
                    int hv = hexval(p[i + k]);
                    cp = cp * 16 + (hv < 0 ? 0 : hv);
                }
                i += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= len - 1 && p[i] == '\\' && p[i + 1] == 'u') {
                    int lo = 0;
                    for (int k = 0; k < 4; k++) {
                        int hv = hexval(p[i + 2 + k]);
                        lo = lo * 16 + (hv < 0 ? 0 : hv);
                    }
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        i += 6;
                    }
                }
                if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
                if (cp == 0) { buf[n++] = 0; }
                else {
                    string<arena> tmp = "";
                    sb_add_cp(&tmp, (unsigned int)cp);
                    for (int k = 0; k < (int)tmp.length(); k++) buf[n++] = tmp.c_str()[k];
                    tmp.drop();
                }
            } else {
                buf[n++] = e;
            }
            continue;
        }
        buf[n++] = (char)c;
        i++;
    }
    buf[n] = 0;
    if (outlen) *outlen = n;
    return buf;
}

/* split a validated top-level JSON object into fields (decoded name + raw
   value span) in source order */
static void json_split_object(const char *p, int len, vector<JField, arena> *out) {
    Jp j = Jp(p, len);
    j.split_object(out);
}

static void jfield_get(vector<JField, arena> *v, const char *name, const char **raw, int *raw_len) {
    for (int i = 0; i < (int)v->length(); i++) {
        JField f = v->at((size_t)i);
        if (strcmp(f.name, name) == 0) { *raw = f.raw; *raw_len = f.raw_len; return; }
    }
    *raw = "";
    *raw_len = 0;
}

/* ------------------------------------------------------------------ */
/* tokenizer (BM25 text search)                                        */
/* ------------------------------------------------------------------ */

static int is_tok_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
}

class TokList {
    Tok **items;
    int n;
    int cap;

    TokList(void) { this->items = nullptr; this->n = 0; this->cap = 0; }

    void drop(void) {
        if (this->items) {
            for (int i = 0; i < this->n; i++) {
                Tok *t = this->items[i];
                if (t) {
                    if (t->w) free(t->w);
                    free(t);
                }
            }
            free(this->items);
        }
        this->items = nullptr;
        this->n = 0;
        this->cap = 0;
    }
    int count(void) { return this->n; }
    const char *word_at(int i) {
        Tok *t = this->items[i];
        return t->w;
    }
    void add(const char *w, int len) {
        char *t = (char *)malloc((size_t)len + 16);
        if (!t) return;
        for (int i = 0; i < len; i++) {
            unsigned char c = (unsigned char)w[i];
            if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
            t[i] = (char)c;
        }
        t[len] = 0;
        for (int i = 0; i < this->n; i++) {
            if (strcmp(this->items[i]->w, t) == 0) {
                this->items[i]->n++;
                free(t);
                return;
            }
        }
        if (this->n == this->cap) {
            int nc = this->cap ? this->cap * 2 : 16;
            Tok **grown = (Tok **)realloc(this->items, sizeof(Tok *) * (size_t)nc);
            if (!grown) { free(t); return; }
            this->items = grown;
            this->cap = nc;
        }
        Tok *tk = (Tok *)malloc(sizeof(Tok));
        if (!tk) { free(t); return; }
        *tk = Tok(t, 1);
        this->items[this->n] = tk;
        this->n++;
    }
    void tokenize(const char *s, int len) {
        int i = 0;
        while (i < len) {
            unsigned char c = (unsigned char)s[i];
            if (is_tok_char(c)) {
                int st = i;
                while (i < len && is_tok_char((unsigned char)s[i])) i++;
                this->add(s + st, i - st);
            } else i++;
        }
    }
    int tf(const char *w) {
        for (int i = 0; i < this->n; i++) {
            if (strcmp(this->items[i]->w, w) == 0) return this->items[i]->n;
        }
        return 0;
    }
    int total_tokens(void) {
        int total = 0;
        for (int i = 0; i < this->n; i++) total += this->items[i]->n;
        return total;
    }
    void sort(void) {
        for (int i = 1; i < this->n; i++) {
            Tok *cur = this->items[i];
            int j = i - 1;
            while (j >= 0 && strcmp(this->items[j]->w, cur->w) > 0) {
                this->items[j + 1] = this->items[j];
                j--;
            }
            this->items[j + 1] = cur;
        }
    }
};

class JW {
    const char *p;
    int len;
    int pos;
    TokList *out;

    JW(const char *p, int len, TokList *out) {
        this->p = p;
        this->len = len;
        this->pos = 0;
        this->out = out;
    }
    void drop(void) {}

    void ws(void) {
        while (this->pos < this->len) {
            char c = this->p[this->pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') this->pos++;
            else break;
        }
    }
    void skip_string(void) {
        if (this->pos >= this->len || this->p[this->pos] != '"') return;
        this->pos++;
        while (this->pos < this->len) {
            char c = this->p[this->pos];
            if (c == '\\') { this->pos += 2; continue; }
            if (c == '"') { this->pos++; return; }
            this->pos++;
        }
    }
    void string_value(void) {
        int st = this->pos;
        this->skip_string();
        int dlen = 0;
        char *dec = js_decode_token(this->p + st, this->pos - st, &dlen);
        if (dec) {
            this->out->tokenize(dec, dlen);
            free(dec);
        }
    }
    void value(void) {
        this->ws();
        if (this->pos >= this->len) return;
        char c = this->p[this->pos];
        if (c == '"') { this->string_value(); return; }
        if (c == '{') {
            this->pos++;
            this->ws();
            if (this->pos < this->len && this->p[this->pos] == '}') { this->pos++; return; }
            for (;;) {
                this->ws();
                if (this->pos >= this->len || this->p[this->pos] != '"') return;
                this->skip_string();
                this->ws();
                if (this->pos >= this->len || this->p[this->pos] != ':') return;
                this->pos++;
                this->value();
                this->ws();
                if (this->pos < this->len && this->p[this->pos] == ',') { this->pos++; continue; }
                if (this->pos < this->len && this->p[this->pos] == '}') { this->pos++; return; }
                return;
            }
        }
        if (c == '[') {
            this->pos++;
            this->ws();
            if (this->pos < this->len && this->p[this->pos] == ']') { this->pos++; return; }
            for (;;) {
                this->value();
                this->ws();
                if (this->pos < this->len && this->p[this->pos] == ',') { this->pos++; continue; }
                if (this->pos < this->len && this->p[this->pos] == ']') { this->pos++; return; }
                return;
            }
        }
        while (this->pos < this->len) {
            char d = this->p[this->pos];
            if (d == ',' || d == '}' || d == ']' || d == ' ' || d == '\t' || d == '\n' || d == '\r') break;
            this->pos++;
        }
    }
    void run(void) { this->value(); }
};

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

static void blob_hash(char kind, const char *data, int len, char out[SHA_LEN + 1]) {
    string<arena> tmp = "";
    tmp.push(kind);
    sb_addn(&tmp, data, len);
    hash_hex(tmp.c_str(), (int)tmp.length(), out);
    tmp.drop();
}

/* ------------------------------------------------------------------ */
/* model                                                               */
/* ------------------------------------------------------------------ */

class Db {
    stdlib_arena mem;
    vector<Blob*, arena> blobs;
    vector<Rev*, arena> revs;
    vector<Commit*, arena> commits;
    vector<Ref*, arena> refs;
    vector<char*, arena> name_pool;
    char path[1024];
    char active[128];
    long gen;
    long latest_rev;
    long floor;
    char write_branch[128];
    int in_shell;
    int ready;

    Db(void) {
        error e = error();
        this->path[0] = 0;
        snprintf(this->active, sizeof(this->active), "main");
        snprintf(this->write_branch, sizeof(this->write_branch), "main");
        this->gen = 0;
        this->latest_rev = 0;
        this->floor = 0;
        this->in_shell = 0;
        this->ready = 0;
        if (stdlib_arena_init(&this->mem, DB_ARENA_BYTES, &e) == STDLIB_OK) this->ready = 1;
    }

    int is_ready(void) { return this->ready; }

    char *alloc(size_t n) {
        error e = error();
        char *p = (char *)stdlib_arena_alloc(&this->mem, n, 8, &e);
        if (p == nullptr) { fprintf(stderr, "cplusdb: out of memory\n"); exit(1); }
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
    int nrevs(void) { return (int)this->revs.length(); }
    int ncommits(void) { return (int)this->commits.length(); }
    int nrefs(void) { return (int)this->refs.length(); }

    Blob *blob_at(int i) { return this->blobs.at((size_t)i); }
    Rev *rev_at(int i) { return this->revs.at((size_t)i); }
    Commit *commit_at(int i) { return this->commits.at((size_t)i); }
    Ref *ref_at(int i) { return this->refs.at((size_t)i); }

    long *gen_ptr(void) { return &this->gen; }
    long *latest_ptr(void) { return &this->latest_rev; }
    long *floor_ptr(void) { return &this->floor; }
    long get_gen(void) { return this->gen; }
    long get_latest(void) { return this->latest_rev; }
    long get_floor(void) { return this->floor; }
    const char *get_path(void) { return this->path; }
    const char *get_active(void) { return this->active; }
    const char *get_write_branch(void) { return this->write_branch; }
    void set_path(const char *p) { snprintf(this->path, sizeof(this->path), "%s", p); }
    void set_active(const char *p) { snprintf(this->active, sizeof(this->active), "%s", p); }
    void set_write_branch(const char *p) { snprintf(this->write_branch, sizeof(this->write_branch), "%s", p); }
    void set_gen(long g) { this->gen = g; }
    void set_latest(long g) { this->latest_rev = g; }
    void set_floor(long g) { this->floor = g; }

    int blob_find(const char *sha) {
        for (int i = 0; i < this->nblobs(); i++) {
            Blob *b = this->blob_at(i);
            if (strcmp(b->sha, sha) == 0) return i;
        }
        return -1;
    }
    Blob *blob_add(const char *sha, char kind, const char *data, int len) {
        Blob *b = (Blob *)this->alloc(sizeof(Blob));
        *b = Blob(sha, kind, this->dupn(data, len), len);
        this->blobs.push(b);
        return b;
    }
    const char *blob_intern(char kind, const char *data, int len, char out[SHA_LEN + 1]) {
        blob_hash(kind, data, len, out);
        int idx = this->blob_find(out);
        if (idx >= 0) return this->blob_at(idx)->sha;
        Blob *b = this->blob_add(out, kind, data, len);
        return b->sha;
    }
    Blob *blob_by_sha(const char *sha) {
        int i = this->blob_find(sha);
        return i >= 0 ? this->blob_at(i) : nullptr;
    }
    Rev *rev_by_num(long num) {
        for (int i = 0; i < this->nrevs(); i++) {
            Rev *r = this->rev_at(i);
            if (r->rev == num) return r;
        }
        return nullptr;
    }
    Commit *commit_by_gen(long gen) {
        if (gen == 0) return nullptr;
        for (int i = 0; i < this->ncommits(); i++) {
            Commit *c = this->commit_at(i);
            if (c->gen == gen) return c;
        }
        return nullptr;
    }
    Ref *ref_find(char type, const char *name) {
        for (int i = 0; i < this->nrefs(); i++) {
            Ref *r = this->ref_at(i);
            if (r->type == type && strcmp(r->name, name) == 0) return r;
        }
        return nullptr;
    }
    void ref_set(char type, const char *name, long gen) {
        Ref *r = this->ref_find(type, name);
        if (!r) {
            r = (Ref *)this->alloc(sizeof(Ref));
            *r = Ref(type, this->dup(name), gen);
            this->refs.push(r);
            return;
        }
        r->gen = gen;
    }
    void ref_remove(char type, const char *name) {
        for (int i = 0; i < this->nrefs(); i++) {
            Ref *r = this->ref_at(i);
            if (r->type == type && strcmp(r->name, name) == 0) {
                this->refs.erase((size_t)i);
                return;
            }
        }
    }
    Rev *tree_get(Commit *c, const char *key) {
        if (!c) return nullptr;
        int i = c->find_entry(key);
        if (i < 0) return nullptr;
        return this->rev_by_num(c->entry_rev(i));
    }
    void tree_put(Commit *c, const char *key, long rev) {
        int i = c->find_entry(key);
        if (i >= 0) { c->set_entry_rev(i, rev); return; }
        c->set_entry(this->dup(key), rev);
    }
    void tree_del(Commit *c, const char *key) { c->del_entry(key); }
    void chg_add(Commit *c, long rev) { c->add_change(rev); }
    Commit *commit_alloc(void) {
        Commit *c = (Commit *)this->alloc(sizeof(Commit));
        *c = Commit();
        return c;
    }
    Pend *pend_new(const char *id, char kind, const char *blob) {
        Pend *p = (Pend *)this->alloc(sizeof(Pend));
        *p = Pend(this->dup(id), kind, blob);
        return p;
    }
    char *str_unhex_n(const char *p, int len, int *outlen) {
        string<arena> out = "";
        for (int i = 0; i < len; i++) {
            if (p[i] == '%' && i + 2 < len) {
                int hi = hexval(p[i + 1]), lo = hexval(p[i + 2]);
                if (hi >= 0 && lo >= 0) { sb_addc(&out, (char)(hi * 16 + lo)); i += 2; continue; }
            }
            sb_addc(&out, p[i]);
        }
        int n = (int)out.length();
        char *r = this->dupn(out.c_str(), n);
        out.drop();
        if (outlen) *outlen = n;
        return r;
    }
    char *str_unhex(const char *p, int len) { return this->str_unhex_n(p, len, nullptr); }
    void append_bytes(const char *p, int len) {
        FILE *fp = fopen(this->get_path(), "ab");
        if (!fp) { fprintf(stderr, "cplusdb: cannot open %s for append\n", this->get_path()); exit(1); }
        write_all(fp, p, (size_t)len);
        fclose(fp);
    }
    void log_line(string<arena> *out) {
        sb_addc(out, '\n');
        this->append_bytes(out->c_str(), (int)out->length());
        out->drop();
    }
    long branch_head_gen(const char *name) {
        Ref *r = this->ref_find('b', name);
        if (r) return r->gen;
        if (strcmp(name, "main") == 0) return 0;
        return -1;
    }
    Commit *branch_head(const char *name) {
        long g = this->branch_head_gen(name);
        if (g <= 0) return nullptr;
        return this->commit_by_gen(g);
    }
    long snapshot_head_gen(const char *name) {
        Ref *r = this->ref_find('s', name);
        if (!r) return -1;
        return r->gen;
    }
    void meta_tx(void) {
        long g = this->get_gen() + 1;
        this->set_gen(g);
        string<arena> r = "";
        sb_adds(&r, "gen ");
        sb_addint(&r, g);
        this->log_line(&r);
    }
    void log_ref_set(char type, const char *name, long gen) {
        string<arena> r = "";
        sb_adds(&r, "ref ");
        sb_addc(&r, type);
        sb_addc(&r, ' ');
        sb_add_escs(&r, name);
        sb_addc(&r, ' ');
        sb_addint(&r, gen);
        this->log_line(&r);
        this->ref_set(type, name, gen);
    }
    void log_ref_remove(char type, const char *name) {
        string<arena> r = "";
        sb_adds(&r, "unref ");
        sb_addc(&r, type);
        sb_addc(&r, ' ');
        sb_add_escs(&r, name);
        this->log_line(&r);
        this->ref_remove(type, name);
    }
    void log_blob(const char *sha, char kind, const char *data, int len) {
        string<arena> r = "";
        sb_adds(&r, "blob ");
        sb_adds(&r, sha);
        sb_addc(&r, ' ');
        sb_addc(&r, kind);
        sb_addc(&r, ' ');
        sb_add_esc(&r, data, len);
        this->log_line(&r);
    }

    void drop(void) {
        for (int i = 0; i < this->ncommits(); i++) {
            Commit *c = this->commit_at(i);
            c->drop();
        }
        this->blobs.drop();
        this->revs.drop();
        this->commits.drop();
        this->refs.drop();
        this->name_pool.drop();
        error e = error();
        stdlib_arena_destroy(&this->mem, &e);
    }
};

/* ------------------------------------------------------------------ */
/* hashing + lookup helpers                                            */
/* ------------------------------------------------------------------ */

static void sort_keys(vector<char*, arena> *v) {
    int n = (int)v->length();
    for (int i = 1; i < n; i++) {
        char *cur = v->at((size_t)i);
        int j = i - 1;
        while (j >= 0 && strcmp(v->at((size_t)j), cur) > 0) {
            v->set((size_t)(j + 1), v->at((size_t)j));
            j--;
        }
        v->set((size_t)(j + 1), cur);
    }
}

/* ------------------------------------------------------------------ */
/* file log: load + append                                             */
/* ------------------------------------------------------------------ */




static void write_all(FILE *fp, const void *p, size_t n) {
    if (n && fwrite(p, 1, n, fp) != n) {
        fprintf(stderr, "cplusdb: write failed\n");
        exit(1);
    }
}

static int split_fields(const char *line, int len, char **out, int max) {
    int n = 0;
    int i = 0;
    while (i < len && n < max) {
        int s = i;
        while (i < len && line[i] != ' ') i++;
        out[n++] = (char *)line + s; /* points into line; caller copies as needed */
        if (i < len) i++;
    }
    return n;
}

/* split with a NUL copied token; len stored in lens[] */
static int split_fields_n(Db *db, const char *line, int len, char **out, int *lens, int max) {
    int n = 0;
    int i = 0;
    while (i < len && n < max) {
        int s = i;
        while (i < len && line[i] != ' ') i++;
        out[n] = db->dupn(line + s, i - s);
        lens[n] = i - s;
        n++;
        if (i < len) i++;
    }
    return n;
}


static int load_db(Db *db, const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    long sz = 0;
    if (fseek(fp, 0, SEEK_END) == 0) sz = ftell(fp);
    if (sz < 0) sz = 0;
    fseek(fp, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    size_t got = 0;
    if (buf) got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (!buf) return 0;
    buf[got] = 0;
    g_file_bytes = (int)got;
    int pos = 0;
    int len = (int)got;
    int first = 1;
    while (pos <= len) {
        if (pos == len) break;
        int e = pos;
        while (e < len && buf[e] != '\n') e++;
        int ll = e - pos;
        const char *line = &buf[pos];
        pos = e + 1;
        if (ll == 0) continue;
        if (first) {
            first = 0;
            if (ll < 4 || memcmp(line, "CDB2", 4) != 0) {
                if (ll >= 4 && memcmp(line, "CDB1", 4) == 0) return set_err("ERR_UNSUPPORTED_VERSION");
                return set_err("ERR_CORRUPT");
            }
            continue;
        }
        char *f[16];
        int fl[16];
        int nf = split_fields_n(db, line, ll, f, fl, 16);
        if (nf < 1) continue;
        if (strcmp(f[0], "blob") == 0 && nf >= 3) {
            char kind = 'j';
            if (fl[2] > 0) kind = f[2][0];
            int dl = 0;
            char *data = db->str_unhex_n(nf >= 4 ? f[3] : "", nf >= 4 ? fl[3] : 0, &dl);
            if (db->blob_find(f[1]) < 0) db->blob_add(f[1], kind, data, dl);
        } else if (strcmp(f[0], "rev") == 0 && nf >= 5) {
            long rv = atol(f[1]);
            Rev *r = (Rev *)db->alloc(sizeof(Rev));
            *r = Rev(rv, db->str_unhex(f[4], fl[4]), f[2][0], strcmp(f[3], "-") != 0 ? f[3] : nullptr);
            db->revs.push(r);
            if (rv > db->get_latest()) db->set_latest(rv);
        } else if (strcmp(f[0], "commit") == 0 && nf >= 9) {
            Commit *c = db->commit_alloc();
            c->gen = atol(f[1]);
            c->p1 = atol(f[2]);
            c->p2 = atol(f[3]);
            c->ts = atol(f[4]);
            c->branch = db->str_unhex(f[5], fl[5]);
            c->msg = db->str_unhex(f[6], fl[6]);
            c->latest = atol(f[7]);
            c->nchanges = atol(f[8]);
            db->commits.push(c);
            if (c->gen > db->get_gen()) db->set_gen(c->gen);
        } else if (strcmp(f[0], "entry") == 0 && nf >= 4) {
            Commit *c = db->commit_by_gen(atol(f[1]));
            if (c) {
                char *key = db->str_unhex(f[2], fl[2]);
                db->tree_put(c, key, atol(f[3]));
            }
        } else if (strcmp(f[0], "crev") == 0 && nf >= 3) {
            Commit *c = db->commit_by_gen(atol(f[1]));
            if (c) c->add_change(atol(f[2]));
        } else if (strcmp(f[0], "ref") == 0 && nf >= 4) {
            char type = f[1][0];
            char *name = db->str_unhex(f[2], fl[2]);
            db->ref_set(type, name, atol(f[3]));
        } else if (strcmp(f[0], "unref") == 0 && nf >= 3) {
            char type = f[1][0];
            char *name = db->str_unhex(f[2], fl[2]);
            db->ref_remove(type, name);
        } else if (strcmp(f[0], "active") == 0 && nf >= 2) {
            char *name = db->str_unhex(f[1], fl[1]);
            db->set_active(name);
        } else if (strcmp(f[0], "gen") == 0 && nf >= 2) {
            long g = atol(f[1]);
            if (g > db->get_gen()) db->set_gen(g);
        } else if (strcmp(f[0], "floor") == 0 && nf >= 2) {
            db->set_floor(atol(f[1]));
        }
    }
    free(buf);
    return 1;
}


/* ------------------------------------------------------------------ */
/* views, revisions, commits                                           */
/* ------------------------------------------------------------------ */

/* returns -1 for an unknown branch name (main always exists at gen 0) */








/* publish one committed transaction (edit or merge) with pending changes.
   returns the new commit in *out_commit (may be nullptr on error). */
static int publish(Db *db, const char *branch, const char *msg, long p1, long p2,
                   vector<Pend*, arena> *pends, Commit **out_commit) {
    long newgen = db->get_gen() + 1;
    db->set_gen(newgen);
    string<arena> out = "";
    Commit *base = db->commit_by_gen(p1);
    Commit *tree = db->commit_alloc();
    if (base) {
        for (int i = 0; i < base->nent(); i++) db->tree_put(tree, base->entry_key(i), base->entry_rev(i));
    }
    vector<long, arena> newrevs;
    int nrevs = (int)pends->length();
    for (int i = 0; i < nrevs; i++) {
        Pend *p = pends->at((size_t)i);
        long nrev = db->get_latest() + 1;
        db->set_latest(nrev);
        Rev *r = (Rev *)db->alloc(sizeof(Rev));
        *r = Rev(nrev, db->dup(p->id), p->kind, p->kind != 'd' ? p->blob : nullptr);
        db->revs.push(r);
        newrevs.push(nrev);

        string<arena> rl = "";
        sb_adds(&rl, "rev ");
        sb_addint(&rl, nrev);
        sb_addc(&rl, ' ');
        sb_addc(&rl, p->kind);
        sb_addc(&rl, ' ');
        sb_adds(&rl, p->kind == 'd' ? "-" : p->blob);
        sb_addc(&rl, ' ');
        sb_add_escs(&rl, p->id);
        sb_addn(&out, rl.c_str(), (int)rl.length());
        sb_addc(&out, '\n');
        rl.drop();

        if (p->kind == 'd') tree->del_entry(p->id);
        else db->tree_put(tree, p->id, nrev);
    }
    tree->sort_entries();
    long ts = (long)time(nullptr);
    /* commit header */
    {
        string<arena> cl = "";
        sb_adds(&cl, "commit ");
        sb_addint(&cl, newgen);
        sb_addc(&cl, ' ');
        sb_addint(&cl, p1);
        sb_addc(&cl, ' ');
        sb_addint(&cl, p2);
        sb_addc(&cl, ' ');
        sb_addint(&cl, ts);
        sb_addc(&cl, ' ');
        sb_add_escs(&cl, branch);
        sb_addc(&cl, ' ');
        sb_add_escs(&cl, msg);
        sb_addc(&cl, ' ');
        sb_addint(&cl, db->get_latest());
        sb_addc(&cl, ' ');
        sb_addint(&cl, nrevs);
        sb_addn(&out, cl.c_str(), (int)cl.length());
        sb_addc(&out, '\n');
        cl.drop();
    }
    for (int i = 0; i < nrevs; i++) {
        string<arena> cl = "";
        sb_adds(&cl, "crev ");
        sb_addint(&cl, newgen);
        sb_addc(&cl, ' ');
        sb_addint(&cl, newrevs.at((size_t)i));
        sb_addn(&out, cl.c_str(), (int)cl.length());
        sb_addc(&out, '\n');
        cl.drop();
    }
    for (int i = 0; i < tree->nent(); i++) {
        string<arena> el = "";
        sb_adds(&el, "entry ");
        sb_addint(&el, newgen);
        sb_addc(&el, ' ');
        sb_add_escs(&el, tree->entry_key(i));
        sb_addc(&el, ' ');
        sb_addint(&el, tree->entry_rev(i));
        sb_addn(&out, el.c_str(), (int)el.length());
        sb_addc(&out, '\n');
        el.drop();
    }
    {
        string<arena> rl = "";
        sb_adds(&rl, "ref b ");
        sb_add_escs(&rl, branch);
        sb_addc(&rl, ' ');
        sb_addint(&rl, newgen);
        sb_addn(&out, rl.c_str(), (int)rl.length());
        sb_addc(&out, '\n');
        rl.drop();
    }
    db->append_bytes(out.c_str(), (int)out.length());
    out.drop();

    Commit *nc = db->commit_alloc();
    nc->gen = newgen;
    nc->p1 = p1;
    nc->p2 = p2;
    nc->ts = ts;
    nc->latest = db->get_latest();
    nc->nchanges = nrevs;
    nc->branch = db->dup(branch);
    nc->msg = db->dup(msg);
    for (int i = 0; i < tree->nent(); i++) nc->set_entry(db->dup(tree->entry_key(i)), tree->entry_rev(i));
    for (int i = 0; i < nrevs; i++) nc->add_change(newrevs.at((size_t)i));
    db->commits.push(nc);
    db->ref_set('b', branch, newgen);
    if (out_commit) *out_commit = nc;
    return 0;
}

/* single mutation helper (put/delete/restore) */
static int publish_one(Db *db, const char *branch, char kind, const char *id, const char *blob, long *out_rev) {
    vector<Pend*, arena> pends;
    pends.push(db->pend_new(id, kind, blob));
    Commit *nc = nullptr;
    publish(db, branch, "edit", db->branch_head_gen(branch), 0, &pends, &nc);
    pends.drop();
    if (out_rev) *out_rev = db->get_latest();
    return 0;
}

/* first-parent chain of a commit, oldest first (gen 0 = empty) */
static void first_parent_chain(Db *db, Commit *head, vector<Commit*, arena> *out) {
    Commit *c = head;
    int guard = 0;
    while (c && guard++ < 100000) {
        out->push(c);
        c = db->commit_by_gen(c->p1);
    }
    int n = (int)out->length();
    for (int i = 0; i < n / 2; i++) {
        Commit *t = out->at((size_t)i);
        out->set((size_t)i, out->at((size_t)(n - 1 - i)));
        out->set((size_t)(n - 1 - i), t);
    }
}

/* find the live revision for id on the first-parent path of head, with rev <= ceiling
   (ceiling 0 = no ceiling). returns nullptr if absent/tombstoned. */
static Rev *resolve_at(Db *db, Commit *head, const char *id, long ceiling) {
    vector<Commit*, arena> chain;
    first_parent_chain(db, head, &chain);
    Rev *found = nullptr;
    for (int i = 0; i < (int)chain.length(); i++) {
        Commit *c = chain.at((size_t)i);
        for (int k = 0; k < c->nchg(); k++) {
            Rev *r = db->rev_by_num(c->chg_at(k));
            if (!r) continue;
            if (strcmp(r->id, id) != 0) continue;
            if (ceiling > 0 && r->rev > ceiling) continue;
            found = r;
        }
    }
    chain.drop();
    if (found && found->kind == 'd') return nullptr;
    return found;
}

/* latest (highest-rev) record for id at or before ceiling, including tombstones */
static Rev *history_at(Db *db, Commit *head, const char *id, long ceiling) {
    vector<Commit*, arena> chain;
    first_parent_chain(db, head, &chain);
    Rev *found = nullptr;
    for (int i = 0; i < (int)chain.length(); i++) {
        Commit *c = chain.at((size_t)i);
        for (int k = 0; k < c->nchg(); k++) {
            Rev *r = db->rev_by_num(c->chg_at(k));
            if (!r) continue;
            if (strcmp(r->id, id) != 0) continue;
            if (ceiling > 0 && r->rev > ceiling) continue;
            found = r;
        }
    }
    chain.drop();
    return found;
}

/* ------------------------------------------------------------------ */
/* output helpers                                                      */
/* ------------------------------------------------------------------ */

static void emit_doc_raw(string<arena> *b, const char *raw, int len, int single_line) {
    if (len == 0) { sb_adds(b, "null"); return; }
    if (!single_line) { sb_addn(b, raw, len); return; }
    for (int i = 0; i < len; i++) {
        char c = raw[i];
        if (c == '\r' || c == '\n') c = ' ';
        sb_addc(b, c);
    }
}

static const char *kind_name(char k) {
    if (k == 'j') return "json";
    if (k == 't') return "text";
    if (k == 'b') return "bytes";
    return "delete";
}

static void emit_row(string<arena> *b, Db *db, Rev *r, int include_id, int operation, long requested, int single_line) {
    sb_addc(b, '{');
    if (include_id) {
        sb_adds(b, "\"id\":");
        sb_json_quote_cstr(b, r->id);
        sb_addc(b, ',');
    }
    sb_adds(b, "\"rev\":");
    sb_addint(b, r->rev);
    if (requested > 0) {
        sb_adds(b, ",\"requested_rev\":");
        sb_addint(b, requested);
    }
    if (operation) {
        if (r->kind == 'd') sb_adds(b, ",\"op\":\"delete\"");
        else sb_adds(b, ",\"op\":\"put\"");
    }
    if (r->kind == 't' || r->kind == 'b') {
        sb_adds(b, ",\"type\":");
        sb_json_quote_cstr(b, kind_name(r->kind));
    }
    if (r->kind == 'd') {
        sb_adds(b, ",\"doc\":null");
    } else if (r->kind == 'j') {
        Blob *bl = db->blob_by_sha(r->blob);
        sb_adds(b, ",\"doc\":");
        if (bl) emit_doc_raw(b, bl->data, bl->len, single_line);
        else sb_adds(b, "null");
    } else if (r->kind == 't') {
        Blob *bl = db->blob_by_sha(r->blob);
        sb_adds(b, ",\"text\":");
        if (bl) sb_json_quote(b, bl->data, bl->len);
        else sb_adds(b, "\"\"");
    } else if (r->kind == 'b') {
        Blob *bl = db->blob_by_sha(r->blob);
        sb_adds(b, ",\"base64\":\"");
        if (bl) sb_base64(b, bl->data, bl->len);
        sb_addc(b, '"');
    }
    sb_addc(b, '}');
}

static int read_stream(FILE *fp, long maxbytes, string<arena> *out) {
    char chunk[65536];
    for (;;) {
        size_t got = fread(chunk, 1, sizeof(chunk), fp);
        if (got == 0) break;
        if (maxbytes > 0 && (long)(out->length() + got) > maxbytes) return -1;
        for (size_t i = 0; i < got; i++) out->push(chunk[i]);
    }
    return (int)out->length();
}

static int resolve_selector(Db *db, const char *flag, const char *arg, Commit **out) {
    if (strcmp(flag, "--commit") == 0) {
        long g = 0;
        if (!parse_u64_strict(arg, &g, 1)) return set_err("ERR_INVALID_ARG");
        if (g == 0) { *out = nullptr; return 0; }
        Commit *c = db->commit_by_gen(g);
        if (!c) return set_err("ERR_NOT_FOUND");
        *out = c;
        return 0;
    }
    if (strcmp(flag, "--branch") == 0) {
        long g = db->branch_head_gen(arg);
        if (g < 0) return set_err("ERR_NOT_FOUND");
        if (g == 0) { *out = nullptr; return 0; }
        Commit *c = db->commit_by_gen(g);
        if (!c) return set_err("ERR_CORRUPT");
        *out = c;
        return 0;
    }
    if (strcmp(flag, "--snapshot") == 0) {
        long g = db->snapshot_head_gen(arg);
        if (g < 0) return set_err("ERR_NOT_FOUND");
        if (g == 0) { *out = nullptr; return 0; }
        Commit *c = db->commit_by_gen(g);
        if (!c) return set_err("ERR_CORRUPT");
        *out = c;
        return 0;
    }
    return set_err("ERR_INVALID_ARG");
}

static long view_gen(Commit *c) { return c ? c->gen : 0; }

/* ------------------------------------------------------------------ */
/* commands: init, status, put, get, delete, restore, history          */
/* ------------------------------------------------------------------ */

static int cmd_init(Db *db) {
    FILE *probe = fopen(db->get_path(), "rb");
    if (probe) { fclose(probe); return set_err("ERR_ALREADY_EXISTS"); }
    FILE *fp = fopen(db->get_path(), "wb");
    if (!fp) return set_err("ERR_IO");
    fputs("CDB2\n", fp);
    fclose(fp);
    string<arena> r = "";
    sb_adds(&r, "{\"latest_rev\":0}\n");
    sb_out(&r);
    r.drop();
    return 0;
}

static int cmd_status(Db *db) {
    Commit *head = db->branch_head(db->get_active());
    string<arena> r = "";
    sb_adds(&r, "{\"format\":2,\"memory\":false,\"required_features\":[],\"branch\":");
    sb_json_quote_cstr(&r, db->get_active());
    sb_adds(&r, ",\"commit\":");
    sb_addint(&r, view_gen(head));
    sb_adds(&r, ",\"head_rev\":");
    sb_addint(&r, head ? head->latest : 0);
    sb_adds(&r, ",\"latest_rev\":");
    sb_addint(&r, db->get_latest());
    sb_adds(&r, ",\"bytes\":");
    sb_addint(&r, g_file_bytes);
    sb_adds(&r, ",\"retained_from\":");
    sb_addint(&r, db->get_floor());
    sb_adds(&r, ",\"tail_rows\":0,\"tail_bytes\":0,\"index_field\":\"\"}\n");
    sb_out(&r);
    r.drop();
    return 0;
}

static int cmd_put(Db *db, int argc, char **argv, int start) {
    if (argc <= start) return set_err("ERR_INVALID_ARG");
    const char *id = argv[start];
    char kind = 'j';
    int typed = 0;
    const char *pos_args[8];
    int npos = 0;
    for (int i = start + 1; i < argc; i++) {
        if (strcmp(argv[i], "--type") == 0) {
            if (typed || i + 1 >= argc) return set_err("ERR_INVALID_ARG");
            const char *t = argv[++i];
            if (strcmp(t, "json") == 0) kind = 'j';
            else if (strcmp(t, "text") == 0) kind = 't';
            else if (strcmp(t, "bytes") == 0) kind = 'b';
            else return set_err("ERR_INVALID_ARG");
            typed = 1;
        } else {
            if (npos >= 8) return set_err("ERR_INVALID_ARG");
            pos_args[npos++] = argv[i];
        }
    }
    if (check_id(id)) return -1;
    string<arena> data = "";
    int dlen = 0;
    if (npos == 1 && strcmp(pos_args[0], "--stdin") == 0) {
        dlen = read_stream(stdin, MAX_DOC, &data);
        if (dlen < 0) { data.drop(); set_err("ERR_LIMIT_EXCEEDED"); return -1; }
    } else if (npos == 2 && strcmp(pos_args[0], "--file") == 0) {
        FILE *fp = fopen(pos_args[1], "rb");
        if (!fp) return set_err("ERR_IO");
        dlen = read_stream(fp, MAX_DOC, &data);
        fclose(fp);
        if (dlen < 0) { data.drop(); set_err("ERR_LIMIT_EXCEEDED"); return -1; }
    } else if (npos == 1) {
        data.append(pos_args[0]);
        dlen = (int)data.length();
    } else return set_err("ERR_INVALID_ARG");

    if (kind == 'j') {
        int v = js_validate(data.c_str(), dlen);
        if (v) { data.drop(); set_err(json_err_code(v)); return -1; }
    } else if (kind == 't') {
        if (!utf8_valid(data.c_str(), dlen)) { data.drop(); return set_err("ERR_INVALID_TEXT"); }
    }
    char sha[SHA_LEN + 1];
    db->blob_intern(kind, data.c_str(), dlen, sha);
    db->log_blob(sha, kind, data.c_str(), dlen);
    data.drop();
    const char *branch = db->get_write_branch();
    long rev = 0;
    publish_one(db, branch, kind, id, sha, &rev);
    string<arena> r = "";
    sb_adds(&r, "{\"id\":");
    sb_json_quote_cstr(&r, id);
    sb_adds(&r, ",\"rev\":");
    sb_addint(&r, rev);
    sb_adds(&r, ",\"op\":\"put\"}\n");
    sb_out(&r);
    r.drop();
    return 0;
}

static int cmd_get(Db *db, int argc, char **argv) {
    if (argc < 3) return set_err("ERR_INVALID_ARG");
    const char *id = argv[2];
    if (check_id(id)) return -1;
    long rev = 0;
    int have_rev = 0;
    int raw = 0;
    int selected = 0;
    Commit *view = db->branch_head(db->get_active());
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--raw") == 0 && !raw) { raw = 1; continue; }
        if (i + 1 >= argc) return set_err("ERR_INVALID_ARG");
        if (strcmp(argv[i], "--rev") == 0 && !have_rev) {
            if (!parse_u64_strict(argv[i + 1], &rev, 0)) return set_err("ERR_INVALID_ARG");
            have_rev = 1;
            i++;
        } else if ((strcmp(argv[i], "--snapshot") == 0 || strcmp(argv[i], "--branch") == 0 ||
                    strcmp(argv[i], "--commit") == 0) && !selected) {
            if (resolve_selector(db, argv[i], argv[i + 1], &view)) return -1;
            selected = 1;
            i++;
        } else return set_err("ERR_INVALID_ARG");
    }
    long target = have_rev ? rev : 0;
    if (have_rev) {
        if (target > db->get_latest()) return set_err("ERR_REV_OUT_OF_RANGE");
        if (target < db->get_floor()) return set_err("ERR_HISTORY_PRUNED");
    }
    Rev *r = nullptr;
    if (have_rev) r = resolve_at(db, view, id, target);
    else r = view ? db->tree_get(view, id) : nullptr;
    if (!r) return set_err("ERR_NOT_FOUND");
    Blob *bl = db->blob_by_sha(r->blob);
    if (!bl) return set_err("ERR_CORRUPT");
    if (raw) {
        write_all(stdout, bl->data, (size_t)bl->len);
        return 0;
    }
    string<arena> out = "";
    emit_row(&out, db, r, 1, 0, have_rev ? target : 0, 0);
    sb_addc(&out, '\n');
    sb_out(&out);
    out.drop();
    return 0;
}

static int cmd_delete(Db *db, int argc, char **argv) {
    if (argc < 3) return set_err("ERR_INVALID_ARG");
    const char *id = argv[2];
    if (check_id(id)) return -1;
    for (int i = 3; i < argc; i++) return set_err("ERR_INVALID_ARG");
    const char *branch = db->get_write_branch();
    Commit *head = db->branch_head(branch);
    Rev *cur = head ? db->tree_get(head, id) : nullptr;
    if (!cur) return set_err("ERR_NOT_FOUND");
    long rev = 0;
    publish_one(db, branch, 'd', id, nullptr, &rev);
    string<arena> r = "";
    sb_adds(&r, "{\"id\":");
    sb_json_quote_cstr(&r, id);
    sb_adds(&r, ",\"rev\":");
    sb_addint(&r, rev);
    sb_adds(&r, ",\"op\":\"delete\"}\n");
    sb_out(&r);
    r.drop();
    return 0;
}

static int cmd_restore(Db *db, int argc, char **argv) {
    if (argc < 5 || strcmp(argv[3], "--rev") != 0) return set_err("ERR_INVALID_ARG");
    const char *id = argv[2];
    if (check_id(id)) return -1;
    long target = 0;
    if (!parse_u64_strict(argv[4], &target, 0)) return set_err("ERR_INVALID_ARG");
    for (int i = 5; i < argc; i++) return set_err("ERR_INVALID_ARG");
    if (target > db->get_latest()) return set_err("ERR_REV_OUT_OF_RANGE");
    if (target < db->get_floor()) return set_err("ERR_HISTORY_PRUNED");
    const char *branch = db->get_write_branch();
    Commit *head = db->branch_head(branch);
    Rev *old = resolve_at(db, head, id, target);
    if (!old) return set_err("ERR_NOT_FOUND");
    long rev = 0;
    publish_one(db, branch, old->kind, id, old->blob, &rev);
    string<arena> r = "";
    sb_adds(&r, "{\"id\":");
    sb_json_quote_cstr(&r, id);
    sb_adds(&r, ",\"rev\":");
    sb_addint(&r, rev);
    sb_adds(&r, ",\"op\":\"restore\",\"restored_from_rev\":");
    sb_addint(&r, old->rev);
    sb_adds(&r, "}\n");
    sb_out(&r);
    r.drop();
    return 0;
}

static int cmd_history(Db *db, int argc, char **argv) {
    if (argc < 3) return set_err("ERR_INVALID_ARG");
    const char *id = argv[2];
    if (check_id(id)) return -1;
    int selected = 0;
    Commit *view = db->branch_head(db->get_active());
    for (int i = 3; i < argc; i += 2) {
        if (i + 1 >= argc) return set_err("ERR_INVALID_ARG");
        if (!selected && (strcmp(argv[i], "--branch") == 0 || strcmp(argv[i], "--snapshot") == 0 ||
                          strcmp(argv[i], "--commit") == 0)) {
            if (resolve_selector(db, argv[i], argv[i + 1], &view)) return -1;
            selected = 1;
        } else return set_err("ERR_INVALID_ARG");
    }
    vector<Commit*, arena> chain;
    first_parent_chain(db, view, &chain);
    vector<Rev*, arena> rows;
    for (int i = 0; i < (int)chain.length(); i++) {
        Commit *c = chain.at((size_t)i);
        for (int k = 0; k < c->nchg(); k++) {
            Rev *r = db->rev_by_num(c->chg_at(k));
            if (r && strcmp(r->id, id) == 0) rows.push(r);
        }
    }
    chain.drop();
    if (rows.length() == 0) { rows.drop(); return set_err("ERR_NOT_FOUND"); }
    string<arena> out = "";
    sb_adds(&out, "{\"id\":");
    sb_json_quote_cstr(&out, id);
    sb_adds(&out, ",\"revisions\":[");
    for (int i = 0; i < (int)rows.length(); i++) {
        if (i > 0) sb_addc(&out, ',');
        emit_row(&out, db, rows.at((size_t)i), 0, 1, 0, 1);
    }
    sb_adds(&out, "]}\n");
    sb_out(&out);
    out.drop();
    rows.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* commands: branch, snapshot, use, log, scan, export, diff            */
/* ------------------------------------------------------------------ */

static void emit_ref_result(Db *db, char type, const char *name, long commit_gen, long rev, Commit *active_view) {
    (void)active_view;
    string<arena> r = "";
    sb_adds(&r, "{\"name\":");
    sb_json_quote_cstr(&r, name);
    sb_adds(&r, ",\"commit\":");
    sb_addint(&r, commit_gen);
    sb_adds(&r, ",\"rev\":");
    sb_addint(&r, rev);
    sb_adds(&r, ",\"branch\":");
    sb_json_quote_cstr(&r, db->get_active());
    sb_adds(&r, "}\n");
    sb_out(&r);
    r.drop();
    (void)type;
}

static int cmd_branch_snapshot_use(Db *db, int argc, char **argv) {
    const char *op = argv[0];
    if (strcmp(op, "use") == 0) {
        if (argc != 3) return set_err("ERR_INVALID_ARG");
        long g = db->branch_head_gen(argv[2]);
        if (g < 0) return set_err("ERR_NOT_FOUND");
        db->meta_tx();
        db->set_active(argv[2]);
        string<arena> r = "";
        sb_adds(&r, "active ");
        sb_add_escs(&r, argv[2]);
        db->log_line(&r);
        Commit *head = g > 0 ? db->commit_by_gen(g) : nullptr;
        emit_ref_result(db, 'b', argv[2], view_gen(head), head ? head->latest : 0, head);
        return 0;
    }
    int is_snap = strcmp(op, "snapshot") == 0;
    int is_branch = strcmp(op, "branch") == 0;
    if (!is_snap && !is_branch) return set_err("ERR_INVALID_ARG");
    char rtype = is_snap ? 's' : 'b';
    if (argc == 3 && strcmp(argv[2], "list") == 0) {
        string<arena> r = "";
        sb_adds(&r, is_snap ? "{\"snapshots\":[" : "{\"branches\":[");
        int first = 1;
        if (is_branch) {
            /* main is implicit; list it first */
            Commit *h = db->branch_head("main");
            sb_adds(&r, "{\"name\":\"main\",\"commit\":");
            sb_addint(&r, view_gen(h));
            sb_adds(&r, ",\"rev\":");
            sb_addint(&r, h ? h->latest : 0);
            if (strcmp(db->get_active(), "main") == 0) sb_adds(&r, ",\"active\":true");
            sb_addc(&r, '}');
            first = 0;
        }
        for (int i = 0; i < db->nrefs(); i++) {
            Ref *ref = db->ref_at(i);
            if (ref->type != rtype) continue;
            if (is_branch && strcmp(ref->name, "main") == 0) continue;
            Commit *h = ref->gen > 0 ? db->commit_by_gen(ref->gen) : nullptr;
            if (!first) sb_addc(&r, ',');
            first = 0;
            sb_adds(&r, "{\"name\":");
            sb_json_quote_cstr(&r, ref->name);
            sb_adds(&r, ",\"commit\":");
            sb_addint(&r, ref->gen);
            sb_adds(&r, ",\"rev\":");
            sb_addint(&r, h ? h->latest : 0);
            if (is_branch && strcmp(ref->name, db->get_active()) == 0) sb_adds(&r, ",\"active\":true");
            sb_addc(&r, '}');
        }
        sb_adds(&r, is_snap ? "]}\n" : "]}\n");
        sb_out(&r);
        r.drop();
        return 0;
    }
    if (argc == 4 && strcmp(argv[2], "create") == 0) {
        const char *name = argv[3];
        if (!valid_name(name)) return set_err("ERR_INVALID_ARG");
        if (db->ref_find(rtype, name)) return set_err("ERR_ALREADY_EXISTS");
        if (is_branch && strcmp(name, "main") == 0) return set_err("ERR_ALREADY_EXISTS");
        long src = 0;
        long src_rev = 0;
        if (is_snap) {
            Commit *h = db->branch_head(db->get_active());
            src = view_gen(h);
            src_rev = h ? h->latest : 0;
        } else {
            Commit *h = db->branch_head(db->get_active());
            src = view_gen(h);
            src_rev = h ? h->latest : 0;
        }
        db->meta_tx();
        db->log_ref_set(rtype, name, src);
        emit_ref_result(db, rtype, name, src, src_rev, nullptr);
        return 0;
    }
    if (argc == 6 && is_branch && strcmp(argv[2], "create") == 0 &&
        (strcmp(argv[4], "--snapshot") == 0 || strcmp(argv[4], "--from") == 0)) {
        const char *name = argv[3];
        if (!valid_name(name) || !valid_name(argv[5])) return set_err("ERR_INVALID_ARG");
        if (db->ref_find('b', name) || strcmp(name, "main") == 0) return set_err("ERR_ALREADY_EXISTS");
        long src = 0;
        Commit *h = nullptr;
        if (strcmp(argv[4], "--snapshot") == 0) {
            src = db->snapshot_head_gen(argv[5]);
            if (src < 0) return set_err("ERR_NOT_FOUND");
            h = src > 0 ? db->commit_by_gen(src) : nullptr;
        } else {
            long g = db->branch_head_gen(argv[5]);
            if (g < 0) return set_err("ERR_NOT_FOUND");
            src = g;
            h = src > 0 ? db->commit_by_gen(src) : nullptr;
        }
        db->meta_tx();
        db->log_ref_set('b', name, src);
        emit_ref_result(db, 'b', name, src, h ? h->latest : 0, h);
        return 0;
    }
    if (argc == 4 && strcmp(argv[2], "drop") == 0) {
        const char *name = argv[3];
        if (!valid_name(name)) return set_err("ERR_INVALID_ARG");
        if (is_branch && strcmp(name, db->get_active()) == 0) return set_err("ERR_INVALID_ARG");
        if (is_branch && strcmp(name, "main") == 0) return set_err("ERR_INVALID_ARG");
        if (!db->ref_find(rtype, name)) return set_err("ERR_NOT_FOUND");
        db->meta_tx();
        db->log_ref_remove(rtype, name);
        Commit *h = db->branch_head(db->get_active());
        emit_ref_result(db, rtype, name, view_gen(h), h ? h->latest : 0, h);
        return 0;
    }
    return set_err("ERR_INVALID_ARG");
}

static int cmd_log(Db *db, int argc, char **argv) {
    long max = -1;
    int selected = 0;
    Commit *view = db->branch_head(db->get_active());
    for (int i = 2; i < argc; i += 2) {
        if (i + 1 >= argc) return set_err("ERR_INVALID_ARG");
        if (strcmp(argv[i], "--limit") == 0 && max < 0) {
            if (!parse_u64_strict(argv[i + 1], &max, 4)) return set_err("ERR_INVALID_ARG");
            /* allow 0 limit? parse_u64 allow_zero handled by explicit check */
        } else if (!selected && (strcmp(argv[i], "--branch") == 0 || strcmp(argv[i], "--snapshot") == 0)) {
            if (resolve_selector(db, argv[i], argv[i + 1], &view)) return -1;
            selected = 1;
        } else return set_err("ERR_INVALID_ARG");
    }
    /* collect reachable commits */
    vector<Commit*, arena> seen;
    vector<Commit*, arena> stack;
    if (view) stack.push(view);
    while (stack.length() > 0) {
        Commit *c = stack.at(stack.length() - 1);
        stack.pop();
        int dup = 0;
        for (int i = 0; i < (int)seen.length(); i++) if (seen.at((size_t)i) == c) { dup = 1; break; }
        if (dup) continue;
        seen.push(c);
        Commit *p1 = db->commit_by_gen(c->p1);
        Commit *p2 = db->commit_by_gen(c->p2);
        if (p1) stack.push(p1);
        if (p2) stack.push(p2);
    }
    stack.drop();
    /* sort by gen descending (simple insertion sort) */
    for (int i = 1; i < (int)seen.length(); i++) {
        Commit *cur = seen.at((size_t)i);
        int j = i - 1;
        while (j >= 0 && seen.at((size_t)j)->gen < cur->gen) {
            seen.set((size_t)(j + 1), seen.at((size_t)j));
            j--;
        }
        seen.set((size_t)(j + 1), cur);
    }
    string<arena> out = "";
    long printed = 0;
    for (int i = 0; i < (int)seen.length(); i++) {
        if (max >= 0 && printed >= max) break;
        Commit *c = seen.at((size_t)i);
        sb_adds(&out, "{\"commit\":");
        sb_addint(&out, c->gen);
        sb_adds(&out, ",\"parents\":[");
        if (c->p1) sb_addint(&out, c->p1);
        if (c->p2) { if (c->p1) sb_addc(&out, ','); sb_addint(&out, c->p2); }
        sb_adds(&out, "],\"op\":");
        sb_adds(&out, c->p2 ? "\"merge\"" : "\"edit\"");
        sb_adds(&out, ",\"rev\":");
        sb_addint(&out, c->latest);
        sb_adds(&out, ",\"changes\":");
        sb_addint(&out, c->nchanges);
        sb_adds(&out, "}\n");
        printed++;
        if (out.length() > 60000) { sb_out(&out); out.drop(); }
    }
    if (out.length()) sb_out(&out);
    out.drop();
    seen.drop();
    return 0;
}

/* collect sorted live keys of a view (prefix-filtered) */
static void collect_live_keys(Db *db, Commit *view, const char *prefix, vector<char*, arena> *keys) {
    if (!view) return;
    int plen = (int)strlen(prefix);
    for (int i = 0; i < view->nent(); i++) {
        const char *k = view->entry_key(i);
        if (plen && strncmp(k, prefix, (size_t)plen) != 0) continue;
        keys->push(db->dup(k));
    }
    int n = (int)keys->length();
    sort_keys(keys);
}

static int cmd_scan_export(Db *db, int argc, char **argv, int is_export) {
    int selected = 0;
    Commit *view = db->branch_head(db->get_active());
    const char *prefix = "";
    int keys_only = 0;
    int all_rev = 0;
    int jsonl = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--prefix") == 0 && i + 1 < argc) { prefix = argv[++i]; continue; }
        if (is_export && strcmp(argv[i], "--format") == 0 && i + 1 < argc && strcmp(argv[i + 1], "jsonl") == 0 && !jsonl) {
            jsonl = 1; i++; continue;
        }
        if (!is_export && strcmp(argv[i], "--keys") == 0 && !keys_only) { keys_only = 1; continue; }
        if (is_export && strcmp(argv[i], "--all-revisions") == 0 && !all_rev) { all_rev = 1; continue; }
        if (!selected && (strcmp(argv[i], "--branch") == 0 || strcmp(argv[i], "--snapshot") == 0 ||
                          strcmp(argv[i], "--commit") == 0) && i + 1 < argc) {
            if (resolve_selector(db, argv[i], argv[i + 1], &view)) return -1;
            selected = 1; i++; continue;
        }
        return set_err("ERR_INVALID_ARG");
    }
    if (is_export && !jsonl) return set_err("ERR_INVALID_ARG");
    string<arena> out = "";
    int plen = (int)strlen(prefix);
    if (all_rev) {
        vector<Commit*, arena> chain;
        first_parent_chain(db, view, &chain);
        for (int i = 0; i < (int)chain.length(); i++) {
            Commit *c = chain.at((size_t)i);
            for (int k = 0; k < c->nchg(); k++) {
                Rev *r = db->rev_by_num(c->chg_at(k));
                if (!r) continue;
                if (plen && strncmp(r->id, prefix, (size_t)plen) != 0) continue;
                emit_row(&out, db, r, 1, 1, 0, 1);
                sb_addc(&out, '\n');
                if (out.length() > 60000) { sb_out(&out); out.drop(); }
            }
        }
        chain.drop();
    } else {
        vector<char*, arena> keys;
        collect_live_keys(db, view, prefix, &keys);
        for (int i = 0; i < (int)keys.length(); i++) {
            Rev *r = db->tree_get(view, keys.at((size_t)i));
            if (!r) continue;
            if (keys_only) {
                sb_adds(&out, "{\"id\":");
                sb_json_quote_cstr(&out, r->id);
                sb_adds(&out, ",\"rev\":");
                sb_addint(&out, r->rev);
                sb_adds(&out, ",\"type\":");
                sb_json_quote_cstr(&out, kind_name(r->kind));
                sb_adds(&out, "}\n");
            } else {
                emit_row(&out, db, r, 1, 0, 0, 1);
                sb_addc(&out, '\n');
            }
            if (out.length() > 60000) { sb_out(&out); out.drop(); }
        }
        keys.drop();
    }
    if (out.length()) sb_out(&out);
    out.drop();
    return 0;
}

/* resolve a diff endpoint: branch name, branch:NAME, snapshot:NAME, commit:N, @ */
static int resolve_endpoint(Db *db, const char *spec, Commit **out) {
    if (strcmp(spec, "@") == 0) {
        *out = db->branch_head(db->get_active());
        return 0;
    }
    if (strncmp(spec, "snapshot:", 9) == 0) return resolve_selector(db, "--snapshot", spec + 9, out);
    if (strncmp(spec, "commit:", 7) == 0) return resolve_selector(db, "--commit", spec + 7, out);
    if (strncmp(spec, "branch:", 7) == 0) return resolve_selector(db, "--branch", spec + 7, out);
    return resolve_selector(db, "--branch", spec, out);
}

static void cell_summary(string<arena> *b, Db *db, Rev *r) {
    if (!r) { sb_adds(b, "null"); return; }
    (void)db;
    sb_adds(b, "{\"rev\":");
    sb_addint(b, r->rev);
    sb_adds(b, ",\"type\":");
    sb_json_quote_cstr(b, kind_name(r->kind));
    sb_addc(b, '}');
}

static int cmd_diff(Db *db, int argc, char **argv) {
    const char *names[2];
    int nnames = 0;
    int values = 0;
    const char *prefix = "";
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--values") == 0) { values = 1; continue; }
        if (strcmp(argv[i], "--prefix") == 0 && i + 1 < argc) { prefix = argv[++i]; continue; }
        if (strncmp(argv[i], "--", 2) == 0) return set_err("ERR_INVALID_ARG");
        if (nnames >= 2) return set_err("ERR_INVALID_ARG");
        names[nnames++] = argv[i];
    }
    if (nnames < 1) return set_err("ERR_INVALID_ARG");
    Commit *from = nullptr;
    Commit *to = nullptr;
    if (nnames == 1) {
        from = db->branch_head(db->get_active());
        if (resolve_endpoint(db, names[0], &to)) return -1;
    } else {
        if (resolve_endpoint(db, names[0], &from)) return -1;
        if (resolve_endpoint(db, names[1], &to)) return -1;
    }
    int plen = (int)strlen(prefix);
    /* candidate keys = union of both trees */
    vector<char*, arena> keys;
    if (from) for (int i = 0; i < from->nent(); i++) {
        const char *k = from->entry_key(i);
        if (plen && strncmp(k, prefix, (size_t)plen) != 0) continue;
        keys.push(db->dup(k));
    }
    if (to) for (int i = 0; i < to->nent(); i++) {
        const char *k = to->entry_key(i);
        if (plen && strncmp(k, prefix, (size_t)plen) != 0) continue;
        int found = 0;
        for (int j = 0; j < (int)keys.length(); j++) if (strcmp(keys.at((size_t)j), k) == 0) { found = 1; break; }
        if (!found) keys.push(db->dup(k));
    }
    sort_keys(&keys);
    string<arena> out = "";
    sb_adds(&out, "{\"from\":");
    sb_addint(&out, view_gen(from));
    sb_adds(&out, ",\"to\":");
    sb_addint(&out, view_gen(to));
    sb_adds(&out, ",\"changes\":[");
    long count = 0;
    for (int i = 0; i < (int)keys.length(); i++) {
        const char *k = keys.at((size_t)i);
        Rev *a = from ? db->tree_get(from, k) : nullptr;
        Rev *b = to ? db->tree_get(to, k) : nullptr;
        int equal = 0;
        if (!a && !b) equal = 1;
        else if (a && b) {
            if (a->kind == b->kind) {
                Blob *ba = db->blob_by_sha(a->blob);
                Blob *bb = db->blob_by_sha(b->blob);
                if (ba && bb && ba->len == bb->len && memcmp(ba->data, bb->data, (size_t)ba->len) == 0) equal = 1;
            }
        }
        if (equal) continue;
        const char *change = !a ? "added" : (!b ? "removed" : "modified");
        if (count > 0) sb_addc(&out, ',');
        sb_adds(&out, "{\"id\":");
        sb_json_quote_cstr(&out, k);
        sb_adds(&out, ",\"change\":");
        sb_json_quote_cstr(&out, change);
        sb_adds(&out, ",\"before\":");
        if (values && a) emit_row(&out, db, a, 0, 0, 0, 1);
        else cell_summary(&out, db, a);
        sb_adds(&out, ",\"after\":");
        if (values && b) emit_row(&out, db, b, 0, 0, 0, 1);
        else cell_summary(&out, db, b);
        sb_addc(&out, '}');
        count++;
        if (out.length() > 60000) { sb_out(&out); out.drop(); }
    }
    sb_adds(&out, "],\"count\":");
    sb_addint(&out, count);
    sb_adds(&out, "}\n");
    sb_out(&out);
    out.drop();
    keys.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* commands: merge                                                     */
/* ------------------------------------------------------------------ */

static int same_cell(Db *db, Rev *a, Rev *b) {
    if (!a && !b) return 1;
    if (!a || !b) return 0;
    if (a->kind != b->kind) return 0;
    if (a->kind == 'd') return 1;
    Blob *ba = db->blob_by_sha(a->blob);
    Blob *bb = db->blob_by_sha(b->blob);
    if (!ba || !bb) return 0;
    return ba->len == bb->len && memcmp(ba->data, bb->data, (size_t)ba->len) == 0;
}

static int is_ancestor_gen(Db *db, long anc, long desc) {
    if (anc == desc) return 1;
    if (anc == 0) return 1;
    long stack[4096];
    int sp = 0;
    if (desc != 0) stack[sp++] = desc;
    int guard = 0;
    while (sp > 0 && guard++ < 200000) {
        long g = stack[--sp];
        Commit *c = db->commit_by_gen(g);
        if (!c) continue;
        if (c->p1 == anc || c->p2 == anc) return 1;
        if (c->p1 && sp < 4096) stack[sp++] = c->p1;
        if (c->p2 && sp < 4096) stack[sp++] = c->p2;
    }
    return 0;
}

static void add_unique_gen(Db *db, vector<long*, arena> *v, long g) {
    for (int i = 0; i < (int)v->length(); i++) if (*v->at((size_t)i) == g) return;
    long *p = (long *)db->alloc(sizeof(long));
    *p = g;
    v->push(p);
}

static void collect_ancestors(Db *db, long start, vector<long*, arena> *out) {
    long stack[4096];
    int sp = 0;
    stack[sp++] = start;
    int guard = 0;
    while (sp > 0 && guard++ < 200000) {
        long g = stack[--sp];
        int dup = 0;
        for (int i = 0; i < (int)out->length(); i++) if (*out->at((size_t)i) == g) { dup = 1; break; }
        if (dup) continue;
        add_unique_gen(db, out, g);
        if (g == 0) continue;
        Commit *c = db->commit_by_gen(g);
        if (!c) continue;
        if (sp < 4094) stack[sp++] = c->p1;
        if (sp < 4094) stack[sp++] = c->p2;
    }
}

static int find_merge_bases(Db *db, long a, long b, vector<long*, arena> *bases) {
    vector<long*, arena> sa;
    vector<long*, arena> sb;
    collect_ancestors(db, a, &sa);
    collect_ancestors(db, b, &sb);
    for (int i = 0; i < (int)sa.length(); i++) {
        long c = *sa.at((size_t)i);
        int in_b = 0;
        for (int j = 0; j < (int)sb.length(); j++) if (*sb.at((size_t)j) == c) { in_b = 1; break; }
        if (!in_b) continue;
        int dominated = 0;
        for (int j = 0; j < (int)sa.length(); j++) {
            long d = *sa.at((size_t)j);
            if (d == c) continue;
            int d_in_b = 0;
            for (int k = 0; k < (int)sb.length(); k++) if (*sb.at((size_t)k) == d) { d_in_b = 1; break; }
            if (!d_in_b) continue;
            if (is_ancestor_gen(db, c, d)) { dominated = 1; break; }
        }
        if (!dominated) add_unique_gen(db, bases, c);
    }
    sa.drop();
    sb.drop();
    if (bases->length() == 0) { long zero = 0; add_unique_gen(db, bases, zero); }
    return 0;
}

static void collect_field_names(Db *db, vector<JField, arena> *fields, vector<char*, arena> *names) {
    for (int i = 0; i < (int)fields->length(); i++) {
        JField fld = fields->at((size_t)i);
        const char *nm = fld.name;
        int f = 0;
        for (int j = 0; j < (int)names->length(); j++) if (strcmp(names->at((size_t)j), nm) == 0) { f = 1; break; }
        if (!f) names->push(db->dup(nm));
    }
}

/* combine three JSON objects by top-level fields; returns 1 on success */
static int combine_fields(Db *db, const char *base, int blen, const char *ours, int olen,
                          const char *theirs, int tlen, string<arena> *out) {
    vector<JField, arena> fb;
    vector<JField, arena> fo;
    vector<JField, arena> ft;
    json_split_object(base, blen, &fb);
    json_split_object(ours, olen, &fo);
    json_split_object(theirs, tlen, &ft);
    vector<char*, arena> names;
    collect_field_names(db, &fb, &names);
    collect_field_names(db, &fo, &names);
    collect_field_names(db, &ft, &names);
    sort_keys(&names);
    sb_addc(out, '{');
    int ok = 1;
    int first = 1;
    for (int n = 0; n < (int)names.length(); n++) {
        const char *nm = names.at((size_t)n);
        const char *bp = ""; int bpl = 0;
        const char *op = ""; int opl = 0;
        const char *tp = ""; int tpl = 0;
        jfield_get(&fb, nm, &bp, &bpl);
        jfield_get(&fo, nm, &op, &opl);
        jfield_get(&ft, nm, &tp, &tpl);
        int b_eq_o = (bpl == opl && (bpl == 0 || memcmp(bp, op, (size_t)bpl) == 0));
        int b_eq_t = (bpl == tpl && (bpl == 0 || memcmp(bp, tp, (size_t)bpl) == 0));
        int o_eq_t = (opl == tpl && (opl == 0 || memcmp(op, tp, (size_t)opl) == 0));
        if (!o_eq_t && !b_eq_o && !b_eq_t) { ok = 0; break; }
        const char *vp;
        int vpl;
        if (b_eq_o) { vp = tp; vpl = tpl; }
        else { vp = op; vpl = opl; }
        if (vpl == 0) continue;
        if (!first) sb_addc(out, ',');
        first = 0;
        sb_json_quote_cstr(out, nm);
        sb_addc(out, ':');
        sb_addn(out, vp, vpl);
        if ((long)out->length() > MAX_DOC) { ok = 0; set_err("ERR_LIMIT_EXCEEDED"); break; }
    }
    sb_addc(out, '}');
    names.drop();
    fb.drop();
    fo.drop();
    ft.drop();
    return ok;
}

static int cmd_merge(Db *db, int argc, char **argv) {
    if (argc < 3) return set_err("ERR_INVALID_ARG");
    const char *source = argv[2];
    if (!valid_name(source)) return set_err("ERR_INVALID_ARG");
    const char *branch = db->get_write_branch();
    if (strcmp(branch, source) == 0) return set_err("ERR_INVALID_ARG");
    int dry = 0, fields = 0;
    const char *policy = "";
    long base_req = -1;
    long source_head = -1;
    vector<Choice*, arena> choices;
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0 && !dry) { dry = 1; continue; }
        if (strcmp(argv[i], "--json-fields") == 0 && !fields) { fields = 1; continue; }
        if (strcmp(argv[i], "--ours") == 0 && policy[0] == 0) { policy = "ours"; continue; }
        if (strcmp(argv[i], "--theirs") == 0 && policy[0] == 0) { policy = "theirs"; continue; }
        if (strcmp(argv[i], "--if-source") == 0 && i + 1 < argc && source_head < 0) {
            if (!parse_u64_strict(argv[i + 1], &source_head, 1)) return set_err("ERR_INVALID_ARG");
            i++; continue;
        }
        if (strcmp(argv[i], "--base") == 0 && i + 1 < argc && base_req < 0) {
            if (!parse_u64_strict(argv[i + 1], &base_req, 1)) return set_err("ERR_INVALID_ARG");
            i++; continue;
        }
        if (strcmp(argv[i], "--resolve") == 0 && i + 2 < argc) {
            const char *key = argv[i + 1];
            const char *choice = argv[i + 2];
            if (strcmp(choice, "ours") != 0 && strcmp(choice, "theirs") != 0) return set_err("ERR_INVALID_ARG");
            if (check_id(key)) return -1;
            for (int k = 0; k < (int)choices.length(); k++) {
                if (strcmp(choices.at((size_t)k)->key, key) == 0) return set_err("ERR_INVALID_ARG");
            }
            Choice *ch = (Choice *)db->alloc(sizeof(Choice));
            *ch = Choice(db->dup(key), db->dup(choice));
            choices.push(ch);
            i += 2; continue;
        }
        return set_err("ERR_INVALID_ARG");
    }
    long src_gen = db->branch_head_gen(source);
    if (src_gen < 0) return set_err("ERR_NOT_FOUND");
    if (source_head >= 0) {
        if (source_head != src_gen) {
            char det[256];
            snprintf(det, sizeof(det), ",\"source\":\"%s\",\"actual\":%ld", source, src_gen);
            return set_err_details("ERR_HEAD_CHANGED", det);
        }
    }
    long our_gen = db->branch_head_gen(branch);
    Commit *ours = our_gen > 0 ? db->commit_by_gen(our_gen) : nullptr;
    Commit *theirs = src_gen > 0 ? db->commit_by_gen(src_gen) : nullptr;

    vector<long*, arena> bases;
    find_merge_bases(db, our_gen, src_gen, &bases);
    long chosen_base = -1;
    if (bases.length() == 1 && base_req < 0) {
        chosen_base = *bases.at(0);
    } else if (base_req >= 0) {
        for (int i = 0; i < (int)bases.length(); i++) if (*bases.at((size_t)i) == base_req) { chosen_base = base_req; break; }
        if (chosen_base < 0) { bases.drop(); return set_err("ERR_INVALID_ARG"); }
    } else {
        string<arena> det = ",\"bases\":[";
        for (int i = 0; i < (int)bases.length(); i++) {
            if (i > 0) sb_addc(&det, ',');
            sb_addint(&det, *bases.at((size_t)i));
        }
        sb_addc(&det, ']');
        char d2[4096];
        snprintf(d2, sizeof(d2), "%s", det.c_str());
        det.drop();
        bases.drop();
        return set_err_details("ERR_AMBIGUOUS_BASE", d2);
    }
    bases.drop();
    Commit *base = chosen_base > 0 ? db->commit_by_gen(chosen_base) : nullptr;

    /* candidate keys */
    vector<char*, arena> keys;
    {
        Commit *srcs[3];
        srcs[0] = base; srcs[1] = ours; srcs[2] = theirs;
        for (int s = 0; s < 3; s++) {
            Commit *cc = srcs[s];
            if (!cc) continue;
            for (int i = 0; i < cc->nent(); i++) {
                const char *k = cc->entry_key(i);
                int f = 0;
                for (int j = 0; j < (int)keys.length(); j++) if (strcmp(keys.at((size_t)j), k) == 0) { f = 1; break; }
                if (!f) keys.push(db->dup(k));
            }
        }
    }
    sort_keys(&keys);

    vector<Pend*, arena> pends;
    string<arena> conflicts = "";
    long unresolved = 0;
    long resolved = 0;
    for (int i = 0; i < (int)keys.length(); i++) {
        const char *k = keys.at((size_t)i);
        Rev *old = base ? db->tree_get(base, k) : nullptr;
        Rev *o = ours ? db->tree_get(ours, k) : nullptr;
        Rev *t = theirs ? db->tree_get(theirs, k) : nullptr;
        if (same_cell(db, old, t)) continue;
        if (same_cell(db, o, t)) continue;
        if (same_cell(db, o, old)) {
            if (t) pends.push(db->pend_new(k, t->kind, t->blob));
            else pends.push(db->pend_new(k, 'd', nullptr));
            continue;
        }
        int merged_ok = 0;
        if (fields && old && o && t && old->kind == 'j' && o->kind == 'j' && t->kind == 'j') {
            Blob *bo = db->blob_by_sha(old->blob);
            Blob *boo = db->blob_by_sha(o->blob);
            Blob *bt = db->blob_by_sha(t->blob);
            if (bo && boo && bt) {
                string<arena> merged = "";
                if (combine_fields(db, bo->data, bo->len, boo->data, boo->len, bt->data, bt->len, &merged)) {
                    char sha[SHA_LEN + 1];
                    db->blob_intern('j', merged.c_str(), (int)merged.length(), sha);
                    db->log_blob(sha, 'j', merged.c_str(), (int)merged.length());
                    pends.push(db->pend_new(k, 'j', sha));
                    merged_ok = 1;
                    resolved++;
                } else if (g_code && strcmp(g_code, "ERR_LIMIT_EXCEEDED") == 0) {
                    merged.drop();
                    keys.drop();
                    pends.drop();
                    choices.drop();
                    conflicts.drop();
                    return -1;
                }
                merged.drop();
            }
        }
        if (merged_ok) continue;
        /* explicit choice or policy */
        const char *choice = "";
        for (int c = 0; c < (int)choices.length(); c++) {
            Choice *ch = choices.at((size_t)c);
            if (strcmp(ch->key, k) == 0) {
                choice = ch->choice;
                ch->key[0] = 0; /* mark consumed (keys never start with NUL) */
                break;
            }
        }
        if (choice[0] == 0) choice = policy;
        if (strcmp(choice, "ours") == 0) { resolved++; continue; }
        if (strcmp(choice, "theirs") == 0) {
            if (t) pends.push(db->pend_new(k, t->kind, t->blob));
            else pends.push(db->pend_new(k, 'd', nullptr));
            resolved++;
            continue;
        }
        if (unresolved > 0) sb_addc(&conflicts, ',');
        sb_adds(&conflicts, "{\"id\":");
        sb_json_quote_cstr(&conflicts, k);
        sb_adds(&conflicts, ",\"base\":");
        cell_summary(&conflicts, db, old);
        sb_adds(&conflicts, ",\"ours\":");
        cell_summary(&conflicts, db, o);
        sb_adds(&conflicts, ",\"theirs\":");
        cell_summary(&conflicts, db, t);
        sb_addc(&conflicts, '}');
        unresolved++;
    }
    keys.drop();
    for (int c = 0; c < (int)choices.length(); c++) {
        if (choices.at((size_t)c)->key[0] != 0) {
            pends.drop();
            choices.drop();
            conflicts.drop();
            return set_err("ERR_INVALID_ARG");
        }
    }
    choices.drop();
    long nchanges = (long)pends.length();
    char det[8192];
    snprintf(det, sizeof(det), ",\"base\":%ld,\"ours\":%ld,\"theirs\":%ld,\"changes\":%ld,\"resolved\":%ld,\"conflicts\":[%s]",
             chosen_base, our_gen, src_gen, nchanges, resolved, conflicts.c_str());
    conflicts.drop();
    if (dry) {
        string<arena> out = "{\"dry_run\":true";
        sb_adds(&out, det);
        sb_adds(&out, "}\n");
        sb_out(&out);
        out.drop();
        pends.drop();
        return 0;
    }
    if (unresolved > 0) {
        pends.drop();
        return set_err_details("ERR_CONFLICT", det);
    }
    int up_to_date = (chosen_base == src_gen);
    if (up_to_date) {
        string<arena> out = "{\"commit\":";
        sb_addint(&out, our_gen);
        sb_adds(&out, ",\"up_to_date\":true");
        sb_adds(&out, det);
        sb_adds(&out, "}\n");
        sb_out(&out);
        out.drop();
        pends.drop();
        return 0;
    }
    char msg[300];
    snprintf(msg, sizeof(msg), "Merge branch '%s' into %s", source, branch);
    Commit *nc = nullptr;
    publish(db, branch, msg, our_gen, src_gen, &pends, &nc);
    pends.drop();
    string<arena> out = "{\"commit\":";
    sb_addint(&out, nc ? nc->gen : 0);
    sb_adds(&out, ",\"up_to_date\":false");
    sb_adds(&out, det);
    sb_adds(&out, "}\n");
    sb_out(&out);
    out.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* commands: get-many, search                                          */
/* ------------------------------------------------------------------ */

static int split_list(Db *db, const char *raw, int is_name, vector<char*, arena> *out) {
    int maxw = is_name ? 96 : 256;
    if ((int)strlen(raw) > (maxw + 1) * 256) return set_err("ERR_LIMIT_EXCEEDED");
    if (raw[0] == 0) return set_err("ERR_INVALID_ARG");
    const char *p = raw;
    for (;;) {
        const char *c = strchr(p, ',');
        int len = c ? (int)(c - p) : (int)strlen(p);
        char *item = db->dupn(p, len);
        if (len == 0) return set_err("ERR_INVALID_ARG");
        if (is_name) {
            if (!valid_name(item)) return set_err("ERR_INVALID_ARG");
        } else {
            if (check_id(item)) return -1;
        }
        for (int i = 0; i < (int)out->length(); i++) {
            if (strcmp(out->at((size_t)i), item) == 0) return set_err("ERR_INVALID_ARG");
        }
        out->push(item);
        if (out->length() > 256) return set_err("ERR_LIMIT_EXCEEDED");
        if (!c) break;
        p = c + 1;
    }
    return 0;
}

static int cmd_get_many(Db *db, int argc, char **argv) {
    vector<char*, arena> branches;
    vector<char*, arena> keys;
    int has_branches = 0, has_prefix = 0;
    char *prefix = nullptr;
    long limit = -1;
    for (int i = 2; i < argc; i += 2) {
        if (i + 1 >= argc) { branches.drop(); keys.drop(); return set_err("ERR_INVALID_ARG"); }
        const char *a = argv[i];
        const char *v = argv[i + 1];
        if (strcmp(a, "--branches") == 0 && !has_branches && !has_prefix) {
            if (split_list(db, v, 1, &branches)) { branches.drop(); keys.drop(); return -1; }
            has_branches = 1;
        } else if (strcmp(a, "--branches-prefix") == 0 && !has_prefix && !has_branches) {
            if ((int)strlen(v) > 96) { branches.drop(); keys.drop(); return set_err("ERR_INVALID_ARG"); }
            for (int k = 0; v[k]; k++) {
                if (v[k] == 0 || v[k] == '\r' || v[k] == '\n' || v[k] == ':') { branches.drop(); keys.drop(); return set_err("ERR_INVALID_ARG"); }
            }
            prefix = db->dup(v);
            has_prefix = 1;
        } else if (strcmp(a, "--keys") == 0 && keys.length() == 0) {
            if (split_list(db, v, 0, &keys)) { branches.drop(); keys.drop(); return -1; }
        } else if (strcmp(a, "--limit") == 0 && limit < 0) {
            if (!parse_u64_strict(v, &limit, 0) || limit > 65536) { branches.drop(); keys.drop(); return set_err("ERR_LIMIT_EXCEEDED"); }
        } else {
            branches.drop(); keys.drop();
            return set_err("ERR_INVALID_ARG");
        }
    }
    if (keys.length() == 0 || (!has_branches && !has_prefix)) {
        branches.drop(); keys.drop();
        if (has_branches || has_prefix) return set_err("ERR_INVALID_ARG");
        return set_err("ERR_INVALID_ARG");
    }
    if (limit < 0) limit = 65536;
    /* resolve explicit branches upfront: check all names before output */
    vector<char*, arena> names;
    if (has_branches) {
        for (int i = 0; i < (int)branches.length(); i++) {
            const char *nm = branches.at((size_t)i);
            if (db->branch_head_gen(nm) < 0) { branches.drop(); keys.drop(); return set_err("ERR_NOT_FOUND"); }
            names.push(db->dup(nm));
        }
    } else {
        /* all live branches (main first, then refs sorted) */
        const char *pfx = prefix != nullptr ? prefix : "";
        int plen0 = (int)strlen(pfx);
        if (!plen0 || strncmp("main", pfx, (size_t)plen0) == 0) names.push(db->dup("main"));
        for (int i = 0; i < db->nrefs(); i++) {
            Ref *r = db->ref_at(i);
            if (r->type != 'b' || strcmp(r->name, "main") == 0) continue;
            if (plen0 && strncmp(r->name, pfx, (size_t)plen0) != 0) continue;
            names.push(db->dup(r->name));
        }
        sort_keys(&names);
    }
    string<arena> out = "";
    long remaining = limit;
    int total = 0;
    for (int b = 0; b < (int)names.length() && remaining > 0; b++) {
        const char *nm = names.at((size_t)b);
        long g = db->branch_head_gen(nm);
        Commit *view = g > 0 ? db->commit_by_gen(g) : nullptr;
        for (int k = 0; k < (int)keys.length() && remaining > 0; k++) {
            const char *key = keys.at((size_t)k);
            Rev *r = view ? db->tree_get(view, key) : nullptr;
            sb_adds(&out, "{\"branch\":");
            sb_json_quote_cstr(&out, nm);
            sb_adds(&out, ",\"commit\":");
            sb_addint(&out, g > 0 ? g : 0);
            sb_adds(&out, ",\"key\":");
            sb_json_quote_cstr(&out, key);
            if (r) {
                sb_adds(&out, ",\"found\":true,\"rev\":");
                sb_addint(&out, r->rev);
                sb_adds(&out, ",\"kind\":");
                sb_json_quote_cstr(&out, kind_name(r->kind));
                if (r->kind == 'j') {
                    Blob *bl = db->blob_by_sha(r->blob);
                    sb_adds(&out, ",\"doc\":");
                    if (bl) emit_doc_raw(&out, bl->data, bl->len, 1);
                    else sb_adds(&out, "null");
                } else if (r->kind == 't') {
                    Blob *bl = db->blob_by_sha(r->blob);
                    sb_adds(&out, ",\"text\":");
                    if (bl) sb_json_quote(&out, bl->data, bl->len);
                    else sb_adds(&out, "\"\"");
                } else if (r->kind == 'b') {
                    Blob *bl = db->blob_by_sha(r->blob);
                    sb_adds(&out, ",\"base64\":\"");
                    if (bl) sb_base64(&out, bl->data, bl->len);
                    sb_addc(&out, '"');
                }
            } else {
                sb_adds(&out, ",\"found\":false");
            }
            sb_adds(&out, "}\n");
            remaining--;
            total++;
            if (out.length() > 50000) { sb_out(&out); out.drop(); }
        }
    }
    if (out.length()) sb_out(&out);
    out.drop();
    names.drop();
    branches.drop();
    keys.drop();
    (void)total;
    return 0;
}

class SDoc {
    char *id;
    TokList toks;
    int dl;
    double score;

    SDoc(const char *k) {
        this->id = (char *)malloc(strlen(k) + 1);
        strcpy(this->id, k);
        this->toks = TokList();
        this->dl = 0;
        this->score = 0.0;
    }
    void drop(void) {
        if (this->id) free(this->id);
        this->id = nullptr;
        this->toks.drop();
    }
};

static int cmd_search(Db *db, int argc, char **argv) {
    const char *text = nullptr;
    const char *prefix = "";
    long limit = 10;
    int have_limit = 0;
    int selected = 0;
    long at = -1;
    Commit *view = db->branch_head(db->get_active());
    for (int i = 2; i < argc; i += 2) {
        if (i + 1 >= argc) return set_err("ERR_INVALID_ARG");
        const char *a = argv[i];
        if (strcmp(a, "--text") == 0 && !text) { text = argv[i + 1]; }
        else if (strcmp(a, "--vector") == 0) { return set_err("ERR_MEMORY_DISABLED"); }
        else if (strcmp(a, "--prefix") == 0) { prefix = argv[i + 1]; }
        else if (strcmp(a, "--limit") == 0 && !have_limit) {
            if (!parse_u64_strict(argv[i + 1], &limit, 0) || limit > 1024) return set_err("ERR_LIMIT_EXCEEDED");
            have_limit = 1;
        } else if (strcmp(a, "--at") == 0 && !selected) {
            if (!parse_u64_strict(argv[i + 1], &at, 0)) return set_err("ERR_INVALID_ARG");
            if (at > db->get_latest()) return set_err("ERR_REV_OUT_OF_RANGE");
            if (at < db->get_floor()) return set_err("ERR_HISTORY_PRUNED");
            selected = 1;
        } else if ((strcmp(a, "--branch") == 0 || strcmp(a, "--snapshot") == 0 || strcmp(a, "--commit") == 0) && !selected) {
            if (resolve_selector(db, a, argv[i + 1], &view)) return -1;
            selected = 1;
        } else return set_err("ERR_INVALID_ARG");
    }
    if (!text) return set_err("ERR_INVALID_ARG");
    TokList qt = TokList();
    qt.tokenize(text, (int)strlen(text));
    if (qt.count() == 0) { qt.drop(); return set_err("ERR_INVALID_ARG"); }
    if (qt.count() > 256) { qt.drop(); return set_err("ERR_LIMIT_EXCEEDED"); }
    qt.sort();

    int plen = (int)strlen(prefix);
    vector<char*, arena> keys;
    if (at < 0) {
        collect_live_keys(db, view, prefix, &keys);
    } else {
        vector<Commit*, arena> chain;
        first_parent_chain(db, view, &chain);
        for (int i = 0; i < (int)chain.length(); i++) {
            Commit *c = chain.at((size_t)i);
            for (int k = 0; k < c->nchg(); k++) {
                Rev *r = db->rev_by_num(c->chg_at(k));
                if (!r || r->rev > at) continue;
                if (plen && strncmp(r->id, prefix, (size_t)plen) != 0) continue;
                int dup = 0;
                for (int j = 0; j < (int)keys.length(); j++) if (strcmp(keys.at((size_t)j), r->id) == 0) { dup = 1; break; }
                if (!dup) keys.push(db->dup(r->id));
            }
        }
        chain.drop();
        sort_keys(&keys);
    }
    vector<SDoc*, arena> docs;
    long total_tokens = 0;
    for (int i = 0; i < (int)keys.length(); i++) {
        const char *k = keys.at((size_t)i);
        if (k == nullptr) continue;
        Rev *r = at < 0 ? (view ? db->tree_get(view, k) : nullptr) : resolve_at(db, view, k, at);
        if (!r) continue;
        if (r->kind != 'j' && r->kind != 't') continue;
        Blob *bl = db->blob_by_sha(r->blob);
        if (!bl) continue;
        SDoc *d = (SDoc *)db->alloc(sizeof(SDoc));
        *d = SDoc(k);
        if (r->kind == 'j') {
            JW jw = JW(bl->data, bl->len, &d->toks);
            jw.run();
        } else d->toks.tokenize(bl->data, bl->len);
        d->dl = d->toks.total_tokens();
        total_tokens += d->dl;
        docs.push(d);
    }
    keys.drop();
    int ndocs = (int)docs.length();
    double avgdl = ndocs > 0 ? (double)total_tokens / (double)ndocs : 0.0;
    for (int i = 0; i < ndocs; i++) docs.at((size_t)i)->score = 0.0;
    for (int q = 0; q < qt.count(); q++) {
        const char *term = qt.word_at(q);
        int df = 0;
        for (int i = 0; i < ndocs; i++) {
            SDoc *dx = docs.at((size_t)i);
            if (dx->toks.tf(term) > 0) df++;
        }
        if (df == 0) continue;
        double idf = log(1.0 + ((double)ndocs - (double)df + 0.5) / ((double)df + 0.5));
        for (int i = 0; i < ndocs; i++) {
            SDoc *dx = docs.at((size_t)i);
            int tf = dx->toks.tf(term);
            if (tf == 0) continue;
            double norm = 1.2 * (0.25 + 0.75 * ((double)dx->dl / avgdl));
            dx->score += idf * ((double)tf * 2.2) / ((double)tf + norm);
        }
    }
    for (int i = 1; i < ndocs; i++) {
        SDoc *cur = docs.at((size_t)i);
        int j = i - 1;
        while (j >= 0) {
            SDoc *prev = docs.at((size_t)j);
            int after = (prev->score < cur->score) ||
                        (prev->score == cur->score && strcmp(prev->id, cur->id) > 0);
            if (!after) break;
            docs.set((size_t)(j + 1), prev);
            j--;
        }
        docs.set((size_t)(j + 1), cur);
    }
    string<arena> out = "";
    sb_adds(&out, "{\"commit\":");
    sb_addint(&out, view_gen(view));
    sb_adds(&out, ",\"hits\":[");
    long emitted = 0;
    for (int i = 0; i < ndocs && emitted < limit; i++) {
        SDoc *d = docs.at((size_t)i);
        if (d->score <= 0.0) continue;
        if (emitted > 0) sb_addc(&out, ',');
        sb_adds(&out, "{\"id\":");
        sb_json_quote_cstr(&out, d->id);
        sb_adds(&out, ",\"score\":");
        sb_add_double(&out, d->score);
        sb_adds(&out, ",\"text_rank\":");
        sb_addint(&out, emitted + 1);
        sb_adds(&out, ",\"text_score\":");
        sb_add_double(&out, d->score);
        sb_adds(&out, ",\"vector_rank\":null,\"vector_score\":null}");
        emitted++;
        if (out.length() > 60000) { sb_out(&out); out.drop(); }
    }
    sb_adds(&out, "]}\n");
    sb_out(&out);
    out.drop();
    for (int i = 0; i < ndocs; i++) {
        SDoc *dx = docs.at((size_t)i);
        dx->drop();
    }
    docs.drop();
    qt.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* commands: batch                                                     */
/* ------------------------------------------------------------------ */

class BReq {
    char *op;
    char *id;
    char kind;
    const char *doc;
    int doclen;
    char *data;
    int datalen;
    long rev;
    int has_rev;

    BReq(void) {
        this->op = nullptr;
        this->id = nullptr;
        this->kind = 'j';
        this->doc = nullptr;
        this->doclen = 0;
        this->data = nullptr;
        this->datalen = 0;
        this->rev = 0;
        this->has_rev = 0;
    }
    void clear(void) {
        if (this->op) free(this->op);
        if (this->id) free(this->id);
        if (this->data) free(this->data);
        this->op = nullptr;
        this->id = nullptr;
        this->data = nullptr;
    }
    void drop(void) { this->clear(); }

    /* parse one JSONL request line; returns 0 ok, -1 error set */
    int parse(const char *line, int len) {
        int v = js_validate(line, len);
        if (v) { set_err(json_err_code(v)); return -1; }
        vector<JField, arena> fs;
        json_split_object(line, len, &fs);
        JField fop = JField();
        JField fid = JField();
        JField fdoc = JField();
        JField ftext = JField();
        JField fb64 = JField();
        JField frev = JField();
        int has_op = 0, has_id = 0, has_doc = 0, has_text = 0, has_b64 = 0, has_rev = 0;
        for (int i = 0; i < (int)fs.length(); i++) {
            JField f = fs.at((size_t)i);
            if (strcmp(f.name, "op") == 0) { fop = JField(f.name, f.raw, f.raw_len); has_op = 1; }
            else if (strcmp(f.name, "id") == 0) { fid = JField(f.name, f.raw, f.raw_len); has_id = 1; }
            else if (strcmp(f.name, "doc") == 0) { fdoc = JField(f.name, f.raw, f.raw_len); has_doc = 1; }
            else if (strcmp(f.name, "text") == 0) { ftext = JField(f.name, f.raw, f.raw_len); has_text = 1; }
            else if (strcmp(f.name, "base64") == 0) { fb64 = JField(f.name, f.raw, f.raw_len); has_b64 = 1; }
            else if (strcmp(f.name, "rev") == 0) { frev = JField(f.name, f.raw, f.raw_len); has_rev = 1; }
            else { fs.drop(); set_err("ERR_INVALID_ARG"); return -1; }
        }
        if (!has_op || !has_id) { fs.drop(); set_err("ERR_INVALID_ARG"); return -1; }
        this->op = js_decode_token(fop.raw, fop.raw_len, nullptr);
        this->id = js_decode_token(fid.raw, fid.raw_len, nullptr);
        if (!this->op || !this->id) { fs.drop(); this->clear(); set_err("ERR_INVALID_JSON"); return -1; }
        if (check_id(this->id)) { fs.drop(); this->clear(); return -1; }
        const char *op = this->op;
        int is_put = strcmp(op, "put") == 0;
        int is_get = strcmp(op, "get") == 0;
        int is_hist = strcmp(op, "history") == 0;
        int is_del = strcmp(op, "delete") == 0;
        int is_res = strcmp(op, "restore") == 0;
        if (!is_put && !is_get && !is_hist && !is_del && !is_res) {
            fs.drop(); this->clear(); set_err("ERR_INVALID_ARG"); return -1;
        }
        if (has_rev) {
            long rv = 0;
            char rbuf[32];
            if (frev.raw_len < 1 || frev.raw_len > 18) { fs.drop(); this->clear(); set_err("ERR_INVALID_ARG"); return -1; }
            memcpy(rbuf, frev.raw, (size_t)frev.raw_len);
            rbuf[frev.raw_len] = 0;
            if (!parse_u64_strict(rbuf, &rv, is_get)) { fs.drop(); this->clear(); set_err("ERR_INVALID_ARG"); return -1; }
            this->rev = rv;
            this->has_rev = 1;
        }
        if (is_put) {
            int n = (has_doc ? 1 : 0) + (has_text ? 1 : 0) + (has_b64 ? 1 : 0);
            if (n != 1) { fs.drop(); this->clear(); set_err("ERR_INVALID_ARG"); return -1; }
            if (has_doc) {
                if (fdoc.raw_len < 1 || fdoc.raw[0] != '{') { fs.drop(); this->clear(); set_err("ERR_INVALID_JSON"); return -1; }
                int vv = js_validate(fdoc.raw, fdoc.raw_len);
                if (vv) { fs.drop(); this->clear(); set_err(json_err_code(vv)); return -1; }
                this->kind = 'j';
                this->doc = fdoc.raw;
                this->doclen = fdoc.raw_len;
            } else if (has_text) {
                int dl = 0;
                char *dec = js_decode_token(ftext.raw, ftext.raw_len, &dl);
                if (!dec) { fs.drop(); this->clear(); set_err("ERR_INVALID_JSON"); return -1; }
                if (!utf8_valid(dec, dl)) { free(dec); fs.drop(); this->clear(); set_err("ERR_INVALID_TEXT"); return -1; }
                this->kind = 't';
                this->data = dec;
                this->datalen = dl;
            } else {
                int dl = 0;
                char *dec = js_decode_token(fb64.raw, fb64.raw_len, &dl);
                if (!dec) { fs.drop(); this->clear(); set_err("ERR_INVALID_JSON"); return -1; }
                char *raw = nullptr;
                int rawlen = 0;
                if (!base64_decode(dec, dl, &raw, &rawlen)) { free(dec); fs.drop(); this->clear(); set_err("ERR_INVALID_ARG"); return -1; }
                free(dec);
                this->kind = 'b';
                this->data = raw;
                this->datalen = rawlen;
            }
        } else {
            if (has_doc || has_text || has_b64) { fs.drop(); this->clear(); set_err("ERR_INVALID_ARG"); return -1; }
            if (is_get && has_rev && this->rev == 0) { fs.drop(); this->clear(); set_err("ERR_INVALID_ARG"); return -1; }
            if (is_res && !has_rev) { fs.drop(); this->clear(); set_err("ERR_INVALID_ARG"); return -1; }
        }
        fs.drop();
        return 0;
    }
};

static long g_err_line = 0;

static void emit_history_buf(Db *db, Commit *view, const char *id, int single_line, string<arena> *out) {
    vector<Commit*, arena> chain;
    first_parent_chain(db, view, &chain);
    vector<Rev*, arena> rows;
    for (int i = 0; i < (int)chain.length(); i++) {
        Commit *c = chain.at((size_t)i);
        for (int k = 0; k < c->nchg(); k++) {
            Rev *r = db->rev_by_num(c->chg_at(k));
            if (r && strcmp(r->id, id) == 0) rows.push(r);
        }
    }
    chain.drop();
    if (rows.length() == 0) { rows.drop(); set_err("ERR_NOT_FOUND"); return; }
    sb_adds(out, "{\"id\":");
    sb_json_quote_cstr(out, id);
    sb_adds(out, ",\"revisions\":[");
    for (int i = 0; i < (int)rows.length(); i++) {
        if (i > 0) sb_addc(out, ',');
        emit_row(out, db, rows.at((size_t)i), 0, 1, 0, single_line);
    }
    sb_adds(out, "]}\n");
    rows.drop();
}

static void emit_error_line(const char *code) {
    string<arena> e = "{\"error\":{\"code\":";
    sb_json_quote_cstr(&e, code);
    sb_adds(&e, ",\"message\":");
    sb_json_quote_cstr(&e, message_for_code(code));
    sb_adds(&e, "}}\n");
    sb_out(&e);
    e.drop();
}

static void emit_put_out(string<arena> *out, const char *id, long rev) {
    sb_adds(out, "{\"id\":");
    sb_json_quote_cstr(out, id);
    sb_adds(out, ",\"rev\":");
    sb_addint(out, rev);
    sb_adds(out, ",\"op\":\"put\"}\n");
}

static int batch_run_one(Db *db, BReq *r, string<arena> *ans) {
    const char *branch = db->get_write_branch();
    Commit *head = db->branch_head(branch);
    if (strcmp(r->op, "put") == 0) {
        const char *data = r->kind == 'j' ? r->doc : r->data;
        int dlen = r->kind == 'j' ? r->doclen : r->datalen;
        char sha[SHA_LEN + 1];
        db->blob_intern(r->kind, data, dlen, sha);
        db->log_blob(sha, r->kind, data, dlen);
        long rev = 0;
        publish_one(db, branch, r->kind, r->id, sha, &rev);
        emit_put_out(ans, r->id, rev);
        return 0;
    }
    if (strcmp(r->op, "get") == 0) {
        Rev *rv = nullptr;
        if (r->has_rev) {
            if (r->rev > db->get_latest()) return set_err("ERR_REV_OUT_OF_RANGE");
            if (r->rev < db->get_floor()) return set_err("ERR_HISTORY_PRUNED");
            rv = resolve_at(db, head, r->id, r->rev);
        } else rv = head ? db->tree_get(head, r->id) : nullptr;
        if (!rv) return set_err("ERR_NOT_FOUND");
        emit_row(ans, db, rv, 1, 0, r->has_rev ? r->rev : 0, 1);
        sb_addc(ans, '\n');
        return 0;
    }
    if (strcmp(r->op, "history") == 0) {
        emit_history_buf(db, head, r->id, 1, ans);
        if (g_code) return -1;
        return 0;
    }
    if (strcmp(r->op, "delete") == 0) {
        Rev *cur = head ? db->tree_get(head, r->id) : nullptr;
        if (!cur) return set_err("ERR_NOT_FOUND");
        long rev = 0;
        publish_one(db, branch, 'd', r->id, nullptr, &rev);
        sb_adds(ans, "{\"id\":");
        sb_json_quote_cstr(ans, r->id);
        sb_adds(ans, ",\"rev\":");
        sb_addint(ans, rev);
        sb_adds(ans, ",\"op\":\"delete\"}\n");
        return 0;
    }
    /* restore */
    if (r->rev > db->get_latest()) return set_err("ERR_REV_OUT_OF_RANGE");
    if (r->rev < db->get_floor()) return set_err("ERR_HISTORY_PRUNED");
    Rev *old = resolve_at(db, head, r->id, r->rev);
    if (!old) return set_err("ERR_NOT_FOUND");
    long rev = 0;
    publish_one(db, branch, old->kind, r->id, old->blob, &rev);
    sb_adds(ans, "{\"id\":");
    sb_json_quote_cstr(ans, r->id);
    sb_adds(ans, ",\"rev\":");
    sb_addint(ans, rev);
    sb_adds(ans, ",\"op\":\"restore\",\"restored_from_rev\":");
    sb_addint(ans, old->rev);
    sb_adds(ans, "}\n");
    return 0;
}

class PCell {
    int present;
    char kind;
    char blob[SHA_LEN + 1];

    PCell(void) {
        this->present = 0;
        this->kind = 0;
        this->blob[0] = 0;
    }
    void drop(void) {}
};

static void pending_lookup(Db *db, Commit *head, vector<Pend*, arena> *pends, const char *id, PCell *out) {
    out->present = 0;
    for (int i = (int)pends->length() - 1; i >= 0; i--) {
        Pend *p = pends->at((size_t)i);
        if (strcmp(p->id, id) == 0) {
            if (p->kind == 'd') { out->present = 0; return; }
            out->present = 1;
            out->kind = p->kind;
            memcpy(out->blob, p->blob, SHA_LEN + 1);
            return;
        }
    }
    Rev *r = head ? db->tree_get(head, id) : nullptr;
    if (r) {
        out->present = 1;
        out->kind = r->kind;
        memcpy(out->blob, r->blob, SHA_LEN + 1);
    }
}

static int cmd_batch(Db *db, int argc, char **argv) {
    int atomic = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--atomic") == 0 && !atomic) atomic = 1;
        else return set_err("ERR_INVALID_ARG");
    }
    string<arena> batch = "";
    int len = read_stream(stdin, (long)512 * 1024 * 1024, &batch);
    if (len < 0) { batch.drop(); return set_err("ERR_IO"); }
    const char *batchbuf = batch.c_str();
    const char *branch = db->get_write_branch();
    Commit *head = db->branch_head(branch);
    vector<Pend*, arena> pends;
    vector<char*, arena> answers;
    vector<char*, arena> staged_blobs;
    int pos = 0;
    long line_no = 0;
    int rc = 0;
    while (pos < len) {
        int e = pos;
        while (e < len && batchbuf[e] != '\n') e++;
        int ll = e - pos;
        if (ll > 0 && batchbuf[pos + ll - 1] == '\r') ll--;
        const char *line = batchbuf + pos;
        pos = e + 1;
        line_no++;
        int blank = 1;
        for (int k = 0; k < ll; k++) if (line[k] != ' ' && line[k] != '\t' && line[k] != '\r') { blank = 0; break; }
        if (blank) continue;
        BReq req = BReq();
        if (req.parse(line, ll)) {
            if (atomic) { g_err_line = line_no; rc = -1; break; }
            const char *code = g_code ? g_code : "ERR_INVALID_ARG";
            int cls = exit_for_code(code);
            if (cls == 2 || cls == 3) { emit_error_line(code); continue; }
            rc = -1; break;
        }
        if (atomic) {
            if (strcmp(req.op, "put") == 0) {
                const char *data = req.kind == 'j' ? req.doc : req.data;
                int dlen = req.kind == 'j' ? req.doclen : req.datalen;
                char sha[SHA_LEN + 1];
                db->blob_intern(req.kind, data, dlen, sha);
                int already = 0;
                for (int sb = 0; sb < (int)staged_blobs.length(); sb++) {
                    if (strcmp(staged_blobs.at((size_t)sb), sha) == 0) { already = 1; break; }
                }
                if (!already) staged_blobs.push(db->dup(sha));
                pends.push(db->pend_new(req.id, req.kind, sha));
                string<arena> a = "";
                emit_put_out(&a, req.id, db->get_latest() + (long)pends.length());
                answers.push(db->dup(a.c_str()));
                a.drop();
            } else if (strcmp(req.op, "delete") == 0) {
                PCell cell = PCell();
                pending_lookup(db, head, &pends, req.id, &cell);
                if (!cell.present) { g_err_line = line_no; req.clear(); set_err("ERR_NOT_FOUND"); rc = -1; break; }
                pends.push(db->pend_new(req.id, 'd', nullptr));
                string<arena> a = "";
                sb_adds(&a, "{\"id\":");
                sb_json_quote_cstr(&a, req.id);
                sb_adds(&a, ",\"rev\":");
                sb_addint(&a, db->get_latest() + (long)pends.length());
                sb_adds(&a, ",\"op\":\"delete\"}\n");
                answers.push(db->dup(a.c_str()));
                a.drop();
            } else if (strcmp(req.op, "restore") == 0) {
                if (req.rev > db->get_latest()) { g_err_line = line_no; req.clear(); set_err("ERR_REV_OUT_OF_RANGE"); rc = -1; break; }
                if (req.rev < db->get_floor()) { g_err_line = line_no; req.clear(); set_err("ERR_HISTORY_PRUNED"); rc = -1; break; }
                Rev *old = resolve_at(db, head, req.id, req.rev);
                if (!old) { g_err_line = line_no; req.clear(); set_err("ERR_NOT_FOUND"); rc = -1; break; }
                pends.push(db->pend_new(req.id, old->kind, old->blob));
                string<arena> a = "";
                sb_adds(&a, "{\"id\":");
                sb_json_quote_cstr(&a, req.id);
                sb_adds(&a, ",\"rev\":");
                sb_addint(&a, db->get_latest() + (long)pends.length());
                sb_adds(&a, ",\"op\":\"restore\",\"restored_from_rev\":");
                sb_addint(&a, old->rev);
                sb_adds(&a, "}\n");
                answers.push(db->dup(a.c_str()));
                a.drop();
            } else {
                g_err_line = line_no;
                req.clear();
                set_err("ERR_INVALID_ARG");
                rc = -1;
                break;
            }
            req.clear();
            continue;
        }
        string<arena> a = "";
        int r = batch_run_one(db, &req, &a);
        req.clear();
        if (r) {
            const char *code = g_code ? g_code : "ERR_INTERNAL";
            int cls = exit_for_code(code);
            if (cls == 2 || cls == 3) {
                a.drop();
                emit_error_line(code);
                continue;
            }
            a.drop();
            rc = -1;
            break;
        }
        sb_out(&a);
        a.drop();
    }
    if (atomic && rc == 0) {
        for (int sb = 0; sb < (int)staged_blobs.length(); sb++) {
            Blob *bl = db->blob_by_sha(staged_blobs.at((size_t)sb));
            if (bl) db->log_blob(bl->sha, bl->kind, bl->data, bl->len);
        }
        if (pends.length() > 0) {
            Commit *nc = nullptr;
            publish(db, branch, "atomic batch", db->branch_head_gen(branch), 0, &pends, &nc);
        }
        for (int i = 0; i < (int)answers.length(); i++) {
            const char *s = answers.at((size_t)i);
            write_all(stdout, s, strlen(s));
        }
    }
    pends.drop();
    answers.drop();
    staged_blobs.drop();
    batch.drop();
    if (rc != 0) return -1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* commands: verify, compact, import                                   */
/* ------------------------------------------------------------------ */

static int verify_db(Db *db) {
    for (int i = 0; i < db->nblobs(); i++) {
        Blob *b = db->blob_at(i);
        char sha[SHA_LEN + 1];
        blob_hash(b->kind, b->data, b->len, sha);
        if (strcmp(sha, b->sha) != 0) return 1;
    }
    for (int i = 0; i < db->nrevs(); i++) {
        Rev *r = db->rev_at(i);
        if (r->kind != 'd' && !db->blob_by_sha(r->blob)) return 1;
    }
    for (int i = 0; i < db->ncommits(); i++) {
        Commit *c = db->commit_at(i);
        if (c->p1 != 0 && !db->commit_by_gen(c->p1)) return 1;
        if (c->p2 != 0 && !db->commit_by_gen(c->p2)) return 1;
        for (int k = 0; k < c->nent(); k++) if (!db->rev_by_num(c->entry_rev(k))) return 1;
        for (int k = 0; k < c->nchg(); k++) if (!db->rev_by_num(c->chg_at(k))) return 1;
    }
    for (int i = 0; i < db->nrefs(); i++) {
        Ref *r = db->ref_at(i);
        if (r->gen != 0 && !db->commit_by_gen(r->gen)) return 1;
    }
    return 0;
}

static int cmd_verify(Db *db, int argc, char **argv) {
    if (argc != 2) return set_err("ERR_INVALID_ARG");
    if (verify_db(db)) return set_err("ERR_CORRUPT");
    string<arena> r = "";
    sb_adds(&r, "{\"ok\":true,\"format\":2,\"latest_rev\":");
    sb_addint(&r, db->get_latest());
    sb_adds(&r, ",\"transactions\":");
    sb_addint(&r, db->get_gen());
    sb_adds(&r, ",\"pages\":0,\"bytes\":");
    sb_addint(&r, g_file_bytes);
    sb_adds(&r, "}\n");
    sb_out(&r);
    r.drop();
    return 0;
}

static void build_state_records(Db *db, int trim, long keep, string<arena> *out, long *kept_rows, long *new_floor) {
    long floor = db->get_floor();
    if (trim && keep > 0 && keep < db->get_latest()) {
        long f2 = db->get_latest() - keep + 1;
        if (f2 > floor) floor = f2;
    }
    *new_floor = floor;
    int trimmed = floor > db->get_floor();
    /* collect rev records to keep */
    vector<Rev*, arena> kept;
    if (!trimmed) {
        for (int i = 0; i < db->nrevs(); i++) kept.push(db->rev_at(i));
    } else {
        for (int i = 0; i < db->nrevs(); i++) {
            Rev *r = db->rev_at(i);
            if (r->rev >= floor) kept.push(r);
        }
        Commit *active_head = db->branch_head(db->get_active());
        if (active_head) {
            for (int i = 0; i < active_head->nent(); i++) {
                Rev *r = db->rev_by_num(active_head->entry_rev(i));
                if (r && r->rev < floor) {
                    int f = 0;
                    for (int j = 0; j < (int)kept.length(); j++) if (kept.at((size_t)j) == r) { f = 1; break; }
                    if (!f) kept.push(r);
                }
            }
        }
    }
    /* sort kept by rev ascending */
    for (int i = 1; i < (int)kept.length(); i++) {
        Rev *cur = kept.at((size_t)i);
        int j = i - 1;
        while (j >= 0 && kept.at((size_t)j)->rev > cur->rev) {
            kept.set((size_t)(j + 1), kept.at((size_t)j));
            j--;
        }
        kept.set((size_t)(j + 1), cur);
    }
    /* blobs referenced by kept revisions */
    for (int i = 0; i < (int)kept.length(); i++) {
        Rev *r = kept.at((size_t)i);
        if (r->kind == 'd') continue;
        Blob *b = db->blob_by_sha(r->blob);
        if (!b) continue;
        int dup = 0;
        for (int j = 0; j < i; j++) {
            Rev *p = kept.at((size_t)j);
            if (p->kind != 'd' && strcmp(p->blob, r->blob) == 0) { dup = 1; break; }
        }
        if (dup) continue;
        sb_adds(out, "blob ");
        sb_adds(out, b->sha);
        sb_addc(out, ' ');
        sb_addc(out, b->kind);
        sb_addc(out, ' ');
        sb_add_esc(out, b->data, b->len);
        sb_addc(out, '\n');
    }
    for (int i = 0; i < (int)kept.length(); i++) {
        Rev *r = kept.at((size_t)i);
        if (r->kind == 'd') continue;
        /* blob line already emitted above if referenced */
    }
    for (int i = 0; i < (int)kept.length(); i++) {
        Rev *r = kept.at((size_t)i);
        sb_adds(out, "rev ");
        sb_addint(out, r->rev);
        sb_addc(out, ' ');
        sb_addc(out, r->kind);
        sb_addc(out, ' ');
        sb_adds(out, r->kind == 'd' ? "-" : r->blob);
        sb_addc(out, ' ');
        sb_add_escs(out, r->id);
        sb_addc(out, '\n');
    }
    *kept_rows = (long)kept.length();
    if (trimmed) {
        Commit *active_head = db->branch_head(db->get_active());
        long latest = db->get_latest();
        sb_adds(out, "commit 1 0 0 ");
        sb_addint(out, (long)time(nullptr));
        sb_adds(out, " main retained ");
        sb_addint(out, latest);
        sb_addc(out, ' ');
        sb_addint(out, *kept_rows);
        sb_addc(out, '\n');
        for (int i = 0; i < (int)kept.length(); i++) {
            sb_adds(out, "crev 1 ");
            sb_addint(out, kept.at((size_t)i)->rev);
            sb_addc(out, '\n');
        }
        if (active_head) {
            for (int i = 0; i < active_head->nent(); i++) {
                sb_adds(out, "entry 1 ");
                sb_add_escs(out, active_head->entry_key(i));
                sb_addc(out, ' ');
                sb_addint(out, active_head->entry_rev(i));
                sb_addc(out, '\n');
            }
        }
        sb_adds(out, "ref b main 1\n");
        sb_adds(out, "active main\n");
        sb_adds(out, "gen 1\n");
        sb_adds(out, "floor ");
        sb_addint(out, floor);
        sb_addc(out, '\n');
    } else {
        for (int i = 0; i < db->ncommits(); i++) {
            Commit *c = db->commit_at(i);
            sb_adds(out, "commit ");
            sb_addint(out, c->gen);
            sb_addc(out, ' ');
            sb_addint(out, c->p1);
            sb_addc(out, ' ');
            sb_addint(out, c->p2);
            sb_addc(out, ' ');
            sb_addint(out, c->ts);
            sb_addc(out, ' ');
            sb_add_escs(out, c->branch);
            sb_addc(out, ' ');
            sb_add_escs(out, c->msg);
            sb_addc(out, ' ');
            sb_addint(out, c->latest);
            sb_addc(out, ' ');
            sb_addint(out, c->nchanges);
            sb_addc(out, '\n');
            for (int k = 0; k < c->nchg(); k++) {
                sb_adds(out, "crev ");
                sb_addint(out, c->gen);
                sb_addc(out, ' ');
                sb_addint(out, c->chg_at(k));
                sb_addc(out, '\n');
            }
            for (int k = 0; k < c->nent(); k++) {
                sb_adds(out, "entry ");
                sb_addint(out, c->gen);
                sb_addc(out, ' ');
                sb_add_escs(out, c->entry_key(k));
                sb_addc(out, ' ');
                sb_addint(out, c->entry_rev(k));
                sb_addc(out, '\n');
            }
        }
        for (int i = 0; i < db->nrefs(); i++) {
            Ref *r = db->ref_at(i);
            if (r->type == 'b' && strcmp(r->name, "main") == 0 && r->gen == 0) continue;
            sb_adds(out, "ref ");
            sb_addc(out, r->type);
            sb_addc(out, ' ');
            sb_add_escs(out, r->name);
            sb_addc(out, ' ');
            sb_addint(out, r->gen);
            sb_addc(out, '\n');
        }
        sb_adds(out, "active ");
        sb_add_escs(out, db->get_active());
        sb_addc(out, '\n');
        sb_adds(out, "gen ");
        sb_addint(out, db->get_gen());
        sb_addc(out, '\n');
        if (db->get_floor() > 0) {
            sb_adds(out, "floor ");
            sb_addint(out, db->get_floor());
            sb_addc(out, '\n');
        }
    }
    kept.drop();
}

static int cmd_compact(Db *db, int argc, char **argv) {
    const char *output = nullptr;
    long keep = 0;
    int have_keep = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--output") == 0 && i + 1 < argc && !output) { output = argv[++i]; }
        else if (strcmp(argv[i], "--keep-last") == 0 && i + 1 < argc && !have_keep) {
            if (!parse_u64_strict(argv[++i], &keep, 0)) return set_err("ERR_INVALID_ARG");
            have_keep = 1;
        } else return set_err("ERR_INVALID_ARG");
    }
    if (verify_db(db)) return set_err("ERR_CORRUPT");
    int trim = have_keep && db->get_floor() >= 0 && keep > 0 && keep < db->get_latest();
    if (trim) {
        for (int i = 0; i < db->nrefs(); i++) {
            Ref *r = db->ref_at(i);
            if (r->type == 's') return set_err("ERR_PINNED");
            if (r->type == 'b' && strcmp(r->name, db->get_active()) != 0) return set_err("ERR_PINNED");
        }
    }
    string<arena> out = "CDB2\n";
    long kept_rows = 0;
    long new_floor = db->get_floor();
    build_state_records(db, trim, keep, &out, &kept_rows, &new_floor);
    int in_place = (output == nullptr);
    const char *target = output ? output : db->get_path();
    if (output) {
        FILE *probe = fopen(output, "rb");
        if (probe) { fclose(probe); out.drop(); return set_err("ERR_ALREADY_EXISTS"); }
    }
    FILE *fp = fopen(target, "wb");
    if (!fp) { out.drop(); return set_err("ERR_IO"); }
    write_all(fp, out.c_str(), (size_t)out.length());
    fclose(fp);
    string<arena> r = "";
    sb_adds(&r, "{\"output\":");
    sb_json_quote_cstr(&r, target);
    sb_adds(&r, ",\"source_bytes\":");
    sb_addint(&r, g_file_bytes);
    sb_adds(&r, ",\"bytes\":");
    sb_addint(&r, (int)out.length());
    sb_adds(&r, ",\"latest_rev\":");
    sb_addint(&r, db->get_latest());
    sb_adds(&r, ",\"retained_from\":");
    sb_addint(&r, new_floor);
    sb_adds(&r, ",\"kept_rows\":");
    sb_addint(&r, kept_rows);
    sb_adds(&r, ",\"new_commit_ids\":true}\n");
    sb_out(&r);
    r.drop();
    out.drop();
    (void)in_place;
    return 0;
}

static int cmd_import(Db *db, int argc, char **argv) {
    if (argc != 5 || strcmp(argv[3], "--id-field") != 0 || argv[4][0] == 0) return set_err("ERR_INVALID_ARG");
    const char *path = argv[2];
    const char *field = argv[4];
    FILE *fp = fopen(path, "rb");
    if (!fp) return set_err("ERR_IO");
    string<arena> imp = "";
    int len = read_stream(fp, (long)512 * 1024 * 1024, &imp);
    fclose(fp);
    if (len < 0) { imp.drop(); return set_err("ERR_IO"); }
    const char *impbuf = imp.c_str();
    const char *branch = db->get_write_branch();
    Commit *head = db->branch_head(branch);
    long before = db->get_latest();
    vector<Pend*, arena> pends;
    long pending_bytes = 0;
    long line_no = 0;
    int pos = 0;
    int rc = 0;
    while (pos < len) {
        int e = pos;
        while (e < len && impbuf[e] != '\n') e++;
        int ll = e - pos;
        if (ll > 0 && impbuf[pos + ll - 1] == '\r') ll--;
        const char *lnptr = &impbuf[pos];
        pos = e + 1;
        line_no++;
        int blank = 1;
        for (int k = 0; k < ll; k++) if (lnptr[k] != ' ' && lnptr[k] != '\t' && lnptr[k] != '\r') { blank = 0; break; }
        if (blank) continue;
        int v = js_validate(lnptr, ll);
        if (v) { set_err_details(json_err_code(v), ""); rc = -1; break; }
        vector<JField, arena> fs;
        json_split_object(lnptr, ll, &fs);
        JField ff = JField();
        int has_ff = 0;
        for (int i = 0; i < (int)fs.length(); i++) {
            JField f = fs.at((size_t)i);
            if (strcmp(f.name, field) == 0) { ff = JField(f.name, f.raw, f.raw_len); has_ff = 1; break; }
        }
        if (!has_ff || ff.raw_len < 2 || ff.raw[0] != '"') {
            fs.drop();
            set_err("ERR_INVALID_ID");
            rc = -1;
            break;
        }
        int idlen = 0;
        char *id = js_decode_token(ff.raw, ff.raw_len, &idlen);
        fs.drop();
        if (!id) { set_err("ERR_INVALID_ID"); rc = -1; break; }
        int id_ok = check_id(id) == 0;
        if (!id_ok) { free(id); rc = -1; break; }
        char sha[SHA_LEN + 1];
        db->blob_intern('j', lnptr, ll, sha);
        db->log_blob(sha, 'j', lnptr, ll);
        pends.push(db->pend_new(id, 'j', sha));
        pending_bytes += ll;
        free(id);
        if (pends.length() >= 16384 || pending_bytes >= 8 * 1024 * 1024) {
            Commit *nc = nullptr;
            publish(db, branch, "import", db->branch_head_gen(branch), 0, &pends, &nc);
            pends.clear();
            pending_bytes = 0;
        }
    }
    if ((rc == 0 || exit_for_code(g_code ? g_code : "ERR_INTERNAL") == 2) && pends.length() > 0) {
        Commit *nc = nullptr;
        publish(db, branch, "import", db->branch_head_gen(branch), 0, &pends, &nc);
    }
    long imported = db->get_latest() - before;
    long ln = line_no;
    pends.drop();
    imp.drop();
    if (rc != 0) {
        char det[128];
        snprintf(det, sizeof(det), ",\"line\":%ld,\"imported\":%ld", ln, imported);
        const char *code = g_code ? g_code : "ERR_INVALID_JSON";
        return set_err_details(code, det);
    }
    string<arena> out = "";
    sb_adds(&out, "{\"imported\":");
    sb_addint(&out, imported);
    sb_adds(&out, ",\"latest_rev\":");
    sb_addint(&out, db->get_latest());
    sb_adds(&out, "}\n");
    sb_out(&out);
    out.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* usage + dispatch                                                    */
/* ------------------------------------------------------------------ */

static void usage(void) {
    printf(
        "cplusdb 0.6.0-compatible * local revisioned record database (C+)\n"
        "Usage: cplusdb COMMAND DB [arguments]\n"
        "\n"
        "  init [--format v2]\n"
        "  put ID (VALUE | --stdin | --file PATH) [--type json|text|bytes]\n"
        "  get ID [--rev N] [--raw] [--snapshot NAME | --branch NAME | --commit N]\n"
        "  get-many (--branches NAME[,NAME...] | --branches-prefix PREFIX) --keys KEY[,KEY...] [--limit N]\n"
        "  delete ID | history ID | restore ID --rev N\n"
        "  import JSONL --id-field FIELD\n"
        "  export --format jsonl [--all-revisions] [--prefix KEY]\n"
        "  scan [--keys] [--prefix KEY] [--snapshot NAME | --branch NAME]\n"
        "  batch [--atomic]             JSONL operations on stdin\n"
        "  snapshot create NAME | snapshot list | snapshot drop NAME\n"
        "  branch create NAME [--from BRANCH | --snapshot NAME] | branch list | branch drop NAME\n"
        "  use BRANCH | status | log [--branch NAME | --snapshot NAME] [--limit N]\n"
        "  diff [FROM] TO [--values] [--prefix KEY]    BRANCH, snapshot:NAME, commit:N or @\n"
        "  merge SOURCE [--dry-run] [--json-fields] [--ours | --theirs] [--resolve ID ours|theirs] [--base N] [--if-source N]\n"
        "  compact --output NEW_DB [--keep-last N]\n"
        "  search --text QUERY [--limit N] [--prefix KEY] [--branch NAME | --snapshot NAME | --at REV]\n"
        "  verify\n"
        "\n"
        "Write to a named branch with --branch NAME. Add --if-head N to require a\n"
        "specific commit before a write. Vectors, edges, graph queries and the\n"
        "format-2 page engine are not part of this C+ port.\n");
}

static int is_write_command(const char *op) {
    return strcmp(op, "put") == 0 || strcmp(op, "delete") == 0 || strcmp(op, "restore") == 0 ||
           strcmp(op, "merge") == 0 || strcmp(op, "batch") == 0 || strcmp(op, "import") == 0;
}

static int execute(Db *db, int argc, char **argv) {
    if (argc < 2) return set_err("ERR_INVALID_ARG");
    const char *op = argv[0];
    int first = argc;
    if (strcmp(op, "put") == 0 || strcmp(op, "delete") == 0 || strcmp(op, "merge") == 0) first = 3;
    else if (strcmp(op, "restore") == 0 || strcmp(op, "import") == 0) first = 5;
    else if (strcmp(op, "batch") == 0) first = 2;

    vector<char*, arena> kept;
    const char *named_branch = nullptr;
    int have_if = 0;
    long if_head = 0;
    if (is_write_command(op)) {
        for (int i = 0; i < argc; i++) {
            if (i >= first && i + 1 < argc && strcmp(argv[i], "--branch") == 0 && !named_branch) {
                if (!valid_name(argv[i + 1])) { kept.drop(); return set_err("ERR_INVALID_ARG"); }
                if (db->branch_head_gen(argv[i + 1]) < 0) { kept.drop(); return set_err("ERR_NOT_FOUND"); }
                named_branch = argv[i + 1];
                i++;
                continue;
            }
            if (i >= first && i + 1 < argc && strcmp(argv[i], "--if-head") == 0 && !have_if) {
                if (!parse_u64_strict(argv[i + 1], &if_head, 1)) { kept.drop(); return set_err("ERR_INVALID_ARG"); }
                have_if = 1;
                i++;
                continue;
            }
            kept.push(argv[i]);
        }
    } else {
        for (int i = 0; i < argc; i++) kept.push(argv[i]);
    }
    if (named_branch) db->set_write_branch(named_branch);
    else db->set_write_branch(db->get_active());
    if (have_if) {
        long actual = db->branch_head_gen(db->get_write_branch());
        if (actual < 0) actual = 0;
        if (actual != if_head) {
            char det[128];
            snprintf(det, sizeof(det), ",\"actual\":%ld", actual);
            kept.drop();
            return set_err_details("ERR_HEAD_CHANGED", det);
        }
    }
    int n2 = (int)kept.length();
    char *a2[256];
    for (int i = 0; i < n2 && i < 256; i++) a2[i] = kept.at((size_t)i);
    int rc = 0;
    if (strcmp(op, "status") == 0) {
        if (n2 != 2) rc = set_err("ERR_INVALID_ARG");
        else rc = cmd_status(db);
    } else if (strcmp(op, "verify") == 0) {
        rc = cmd_verify(db, n2, a2);
    } else if (strcmp(op, "put") == 0) {
        rc = cmd_put(db, n2, a2, 2);
    } else if (strcmp(op, "get") == 0) {
        rc = cmd_get(db, n2, a2);
    } else if (strcmp(op, "delete") == 0) {
        rc = cmd_delete(db, n2, a2);
    } else if (strcmp(op, "restore") == 0) {
        rc = cmd_restore(db, n2, a2);
    } else if (strcmp(op, "history") == 0) {
        rc = cmd_history(db, n2, a2);
    } else if (strcmp(op, "scan") == 0) {
        rc = cmd_scan_export(db, n2, a2, 0);
    } else if (strcmp(op, "export") == 0) {
        rc = cmd_scan_export(db, n2, a2, 1);
    } else if (strcmp(op, "log") == 0) {
        rc = cmd_log(db, n2, a2);
    } else if (strcmp(op, "diff") == 0) {
        rc = cmd_diff(db, n2, a2);
    } else if (strcmp(op, "merge") == 0) {
        rc = cmd_merge(db, n2, a2);
    } else if (strcmp(op, "get-many") == 0) {
        rc = cmd_get_many(db, n2, a2);
    } else if (strcmp(op, "search") == 0) {
        rc = cmd_search(db, n2, a2);
    } else if (strcmp(op, "batch") == 0) {
        rc = cmd_batch(db, n2, a2);
    } else if (strcmp(op, "compact") == 0) {
        rc = cmd_compact(db, n2, a2);
    } else if (strcmp(op, "import") == 0) {
        rc = cmd_import(db, n2, a2);
    } else if (strcmp(op, "branch") == 0 || strcmp(op, "snapshot") == 0 || strcmp(op, "use") == 0) {
        rc = cmd_branch_snapshot_use(db, n2, a2);
    } else {
        rc = set_err("ERR_INVALID_ARG");
    }
    kept.drop();
    return rc;
}

int main(int argc, char **argv) {
    int nargs = argc;
    if (argc >= 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0)) {
        usage();
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "--version") == 0) {
        printf("cplusdb 0.6.0-cli\n");
        return 0;
    }
    int off = 1;
    if (argc >= 3 && strcmp(argv[1], "--durability") == 0) {
        if (strcmp(argv[2], "durable") != 0 && strcmp(argv[2], "buffered") != 0) {
            print_diagnostic(0, 0, 0);
            set_err("ERR_INVALID_ARG");
            print_diagnostic(0, 0, 0);
            return 2;
        }
        off = 3;
    }
    if (argc - off < 2) {
        usage();
        fprintf(stderr, "{\"error\":{\"code\":\"ERR_INVALID_ARG\",\"message\":\"%s\"}}\n",
                message_for_code("ERR_INVALID_ARG"));
        return 2;
    }
    const char *op = argv[off];
    const char *path = argv[off + 1];
    if (path[0] == 0) {
        set_err("ERR_INVALID_ARG");
        print_diagnostic(0, 0, 0);
        return 2;
    }
    Db db = Db();
    if (!db.is_ready()) {
        fprintf(stderr, "cplusdb: cannot allocate the database arena\n");
        return 1;
    }
    db.set_path(path);
    db.set_active("main");
    if (strcmp(op, "init") == 0) {
        if (argc - off == 2) {
            /* ok */
        } else if (argc - off == 4 && strcmp(argv[off + 2], "--format") == 0 && strcmp(argv[off + 3], "v2") == 0) {
            /* ok */
        } else if (argc - off == 3 && strcmp(argv[off + 2], "--memory") == 0) {
            set_err("ERR_MEMORY_DISABLED");
            print_diagnostic(0, 0, 0);
            return 2;
        } else {
            set_err("ERR_INVALID_ARG");
            print_diagnostic(0, 0, 0);
            return 2;
        }
        int rc = cmd_init(&db);
        if (rc != 0) {
            print_diagnostic(0, 0, 0);
            return exit_for_code(g_code ? g_code : "ERR_INTERNAL");
        }
        db.drop();
        return 0;
    }
    int lr = load_db(&db, path);
    if (lr == 0) {
        set_err("ERR_IO");
        print_diagnostic(0, 0, 0);
        db.drop();
        return 1;
    }
    if (lr < 0) {
        print_diagnostic(0, 0, 0);
        db.drop();
        return exit_for_code(g_code ? g_code : "ERR_CORRUPT");
    }
    nargs = argc - off;
    char **a = (char **)malloc(sizeof(char *) * (size_t)nargs);
    for (int i = 0; i < nargs; i++) a[i] = argv[off + i];
    int rc = execute(&db, nargs, a);
    if (rc != 0) {
        if (!g_code) g_code = "ERR_INTERNAL";
        print_diagnostic(g_err_line > 0, g_err_line, 0);
        rc = exit_for_code(g_code);
    } else rc = 0;
    free(a);
    db.drop();
    return rc;
}
