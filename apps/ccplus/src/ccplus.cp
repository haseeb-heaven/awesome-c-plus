/* ccplus — a C11/C17 compiler frontend written in Modern C+.
 *
 * Pipeline: preprocess -> lex -> parse -> semantic analysis / type check ->
 * diagnostics and structured output (AST dump, typed JSON, normalized C,
 * typed IR, symbol table, statistics).
 */
#include <cplus/cplus.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "stdlib/error.hp"

#define CC_VERSION "1.0.0"

static void *cc_alloc(size_t n) {
    void *p;
    p = stdlib_alloc(n == 0 ? 1 : n);
    return p;
}

static void *cc_realloc(void *p, size_t n) {
    void *q;
    q = stdlib_realloc(p, n == 0 ? 1 : n);
    return q;
}

static int cc_streq(const char *a, const char *b) {
    if (a == (const char *)0 || b == (const char *)0)
        return a == b;
    return strcmp(a, b) == 0;
}

static char *cc_strdup(const char *s) {
    size_t n;
    char *d;
    if (s == (const char *)0) {
        d = (char *)cc_alloc(1);
        d[0] = '\0';
        return d;
    }
    n = strlen(s);
    d = (char *)cc_alloc(n + 1);
    memcpy(d, s, n + 1);
    return d;
}

static char *cc_strndup(const char *s, size_t n) {
    char *d;
    d = (char *)cc_alloc(n + 1);
    if (n > 0)
        memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

#define CC_FMT_SLOTS 8
#define CC_FMT_SIZE 1024
static char g_fmt_ring[CC_FMT_SLOTS][CC_FMT_SIZE];
static int g_fmt_ring_pos = 0;

static char *cc_fmt(const char *fmt, ...) {
    char *dst;
    va_list ap;
    dst = g_fmt_ring[g_fmt_ring_pos];
    g_fmt_ring_pos = (g_fmt_ring_pos + 1) % CC_FMT_SLOTS;
    va_start(ap, fmt);
    vsnprintf(dst, CC_FMT_SIZE, fmt, ap);
    va_end(ap);
    return dst;
}

/* ------------------------------------------------------------------ */
/* Heap-backed growable collections                                    */
/* ------------------------------------------------------------------ */

class IntVec {
    int *items;
    int n;
    int cap;

    IntVec() {
        this->items = (int *)0;
        this->n = 0;
        this->cap = 0;
    }

    void drop(void) {
        if (this->items != (int *)0)
            stdlib_release((void *)this->items);
        this->items = (int *)0;
        this->n = 0;
        this->cap = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 8 : this->cap;
        while (next < want)
            next = next * 2;
        this->items = (int *)cc_realloc((void *)this->items, (size_t)next * sizeof(int));
        this->cap = next;
    }

    void push(int x) {
        this->reserve(this->n + 1);
        this->items[this->n] = x;
        this->n++;
    }

    int get(int i) {
        int r;
        r = 0;
        if (i >= 0 && i < this->n)
            r = this->items[i];
        return r;
    }

    int at(int i) { return this->get(i); }

    void set(int i, int x) {
        while (this->n <= i)
            this->push(0);
        this->items[i] = x;
    }

    int len(void) { return this->n; }

    int count(void) { return this->n; }

    void pop(void) {
        if (this->n > 0)
            this->n--;
    }

    void clear(void) { this->n = 0; }
};

class LongVec {
    long long *items;
    int n;
    int cap;

    LongVec() {
        this->items = (long long *)0;
        this->n = 0;
        this->cap = 0;
    }

    void drop(void) {
        if (this->items != (long long *)0)
            stdlib_release((void *)this->items);
        this->items = (long long *)0;
        this->n = 0;
        this->cap = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 8 : this->cap;
        while (next < want)
            next = next * 2;
        this->items = (long long *)cc_realloc((void *)this->items, (size_t)next * sizeof(long long));
        this->cap = next;
    }

    void push(long long x) {
        this->reserve(this->n + 1);
        this->items[this->n] = x;
        this->n++;
    }

    long long get(int i) {
        if (i < 0 || i >= this->n)
            return 0;
        return this->items[i];
    }

    long long at(int i) { return this->get(i); }

    void set(int i, long long x) {
        while (this->n <= i)
            this->push(0);
        this->items[i] = x;
    }

    int len(void) { return this->n; }

    int count(void) { return this->n; }

    void pop(void) {
        if (this->n > 0)
            this->n--;
    }

    void clear(void) { this->n = 0; }
};

/* ------------------------------------------------------------------ */
/* Growable byte buffer                                               */
/* ------------------------------------------------------------------ */

class StrBuf {
    char *data;
    int len;
    int cap;

    void init(void) {
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    int reserve(int want) {
        int next;
        char *grown;
        if (want <= this->cap)
            return 0;
        next = this->cap == 0 ? 64 : this->cap;
        while (next < want)
            next = next * 2;
        grown = (char *)cc_realloc(this->data, (size_t)next);
        if (grown == (char *)0)
            return -1;
        this->data = grown;
        this->cap = next;
        return 0;
    }

    void push(char c) {
        if (this->reserve(this->len + 2) != 0)
            return;
        this->data[this->len] = c;
        this->len++;
        this->data[this->len] = '\0';
    }

    void append_n(const char *s, int n) {
        int i;
        if (n <= 0)
            return;
        if (this->reserve(this->len + n + 1) != 0)
            return;
        for (i = 0; i < n; i++)
            this->data[this->len + i] = s[i];
        this->len += n;
        this->data[this->len] = '\0';
    }

    void append(const char *s) {
        if (s != (const char *)0)
            this->append_n(s, (int)strlen(s));
    }

    void clear(void) {
        this->len = 0;
        if (this->data != (char *)0)
            this->data[0] = '\0';
    }

    const char *cstr(void) {
        if (this->data == (char *)0)
            return "";
        return this->data;
    }

    int size(void) { return this->len; }

    void free_all(void) {
        if (this->data != (char *)0) {
            stdlib_release(this->data);
            this->data = (char *)0;
        }
        this->len = 0;
        this->cap = 0;
    }
};

/* ------------------------------------------------------------------ */
/* Token stream                                                       */
/* ------------------------------------------------------------------ */

#define TK_EOF 0
#define TK_IDENT 1
#define TK_NUM 2
#define TK_STR 3
#define TK_CHAR 4
#define TK_PUNCT 5
#define TK_NEWLINE 6
#define TK_OTHER 7

class Tok {
    int kind;
    char *text;
    const char *file;
    int line;
    int col;
    int bol;
    int hide;

    Tok() {
        this->kind = TK_EOF;
        this->text = (char *)0;
        this->file = "<builtin>";
        this->line = 0;
        this->col = 0;
        this->bol = 0;
        this->hide = -1;
    }
};

class TokVec {
    Tok *items;
    int n;
    int cap;

    TokVec() {
        this->items = (Tok *)0;
        this->n = 0;
        this->cap = 0;
    }

    void init(void) {
        this->items = (Tok *)0;
        this->n = 0;
        this->cap = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 32 : this->cap;
        while (next < want)
            next = next * 2;
        this->items = (Tok *)cc_realloc((void *)this->items, (size_t)next * sizeof(Tok));
        this->cap = next;
    }

    void push(Tok t) {
        this->reserve(this->n + 1);
        this->items[this->n] = t;
        this->n++;
    }

    Tok elem(int i) {
        Tok empty = Tok();
        if (i < 0 || i >= this->n)
            return empty;
        return this->items[i];
    }

    Tok get(int i) { return this->elem(i); }

    Tok *item(int i) { return &this->items[i]; }

    void set(int i, Tok t) {
        if (i >= 0 && i < this->n)
            this->items[i] = t;
    }

    int len(void) { return this->n; }

    void pop(void) {
        if (this->n > 0)
            this->n--;
    }

    void clear(void) { this->n = 0; }
};

static void tok_free(Tok *t) {
    if (t->text != (char *)0) {
        stdlib_release(t->text);
        t->text = (char *)0;
    }
}

static Tok tok_make(int kind, const char *text, const char *file, int line, int col, int bol) {
    Tok t = Tok();
    t.kind = kind;
    t.text = cc_strdup(text);
    t.file = file;
    t.line = line;
    t.col = col;
    t.bol = bol;
    t.hide = -1;
    return t;
}

/* ------------------------------------------------------------------ */
/* Source files (for diagnostics)                                     */
/* ------------------------------------------------------------------ */

class SourceRec {
    const char *path;
    char *text;
    int len;
    int nlines;

    SourceRec() {
        this->path = "";
        this->text = (char *)0;
        this->len = 0;
        this->nlines = 1;
    }
};

#define CC_MAX_SOURCES 512

class SourceTable {
    SourceRec *items;
    int n;
    int cap;

    SourceTable() {
        this->items = (SourceRec *)0;
        this->n = 0;
        this->cap = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 16 : this->cap;
        while (next < want)
            next = next * 2;
        this->items = (SourceRec *)cc_realloc((void *)this->items, (size_t)next * sizeof(SourceRec));
        this->cap = next;
    }

    int count(void) { return this->n; }

    void reset(void) { this->n = 0; }

    int register_source(const char *path, char *text, int len) {
        int i;
        SourceRec s = SourceRec();
        for (i = 0; i < this->n; i++) {
            if (cc_streq(this->items[i].path, path))
                return i;
        }
        if (this->n >= CC_MAX_SOURCES)
            return 0;
        s.path = cc_strdup(path);
        s.text = text;
        s.len = len;
        s.nlines = 1;
        for (i = 0; i < len; i++) {
            if (text[i] == '\n')
                s.nlines++;
        }
        this->reserve(this->n + 1);
        this->items[this->n] = s;
        this->n++;
        return this->n - 1;
    }

    /* Returns the 1-based source line and its length (without newline). */
    const char *CPLUS_NULLABLE line(const char *path, int line, int *out_len) {
        int i, cur;
        int found = -1;
        const char *p;
        int start, end;
        int slen;
        for (i = 0; i < this->n; i++) {
            if (cc_streq(this->items[i].path, path)) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            if (out_len != (int *)0)
                *out_len = 0;
            return (const char *)0;
        }
        p = this->items[found].text;
        slen = this->items[found].len;
        cur = 1;
        start = 0;
        i = 0;
        while (i < slen && cur < line) {
            if (p[i] == '\n') {
                cur++;
                start = i + 1;
            }
            i++;
        }
        if (cur != line) {
            if (out_len != (int *)0)
                *out_len = 0;
            return (const char *)0;
        }
        end = start;
        while (end < slen && p[end] != '\n' && p[end] != '\r')
            end++;
        if (out_len != (int *)0)
            *out_len = end - start;
        return p + start;
    }
};

SourceTable g_sources;

/* ------------------------------------------------------------------ */
/* Diagnostics                                                        */
/* ------------------------------------------------------------------ */

#define CC_DIAG_ERROR 0
#define CC_DIAG_WARN 1
#define CC_DIAG_NOTE 2

class DiagEntry {
    int kind;
    const char *file;
    int line;
    int col;
    char *msg;

    DiagEntry() {
        this->kind = 0;
        this->file = "";
        this->line = 0;
        this->col = 0;
        this->msg = (char *)0;
    }
};

#define CC_MAX_DIAGS 1024

class DiagTable {
    DiagEntry *items;
    int n;
    int cap;

    int error_count;
    int warn_count;
    int max_errors;
    int werror;
    int warnings_on;
    int suppressed;

    DiagTable() {
        this->items = (DiagEntry *)0;
        this->n = 0;
        this->cap = 0;
        this->error_count = 0;
        this->warn_count = 0;
        this->max_errors = 20;
        this->werror = 0;
        this->warnings_on = 1;
        this->suppressed = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 32 : this->cap;
        while (next < want)
            next = next * 2;
        this->items = (DiagEntry *)cc_realloc((void *)this->items, (size_t)next * sizeof(DiagEntry));
        this->cap = next;
    }

    int count(void) { return this->n; }
    void set_max_errors(int v) { this->max_errors = v; }
    void set_werror(int v) { this->werror = v; }
    void set_warnings_on(int v) { this->warnings_on = v; }
    int error_total(void) { return this->error_count; }
    int warn_total(void) { return this->warn_count; }
    int suppressed_count(void) { return this->suppressed; }

    void reset(void) {
        this->n = 0;
        this->error_count = 0;
        this->warn_count = 0;
        this->suppressed = 0;
    }

    void record(int kind, const char *file, int line, int col, const char *msg) {
        DiagEntry d = DiagEntry();
        if (this->n >= CC_MAX_DIAGS) {
            this->suppressed++;
            return;
        }
        d.kind = kind;
        d.file = file == (const char *)0 ? "<unknown>" : file;
        d.line = line;
        d.col = col;
        d.msg = cc_strdup(msg);
        this->reserve(this->n + 1);
        this->items[this->n] = d;
        this->n++;
    }

    void error(const char *file, int line, int col, const char *msg) {
        if (this->error_count >= this->max_errors) {
            this->suppressed++;
            return;
        }
        this->error_count++;
        this->record(CC_DIAG_ERROR, file, line, col, msg);
    }

    void warn(const char *file, int line, int col, const char *msg) {
        if (!this->warnings_on)
            return;
        if (this->werror) {
            this->error(file, line, col, msg);
            return;
        }
        this->warn_count++;
        this->record(CC_DIAG_WARN, file, line, col, msg);
    }

    void note(const char *file, int line, int col, const char *msg) {
        this->record(CC_DIAG_NOTE, file, line, col, msg);
    }

    int limit_hit(void) { return this->error_count >= this->max_errors; }

    DiagEntry *at(int i) { return &this->items[i]; }

    int kind_of(int i) { return this->items[i].kind; }
    const char *file_of(int i) { return this->items[i].file; }
    int line_of(int i) { return this->items[i].line; }
    int col_of(int i) { return this->items[i].col; }
    const char *msg_of(int i) { return this->items[i].msg; }

    const char *kind_name(int kind) {
        if (kind == CC_DIAG_ERROR)
            return "error";
        if (kind == CC_DIAG_WARN)
            return "warning";
        return "note";
    }

    void print_entry(FILE *out, int idx, int with_color) {
        const char *src_line;
        const char *file = this->items[idx].file;
        const char *msg = this->items[idx].msg;
        int kind = this->items[idx].kind;
        int line = this->items[idx].line;
        int col = this->items[idx].col;
        int src_len = 0, i, pad;
        src_line = g_sources.line(file, line, &src_len);
        if (with_color) {
            if (kind == CC_DIAG_ERROR)
                fprintf(out, "%s:%d:%d: \033[1;31merror:\033[0m %s\n", file, line, col, msg);
            else if (kind == CC_DIAG_WARN)
                fprintf(out, "%s:%d:%d: \033[1;33mwarning:\033[0m %s\n", file, line, col, msg);
            else
                fprintf(out, "%s:%d:%d: \033[1;36mnote:\033[0m %s\n", file, line, col, msg);
        } else {
            fprintf(out, "%s:%d:%d: %s: %s\n", file, line, col, this->kind_name(kind), msg);
        }
        if (src_line == (const char *)0)
            return;
        fprintf(out, "    %.*s\n", src_len, src_line);
        fprintf(out, "    ");
        pad = col - 1;
        if (pad < 0)
            pad = 0;
        for (i = 0; i < pad && i < src_len; i++)
            fputc(' ', out);
        if (with_color && kind == CC_DIAG_ERROR)
            fprintf(out, "\033[1;31m^\033[0m\n");
        else if (with_color && kind == CC_DIAG_WARN)
            fprintf(out, "\033[1;33m^\033[0m\n");
        else
            fprintf(out, "^\n");
    }

    void print_all(FILE *out, int with_color) {
        int i;
        for (i = 0; i < this->n; i++)
            this->print_entry(out, i, with_color);
        if (this->suppressed > 0)
            fprintf(out, "%s: note: %d further diagnostic(s) suppressed\n", this->items[0].file, this->suppressed);
    }

    void print_jsonl(FILE *out) {
        int i;
        for (i = 0; i < this->n; i++) {
            DiagEntry d = this->items[i];
            fprintf(out, "{\"severity\":\"%s\",\"file\":\"%s\",\"line\":%d,\"col\":%d,\"message\":\"%s\"}\n",
                    this->kind_name(d.kind), d.file, d.line, d.col, d.msg);
        }
    }

    void summary(FILE *out) {
        if (this->n == 0 && this->suppressed == 0)
            return;
        fprintf(out, "%d diagnostics (%d errors, %d warnings)\n", this->n + this->suppressed, this->error_count,
                this->warn_count);
    }
};

DiagTable g_diags;

static void diag_error(const char *file, int line, int col, const char *msg) {
    g_diags.error(file, line, col, msg);
}

static void diag_warn(const char *file, int line, int col, const char *msg) {
    g_diags.warn(file, line, col, msg);
}

static void diag_note(const char *file, int line, int col, const char *msg) {
    g_diags.note(file, line, col, msg);
}

static int diag_limit_hit(void) { return g_diags.limit_hit(); }

/* ------------------------------------------------------------------ */
/* Type system                                                         */
/* ------------------------------------------------------------------ */

#define TY_NONE 0
#define TY_VOID 1
#define TY_BOOL 2
#define TY_CHAR 3
#define TY_SCHAR 4
#define TY_UCHAR 5
#define TY_SHORT 6
#define TY_USHORT 7
#define TY_INT 8
#define TY_UINT 9
#define TY_LONG 10
#define TY_ULONG 11
#define TY_LLONG 12
#define TY_ULLONG 13
#define TY_FLOAT 14
#define TY_DOUBLE 15
#define TY_LDOUBLE 16
#define TY_PTR 17
#define TY_ARRAY 18
#define TY_FUNC 19
#define TY_STRUCT 20
#define TY_UNION 21
#define TY_ENUM 22

#define REC_STRUCT 0
#define REC_UNION 1
#define REC_ENUM 2

class CType {
    int kind;
    int base;       /* pointee / element / return type / enum underlying */
    int array_len;  /* element count, -1 = incomplete */
    int is_const;
    int is_volatile;
    int is_restrict;
    int record;     /* record id for struct/union/enum */
    int nparams;    /* function parameter count */
    int *params;    /* function parameter type ids */
    int variadic;
    int has_proto;  /* 1 if the parameter list was a prototype (not just ()) */
    int array_vla;

    CType() {
        this->kind = TY_NONE;
        this->base = 0;
        this->array_len = -2;
        this->is_const = 0;
        this->is_volatile = 0;
        this->is_restrict = 0;
        this->record = -1;
        this->nparams = 0;
        this->params = (int *)0;
        this->variadic = 0;
        this->has_proto = 1;
        this->array_vla = 0;
    }
};

class Field {
    char *name;
    int type_id;
    int bitwidth; /* -1 when not a bitfield */
    int node;

    Field() {
        this->name = (char *)0;
        this->type_id = 0;
        this->bitwidth = -1;
        this->node = -1;
    }
};

class Record {
    char *tag;
    int kind; /* REC_STRUCT / REC_UNION / REC_ENUM */
    Field *fields;
    int nfields;
    int capfields;
    int complete;
    int size;
    int align;
    int node;
    long long *enum_values;
    int nenum;
    int capenum;

    Record() {
        this->tag = (char *)0;
        this->kind = REC_STRUCT;
        this->fields = (Field *)0;
        this->nfields = 0;
        this->capfields = 0;
        this->complete = 0;
        this->size = 0;
        this->align = 1;
        this->node = -1;
        this->enum_values = (long long *)0;
        this->nenum = 0;
        this->capenum = 0;
    }

    void add_field(const char *CPLUS_NULLABLE name, int type_id, int bitwidth, int node) {
        Field *f;
        if (this->nfields >= this->capfields) {
            int next = this->capfields == 0 ? 8 : this->capfields * 2;
            Field *grown = (Field *)cc_alloc((size_t)next * sizeof(Field));
            int i;
            for (i = 0; i < this->nfields; i++)
                grown[i] = this->fields[i];
            this->fields = grown;
            this->capfields = next;
        }
        f = &this->fields[this->nfields];
        f->name = name == (const char *)0 ? (char *)0 : cc_strdup(name);
        f->type_id = type_id;
        f->bitwidth = bitwidth;
        f->node = node;
        this->nfields++;
    }
};

class RecordTable {
    Record **items;
    int n;
    int cap;

    RecordTable() {
        this->items = (Record **)0;
        this->n = 0;
        this->cap = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 32 : this->cap * 2;
        this->items = (Record **)cc_realloc((void *)this->items, (size_t)next * sizeof(Record *));
        this->cap = next;
    }

    int count(void) { return this->n; }

    void reset(void) { this->n = 0; }

    Record *at(int i) { return this->items[i]; }

    int new_record(int kind, const char *tag, int node) {
        Record *r;
        this->reserve(this->n + 1);
        r = (Record *)cc_alloc(sizeof(Record));
        r->tag = tag == (const char *)0 ? (char *)0 : cc_strdup(tag);
        r->kind = kind;
        r->fields = (Field *)0;
        r->nfields = 0;
        r->capfields = 0;
        r->complete = 0;
        r->size = 0;
        r->align = 1;
        r->node = node;
        r->enum_values = (long long *)0;
        r->nenum = 0;
        r->capenum = 0;
        this->items[this->n] = r;
        this->n++;
        return this->n - 1;
    }

    Record *CPLUS_NULLABLE get(int id) {
        if (id < 0 || id >= this->n)
            return (Record *)0;
        return this->items[id];
    }

    void add_field(int rid, const char *CPLUS_NULLABLE name, int type_id, int bitwidth, int node) {
        Record *r = this->get(rid);
        if (r == (Record *)0)
            return;
        r->add_field(name, type_id, bitwidth, node);
    }
};

RecordTable g_recs;

class TypeTable {
    CType **items;
    int n;
    int cap;

    TypeTable() {
        this->items = (CType **)0;
        this->n = 0;
        this->cap = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 128 : this->cap * 2;
        this->items = (CType **)cc_realloc((void *)this->items, (size_t)next * sizeof(CType *));
        this->cap = next;
    }

    int count(void) { return this->n; }

    int alloc(int kind, int base) {
        CType *t;
        this->reserve(this->n + 1);
        t = (CType *)cc_alloc(sizeof(CType));
        t->kind = kind;
        t->base = base;
        t->array_len = -2;
        t->is_const = 0;
        t->is_volatile = 0;
        t->is_restrict = 0;
        t->record = -1;
        t->nparams = 0;
        t->params = (int *)0;
        t->variadic = 0;
        t->has_proto = 1;
        t->array_vla = 0;
        this->items[this->n] = t;
        this->n++;
        return this->n - 1;
    }

    CType *CPLUS_NULLABLE get(int id) {
        if (id <= 0 || id >= this->n)
            return (CType *)0;
        return this->items[id];
    }

    int new_ty(int kind) { return this->alloc(kind, 0); }

    void init(void) {
        int i;
        if (this->n > 0)
            return;
        for (i = 0; i <= TY_LDOUBLE; i++)
            this->alloc(i, 0);
    }

    void reset(void) {
        this->n = 0;
        this->init();
    }

    int ptr(int base) { return this->alloc(TY_PTR, base); }

    int array(int base, int len) {
        int id = this->alloc(TY_ARRAY, base);
        this->get(id)->array_len = len;
        return id;
    }

    int func(int ret, int *params, int nparams, int variadic, int has_proto) {
        int id = this->alloc(TY_FUNC, ret);
        CType *t = this->get(id);
        t->nparams = nparams;
        t->variadic = variadic;
        t->has_proto = has_proto;
        t->params = (int *)0;
        if (nparams > 0) {
            int i;
            t->params = (int *)cc_alloc((size_t)nparams * sizeof(int));
            for (i = 0; i < nparams; i++)
                t->params[i] = params[i];
        }
        return id;
    }

    int with_const(int id, int is_const) {
        CType *src = this->get(id);
        int nid;
        CType *dst;
        if (src == (CType *)0)
            return id;
        if (src->is_const == is_const)
            return id;
        nid = this->alloc(src->kind, src->base);
        dst = this->get(nid);
        *dst = *src;
        dst->is_const = is_const;
        return nid;
    }

    int with_qual(int id, int is_const, int is_volatile, int is_restrict) {
        CType *src = this->get(id);
        int nid;
        CType *dst;
        if (src == (CType *)0)
            return id;
        if (src->is_const == is_const && src->is_volatile == is_volatile && src->is_restrict == is_restrict)
            return id;
        nid = this->alloc(src->kind, src->base);
        dst = this->get(nid);
        *dst = *src;
        dst->is_const = is_const;
        dst->is_volatile = is_volatile;
        dst->is_restrict = is_restrict;
        return nid;
    }

    int struct_type(int rid) {
        int id = this->alloc(TY_STRUCT, 0);
        this->get(id)->record = rid;
        return id;
    }

    int union_type(int rid) {
        int id = this->alloc(TY_UNION, 0);
        this->get(id)->record = rid;
        return id;
    }

    int enum_type(int rid) {
        int id = this->alloc(TY_ENUM, 0);
        this->get(id)->record = rid;
        this->get(id)->base = TY_INT;
        return id;
    }

    int is_integer(int id) {
        CType *t = this->get(id);
        if (t == (CType *)0)
            return 0;
        if (t->kind >= TY_BOOL && t->kind <= TY_ULLONG)
            return 1;
        if (t->kind == TY_ENUM)
            return 1;
        return 0;
    }

    int is_float(int id) {
        CType *t = this->get(id);
        if (t == (CType *)0)
            return 0;
        return t->kind == TY_FLOAT || t->kind == TY_DOUBLE || t->kind == TY_LDOUBLE;
    }

    int is_arith(int id) { return this->is_integer(id) || this->is_float(id); }

    int is_ptr(int id) {
        CType *t = this->get(id);
        return t != (CType *)0 && t->kind == TY_PTR;
    }

    int is_array(int id) {
        CType *t = this->get(id);
        return t != (CType *)0 && t->kind == TY_ARRAY;
    }

    int is_func(int id) {
        CType *t = this->get(id);
        return t != (CType *)0 && t->kind == TY_FUNC;
    }

    int is_void(int id) {
        CType *t = this->get(id);
        return t != (CType *)0 && t->kind == TY_VOID;
    }

    int is_record(int id) {
        CType *t = this->get(id);
        return t != (CType *)0 && (t->kind == TY_STRUCT || t->kind == TY_UNION);
    }

    int is_unsigned(int id) {
        CType *t = this->get(id);
        if (t == (CType *)0)
            return 0;
        if (t->kind == TY_BOOL || t->kind == TY_UCHAR || t->kind == TY_USHORT || t->kind == TY_UINT ||
            t->kind == TY_ULONG || t->kind == TY_ULLONG || t->kind == TY_ENUM)
            return 1;
        return 0;
    }

    int is_scalar(int id) {
        CType *t = this->get(id);
        if (this->is_arith(id))
            return 1;
        if (t != (CType *)0 && (t->kind == TY_PTR || t->kind == TY_ARRAY))
            return 1;
        return 0;
    }

    int base_of(int id) {
        CType *t = this->get(id);
        if (t == (CType *)0)
            return 0;
        if (t->kind == TY_ENUM)
            return t->base > 0 ? t->base : TY_INT;
        return t->base;
    }

    int decay(int id) {
        CType *t = this->get(id);
        if (t == (CType *)0)
            return id;
        if (t->kind == TY_ARRAY)
            return this->ptr(t->base);
        if (t->kind == TY_FUNC)
            return this->ptr(id);
        return id;
    }

    int int_rank(int id) {
        CType *t = this->get(id);
        if (t == (CType *)0)
            return 0;
        if (t->kind == TY_BOOL)
            return 1;
        if (t->kind == TY_CHAR || t->kind == TY_SCHAR || t->kind == TY_UCHAR)
            return 2;
        if (t->kind == TY_SHORT || t->kind == TY_USHORT)
            return 3;
        if (t->kind == TY_INT || t->kind == TY_UINT || t->kind == TY_ENUM)
            return 4;
        if (t->kind == TY_LONG || t->kind == TY_ULONG)
            return 5;
        if (t->kind == TY_LLONG || t->kind == TY_ULLONG)
            return 6;
        return 0;
    }

    int size(int id) {
        CType *t = this->get(id);
        Record *r;
        if (t == (CType *)0)
            return 0;
        switch (t->kind) {
        case TY_VOID:
            return 0;
        case TY_BOOL:
        case TY_CHAR:
        case TY_SCHAR:
        case TY_UCHAR:
            return 1;
        case TY_SHORT:
        case TY_USHORT:
            return 2;
        case TY_INT:
        case TY_UINT:
        case TY_FLOAT:
        case TY_ENUM:
            return 4;
        case TY_LONG:
        case TY_ULONG:
        case TY_LLONG:
        case TY_ULLONG:
        case TY_DOUBLE:
        case TY_PTR:
            return 8;
        case TY_LDOUBLE:
            return 16;
        case TY_ARRAY:
            if (t->array_len < 0)
                return 0;
            return this->size(t->base) * t->array_len;
        case TY_FUNC:
            return 0;
        case TY_STRUCT:
        case TY_UNION:
            r = g_recs.get(t->record);
            if (r == (Record *)0 || !r->complete)
                return 0;
            return r->size;
        }
        return 0;
    }

    int record_complete(int id) {
        CType *t = this->get(id);
        Record *r;
        if (t == (CType *)0)
            return 0;
        if (t->kind != TY_STRUCT && t->kind != TY_UNION && t->kind != TY_ENUM)
            return 1;
        r = g_recs.get(t->record);
        return r != (Record *)0 && r->complete;
    }

    int array_incomplete(int id) {
        CType *t = this->get(id);
        if (t == (CType *)0)
            return 0;
        if (t->kind != TY_ARRAY)
            return 0;
        if (t->array_len < 0)
            return 1;
        return this->array_incomplete(t->base);
    }

    int is_qual(int id) {
        CType *t = this->get(id);
        return t != (CType *)0 && (t->is_const || t->is_volatile || t->is_restrict);
    }

    int compat(int a, int b) {
        CType *ta;
        CType *tb;
        if (a == b)
            return 1;
        ta = this->get(a);
        tb = this->get(b);
        if (ta == (CType *)0 || tb == (CType *)0)
            return 0;
        if (ta->kind == TY_ENUM && tb->kind == TY_ENUM)
            return ta->record == tb->record;
        if (ta->kind == TY_ENUM)
            return tb->kind == TY_INT;
        if (tb->kind == TY_ENUM)
            return ta->kind == TY_INT;
        if (ta->kind != tb->kind)
            return 0;
        switch (ta->kind) {
        case TY_PTR:
            return this->compat(ta->base, tb->base);
        case TY_ARRAY:
            if (ta->array_len >= 0 && tb->array_len >= 0 && ta->array_len != tb->array_len)
                return 0;
            return this->compat(ta->base, tb->base);
        case TY_FUNC:
            return 1;
        case TY_STRUCT:
        case TY_UNION:
            return ta->record == tb->record;
        default:
            return 1;
        }
    }

    /* Type names */
    void name_qual(int id, StrBuf *sb) {
        CType *t = this->get(id);
        if (t == (CType *)0)
            return;
        if (t->is_const)
            sb->append("const ");
        if (t->is_volatile)
            sb->append("volatile ");
        if (t->is_restrict)
            sb->append("restrict ");
    }

    void print_base(int id, StrBuf *sb) {
        CType *t = this->get(id);
        Record *r;
        if (t == (CType *)0) {
            sb->append("<unknown>");
            return;
        }
        if (t->kind == TY_STRUCT || t->kind == TY_UNION) {
            r = g_recs.get(t->record);
            this->name_qual(id, sb);
            sb->append(t->kind == TY_STRUCT ? "struct " : "union ");
            if (r != (Record *)0 && r->tag != (char *)0)
                sb->append(r->tag);
            else
                sb->append("<anonymous>");
            return;
        }
        if (t->kind == TY_ENUM) {
            r = g_recs.get(t->record);
            sb->append("enum ");
            if (r != (Record *)0 && r->tag != (char *)0)
                sb->append(r->tag);
            else
                sb->append("<anonymous>");
            return;
        }
        this->name_qual(id, sb);
        if (t->kind >= 0 && t->kind <= TY_LDOUBLE)
            sb->append(this->prim_name(t->kind));
        else
            sb->append("<type>");
    }

    const char *prim_name(int kind) {
        if (kind == TY_VOID)
            return "void";
        if (kind == TY_BOOL)
            return "_Bool";
        if (kind == TY_CHAR)
            return "char";
        if (kind == TY_SCHAR)
            return "signed char";
        if (kind == TY_UCHAR)
            return "unsigned char";
        if (kind == TY_SHORT)
            return "short";
        if (kind == TY_USHORT)
            return "unsigned short";
        if (kind == TY_INT)
            return "int";
        if (kind == TY_UINT)
            return "unsigned int";
        if (kind == TY_LONG)
            return "long";
        if (kind == TY_ULONG)
            return "unsigned long";
        if (kind == TY_LLONG)
            return "long long";
        if (kind == TY_ULLONG)
            return "unsigned long long";
        if (kind == TY_FLOAT)
            return "float";
        if (kind == TY_DOUBLE)
            return "double";
        if (kind == TY_LDOUBLE)
            return "long double";
        return "<none>";
    }

    void name_into(int id, StrBuf *sb) {
        CType *t = this->get(id);
        if (t == (CType *)0) {
            sb->append("<unknown>");
            return;
        }
        if (t->kind == TY_PTR || t->kind == TY_ARRAY || t->kind == TY_FUNC) {
            this->name_decl(id, "", sb);
            return;
        }
        this->print_base(id, sb);
    }

    void name_decl(int id, const char *inner, StrBuf *sb) {
        CType *t = this->get(id);
        if (t == (CType *)0) {
            sb->append("<unknown>");
            return;
        }
        if (t->kind == TY_PTR) {
            StrBuf nb = StrBuf();
            CType *bt = this->get(t->base);
            int needs_group = bt != (CType *)0 && (bt->kind == TY_FUNC || bt->kind == TY_ARRAY);
            nb.init();
            if (needs_group) {
                nb.append("(");
                nb.append("*");
                if (t->is_const)
                    nb.append("const ");
                nb.append(inner == (const char *)0 ? "" : inner);
                nb.append(")");
            } else {
                nb.append("*");
                if (t->is_const)
                    nb.append("const ");
                if (inner != (const char *)0 && inner[0] != '\0')
                    nb.append(inner);
            }
            this->name_decl(t->base, nb.cstr(), sb);
            nb.free_all();
            return;
        }
        if (t->kind == TY_ARRAY) {
            StrBuf nb = StrBuf();
            nb.init();
            nb.append(inner == (const char *)0 ? "" : inner);
            if (t->array_len >= 0)
                nb.append(cc_fmt("[%d]", t->array_len));
            else
                nb.append("[]");
            this->name_decl(t->base, nb.cstr(), sb);
            nb.free_all();
            return;
        }
        if (t->kind == TY_FUNC) {
            StrBuf nb = StrBuf();
            int i;
            nb.init();
            nb.append(inner == (const char *)0 ? "" : inner);
            nb.append("(");
            if (t->nparams == 0 && !t->variadic)
                nb.append("void");
            for (i = 0; i < t->nparams; i++) {
                if (i > 0)
                    nb.append(", ");
                this->name_decl(t->params[i], "", &nb);
            }
            if (t->variadic) {
                if (t->nparams > 0)
                    nb.append(", ");
                nb.append("...");
            }
            nb.append(")");
            this->name_decl(t->base, nb.cstr(), sb);
            nb.free_all();
            return;
        }
        this->print_base(id, sb);
        if (inner != (const char *)0 && inner[0] != '\0') {
            sb->append(" ");
            sb->append(inner);
        }
    }

    const char *name(int id) {
        static char bufs[4][256];
        static int slot = 0;
        StrBuf sb = StrBuf();
        char *out;
        sb.init();
        this->name_decl(id, "", &sb);
        out = bufs[slot];
        slot = (slot + 1) % 4;
        snprintf(out, 256, "%s", sb.cstr());
        sb.free_all();
        return out;
    }
};



TypeTable g_types;

/* ------------------------------------------------------------------ */
/* AST                                                                 */
/* ------------------------------------------------------------------ */

#define ND_UNIT 1
#define ND_FUNC 2
#define ND_VAR 3
#define ND_PARAM 4
#define ND_TYPEDEF 5
#define ND_STRUCT 6
#define ND_ENUM 7
#define ND_ENUMERATOR 8
#define ND_FIELD 9
#define ND_STATIC_ASSERT 10

#define ND_COMPOUND 11
#define ND_EXPR_STMT 12
#define ND_IF 13
#define ND_WHILE 14
#define ND_DO 15
#define ND_FOR 16
#define ND_SWITCH 17
#define ND_CASE 18
#define ND_DEFAULT 19
#define ND_RETURN 20
#define ND_BREAK 21
#define ND_CONTINUE 22
#define ND_GOTO 23
#define ND_LABEL 24
#define ND_EMPTY 25

#define ND_IDENT 30
#define ND_INT 31
#define ND_FLOAT 32
#define ND_CHAR 33
#define ND_STRING 34
#define ND_BINARY 35
#define ND_UNARY 36
#define ND_ASSIGN 37
#define ND_COND 38
#define ND_CALL 39
#define ND_INDEX 40
#define ND_MEMBER 41
#define ND_CAST 42
#define ND_SIZEOF_TYPE 43
#define ND_SIZEOF_EXPR 44
#define ND_ALIGNOF 45
#define ND_INIT_LIST 46
#define ND_INIT_ITEM 47
#define ND_DESIG 48
#define ND_COMMA 49
#define ND_COMPOUND_LIT 50
#define ND_NOP 51

#define SC_TYPEDEF 1
#define SC_EXTERN 2
#define SC_STATIC 4
#define SC_AUTO 8
#define SC_REGISTER 16
#define SC_INLINE 32
#define SC_NORETURN 64

class Node {
    int kind;
    const char *file;
    int line;
    int col;
    int type_id;
    int a;
    int b;
    int c;
    int d;
    int n1;
    int n2;
    int n3;
    char *name;
    long long ival;
    double fval;
    int *list;
    int nlist;
    int caplist;
    int sym;

    Node() {
        this->kind = 0;
        this->file = "<builtin>";
        this->line = 0;
        this->col = 0;
        this->type_id = 0;
        this->a = -1;
        this->b = -1;
        this->c = -1;
        this->d = -1;
        this->n1 = 0;
        this->n2 = 0;
        this->n3 = 0;
        this->name = (char *)0;
        this->ival = 0;
        this->fval = 0.0;
        this->list = (int *)0;
        this->nlist = 0;
        this->caplist = 0;
        this->sym = -1;
    }

    int push(int child) {
        int *grown;
        if (this->nlist >= this->caplist) {
            int next = this->caplist == 0 ? 4 : this->caplist * 2;
            int i;
            grown = (int *)cc_alloc((size_t)next * sizeof(int));
            for (i = 0; i < this->nlist; i++)
                grown[i] = this->list[i];
            this->list = grown;
            this->caplist = next;
        }
        this->list[this->nlist] = child;
        this->nlist++;
        return child;
    }

    void set_name(const char *s) { this->name = cc_strdup(s); }
};

class NodeTable {
    Node **items;
    int n;
    int cap;

    NodeTable() {
        this->items = (Node **)0;
        this->n = 0;
        this->cap = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 256 : this->cap * 2;
        this->items = (Node **)cc_realloc((void *)this->items, (size_t)next * sizeof(Node *));
        this->cap = next;
    }

    int count(void) { return this->n; }

    void reset(void) { this->n = 0; }

    Node *new_node(int kind, const Tok *t) {
        Node *nd;
        this->reserve(this->n + 1);
        nd = (Node *)cc_alloc(sizeof(Node));
        nd->kind = kind;
        nd->file = t != (const Tok *)0 ? t->file : "<builtin>";
        nd->line = t != (const Tok *)0 ? t->line : 0;
        nd->col = t != (const Tok *)0 ? t->col : 0;
        nd->type_id = 0;
        nd->a = -1;
        nd->b = -1;
        nd->c = -1;
        nd->d = -1;
        nd->n1 = 0;
        nd->n2 = 0;
        nd->n3 = 0;
        nd->name = (char *)0;
        nd->ival = 0;
        nd->fval = 0.0;
        nd->list = (int *)0;
        nd->nlist = 0;
        nd->caplist = 0;
        nd->sym = -1;
        this->items[this->n] = nd;
        this->n++;
        return nd;
    }

    Node *CPLUS_NULLABLE get(int id) {
        if (id < 0 || id >= this->n)
            return (Node *)0;
        return this->items[id];
    }

    Node *at(int id) {
        if (id < 0 || id >= this->n)
            return (Node *)0;
        return this->items[id];
    }

    int id_of(Node *nd) {
        int i;
        for (i = this->n - 1; i >= 0; i--) {
            if (this->items[i] == nd)
                return i;
        }
        return -1;
    }
};

NodeTable g_nodes;

/* ------------------------------------------------------------------ */
/* Symbol table                                                        */
/* ------------------------------------------------------------------ */

#define SYM_VAR 1
#define SYM_FUNC 2
#define SYM_TYPEDEF 3
#define SYM_ENUM_CONST 4
#define SYM_PARAM 5

class Sym {
    char *name;
    int kind;
    int type_id;
    int node;
    long long val;
    int used;
    int scope_depth;
    const char *file;
    int line;
    int is_static;
    int is_extern;

    Sym() {
        this->name = (char *)0;
        this->kind = 0;
        this->type_id = 0;
        this->node = -1;
        this->val = 0;
        this->used = 0;
        this->scope_depth = 0;
        this->file = "<builtin>";
        this->line = 0;
        this->is_static = 0;
        this->is_extern = 0;
    }
};

#define CC_MAX_SCOPE 128

static Sym g_sym_dummy;

class SymbolTable {
    Sym *items;
    int n;
    int cap;
    Sym *log;
    int log_n;
    int log_cap;
    int scope_start[CC_MAX_SCOPE];
    int scope_depth;

    SymbolTable() {
        this->items = (Sym *)0;
        this->n = 0;
        this->cap = 0;
        this->log = (Sym *)0;
        this->log_n = 0;
        this->log_cap = 0;
        this->scope_depth = 0;
        this->scope_start[0] = 0;
    }

    void reserve(int want) {
        int next;
        if (want <= this->cap)
            return;
        next = this->cap == 0 ? 128 : this->cap * 2;
        this->items = (Sym *)cc_realloc((void *)this->items, (size_t)next * sizeof(Sym));
        this->cap = next;
    }

    void reserve_log(int want) {
        int next;
        if (want <= this->log_cap)
            return;
        next = this->log_cap == 0 ? 128 : this->log_cap * 2;
        this->log = (Sym *)cc_realloc((void *)this->log, (size_t)next * sizeof(Sym));
        this->log_cap = next;
    }

    int count(void) { return this->n; }
    int log_count(void) { return this->log_n; }

    Sym *at(int i) {
        if (i < 0 || i >= this->n)
            return &g_sym_dummy;
        return &this->items[i];
    }

    Sym log_at(int i) {
        Sym empty = Sym();
        if (i < 0 || i >= this->log_n)
            return empty;
        return this->log[i];
    }

    Sym *log_ptr(int i) { return &this->log[i]; }

    void reset_log(void) { this->log_n = 0; }

    void reset(void) {
        this->n = 0;
        this->scope_depth = 0;
        this->scope_start[0] = 0;
    }

    void scope_enter(void) {
        if (this->scope_depth + 1 < CC_MAX_SCOPE) {
            this->scope_depth++;
            this->scope_start[this->scope_depth] = this->n;
        }
    }

    void scope_leave(void) {
        if (this->scope_depth > 0) {
            this->n = this->scope_start[this->scope_depth];
            this->scope_depth--;
        }
    }

    int depth(void) { return this->scope_depth; }
    int scope_base(void) { return this->scope_start[this->scope_depth]; }

    int add(const char *name, int kind, int type_id, int node, const Tok *t) {
        Sym *s;
        this->reserve(this->n + 1);
        s = &this->items[this->n];
        s->name = cc_strdup(name);
        s->kind = kind;
        s->type_id = type_id;
        s->node = node;
        s->val = 0;
        s->used = 0;
        s->scope_depth = this->scope_depth;
        s->file = t != (const Tok *)0 ? t->file : "<builtin>";
        s->line = t != (const Tok *)0 ? t->line : 0;
        s->is_static = 0;
        s->is_extern = 0;
        this->n++;
        this->reserve_log(this->log_n + 1);
        this->log[this->log_n] = *s;
        this->log_n++;
        return this->n - 1;
    }

    int lookup_current(const char *name) {
        int i;
        for (i = this->n - 1; i >= this->scope_start[this->scope_depth]; i--) {
            if (cc_streq(this->items[i].name, name))
                return i;
        }
        return -1;
    }

    int lookup(const char *name) {
        int i;
        for (i = this->n - 1; i >= 0; i--) {
            if (cc_streq(this->items[i].name, name))
                return i;
        }
        return -1;
    }
};

SymbolTable g_syms;

/* ------------------------------------------------------------------ */
/* Lexer                                                               */
/* ------------------------------------------------------------------ */

static int cc_is_ident_start(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static int cc_is_ident_char(int c) {
    return cc_is_ident_start(c) || (c >= '0' && c <= '9');
}

static int cc_is_digit(int c) {
    return c >= '0' && c <= '9';
}

static int cc_is_xdigit(int c) {
    return cc_is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static const char *g_punct_3[4] = {"...", "<<=", ">>=", (const char *)0};
static const char *g_punct_2[21] = {"->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||",
                                    "*=", "/=", "%=", "+=", "-=", "&=", "^=", "|=", "##", (const char *)0};

class Lexer {
    const char *src;
    int len;
    int pos;
    int line;
    int col;
    const char *file;
    TokVec *out;

    Lexer() {
        this->src = (const char *)0;
        this->len = 0;
        this->pos = 0;
        this->line = 1;
        this->col = 0;
        this->file = "";
        this->out = (TokVec *)0;
    }

    int peek(int ahead) {
        int p;
        p = this->pos;
        while (ahead > 0 && p < this->len) {
            if (this->src[p] == '\\' && p + 1 < this->len && this->src[p + 1] == '\n') {
                p += 2;
                continue;
            }
            if (this->src[p] == '\\' && p + 2 < this->len && this->src[p + 1] == '\r' && this->src[p + 2] == '\n') {
                p += 3;
                continue;
            }
            p++;
            ahead--;
        }
        while (p < this->len) {
            if (this->src[p] == '\\' && p + 1 < this->len && this->src[p + 1] == '\n') {
                p += 2;
                continue;
            }
            if (this->src[p] == '\\' && p + 2 < this->len && this->src[p + 1] == '\r' && this->src[p + 2] == '\n') {
                p += 3;
                continue;
            }
            break;
        }
        if (p >= this->len)
            return -1;
        return (unsigned char)this->src[p];
    }

    int next(void) {
        int ch;
        for (;;) {
            if (this->pos >= this->len)
                return -1;
            ch = (unsigned char)this->src[this->pos];
            if (ch == '\\' && this->pos + 1 < this->len && this->src[this->pos + 1] == '\n') {
                this->pos += 2;
                this->line++;
                this->col = 0;
                continue;
            }
            if (ch == '\\' && this->pos + 2 < this->len && this->src[this->pos + 1] == '\r' &&
                this->src[this->pos + 2] == '\n') {
                this->pos += 3;
                this->line++;
                this->col = 0;
                continue;
            }
            this->pos++;
            if (ch == '\n') {
                this->line++;
                this->col = 0;
            } else {
                this->col++;
            }
            return ch;
        }
    }

    int punc_match(int at, const char *s) {
        int n, i;
        n = (int)strlen(s);
        if (at + n > this->len)
            return 0;
        for (i = 0; i < n; i++) {
            if (this->src[at + i] != s[i])
                return 0;
        }
        return 1;
    }

    void lex_source(const char *path, const char *src, int len, TokVec *out) {
        StrBuf sb = StrBuf();
        int ch, bol, kind, start_line, start_col;

        this->file = cc_strdup(path);
        this->src = src;
        this->len = len;
        this->pos = 0;
        this->line = 1;
        this->col = 0;
        this->out = out;
        bol = 1;
        sb.init();

        while (this->pos < this->len) {
            ch = this->peek(0);
            if (ch < 0)
                break;
            if (ch == ' ' || ch == '\t' || ch == '\v' || ch == '\f' || ch == '\r') {
                this->next();
                continue;
            }
            if (ch == '\n') {
                start_line = this->line;
                start_col = this->col + 1;
                this->next();
                this->out->push(tok_make(TK_NEWLINE, "\n", this->file, start_line, start_col, bol));
                bol = 1;
                continue;
            }
            if (ch == '/' && this->peek(1) == '/') {
                while (this->pos < this->len && this->peek(0) != '\n') {
                    if (this->peek(0) < 0)
                        break;
                    this->next();
                }
                continue;
            }
            if (ch == '/' && this->peek(1) == '*') {
                start_line = this->line;
                start_col = this->col + 1;
                this->next();
                this->next();
                kind = 0;
                while (this->pos < this->len) {
                    int k;
                    k = this->peek(0);
                    if (k == '*' && this->peek(1) == '/') {
                        this->next();
                        this->next();
                        kind = 1;
                        break;
                    }
                    this->next();
                }
                if (!kind)
                    diag_error(this->file, start_line, start_col, "unterminated block comment");
                continue;
            }

            start_line = this->line;
            start_col = this->col + 1;
            sb.clear();

            if (cc_is_ident_start(ch)) {
                while (this->pos < this->len) {
                    int k;
                    k = this->peek(0);
                    if (!cc_is_ident_char(k))
                        break;
                    sb.push((char)k);
                    this->next();
                }
                this->out->push(tok_make(TK_IDENT, sb.cstr(), this->file, start_line, start_col, bol));
                bol = 0;
                continue;
            }

            if (cc_is_digit(ch) || (ch == '.' && cc_is_digit(this->peek(1)))) {
                int prev;
                prev = 0;
                while (this->pos < this->len) {
                    int k;
                    k = this->peek(0);
                    if (cc_is_ident_char(k) || k == '.') {
                        sb.push((char)k);
                        prev = k;
                        this->next();
                        continue;
                    }
                    if ((k == '+' || k == '-') && (prev == 'e' || prev == 'E' || prev == 'p' || prev == 'P')) {
                        sb.push((char)k);
                        prev = k;
                        this->next();
                        continue;
                    }
                    break;
                }
                this->out->push(tok_make(TK_NUM, sb.cstr(), this->file, start_line, start_col, bol));
                bol = 0;
                continue;
            }

            if (ch == '"' || ch == '\'') {
                int quote;
                int closed;
                quote = ch;
                sb.push((char)ch);
                this->next();
                closed = 0;
                while (this->pos < this->len) {
                    int k;
                    k = this->peek(0);
                    if (k == '\n')
                        break;
                    if (k == '\\') {
                        int esc;
                        esc = this->peek(1);
                        if (esc == '\n') {
                            this->next();
                            this->next();
                            continue;
                        }
                        if (esc < 0)
                            break;
                        sb.push('\\');
                        sb.push((char)esc);
                        this->next();
                        this->next();
                        continue;
                    }
                    sb.push((char)k);
                    this->next();
                    if (k == quote) {
                        closed = 1;
                        break;
                    }
                }
                if (!closed) {
                    if (quote == '"')
                        diag_error(this->file, start_line, start_col, "unterminated string literal");
                    else
                        diag_error(this->file, start_line, start_col, "unterminated character constant");
                }
                this->out->push(tok_make(quote == '"' ? TK_STR : TK_CHAR, sb.cstr(), this->file, start_line, start_col,
                                         bol));
                bol = 0;
                continue;
            }

            /* Punctuators, longest match first. */
            kind = 0;
            if (this->pos + 3 <= this->len) {
                int i;
                for (i = 0; g_punct_3[i] != (const char *)0; i++) {
                    if (this->punc_match(this->pos, g_punct_3[i])) {
                        sb.append(g_punct_3[i]);
                        this->next();
                        this->next();
                        this->next();
                        kind = TK_PUNCT;
                        break;
                    }
                }
            }
            if (kind == 0 && this->pos + 2 <= this->len) {
                int i;
                for (i = 0; g_punct_2[i] != (const char *)0; i++) {
                    if (this->punc_match(this->pos, g_punct_2[i])) {
                        sb.append(g_punct_2[i]);
                        this->next();
                        this->next();
                        kind = TK_PUNCT;
                        break;
                    }
                }
            }
            if (kind == 0) {
                if (strchr("[](){}.&*+-~!/%<>^|?:;=,#", ch) != (char *)0) {
                    sb.push((char)ch);
                    this->next();
                    kind = TK_PUNCT;
                }
            }
            if (kind == 0) {
                sb.push((char)ch);
                this->next();
                diag_error(this->file, start_line, start_col, cc_fmt("stray '%c' in program", ch));
                kind = TK_OTHER;
            }
            this->out->push(tok_make(kind, sb.cstr(), this->file, start_line, start_col, bol));
            bol = 0;
        }

        sb.free_all();
        this->out->push(tok_make(TK_EOF, "", this->file, this->line, this->col + 1, 1));
    }
};

static void cc_lex(const char *path, const char *src, int len, TokVec *out) {
    Lexer lx = Lexer();
    lx.lex_source(path, src, len, out);
}

/* ------------------------------------------------------------------ */
/* Builtin libc headers                                                */
/* ------------------------------------------------------------------ */

class BuiltinHeaders {
    const char *CPLUS_NULLABLE lookup(const char *name) {
        if (cc_streq(name, "stddef.h"))
            return "#ifndef _CCPLUS_STDDEF_H\n"
    "#define _CCPLUS_STDDEF_H\n"
    "typedef unsigned long size_t;\n"
    "typedef long ptrdiff_t;\n"
    "typedef int wchar_t;\n"
    "#define NULL ((void *)0)\n"
    "#define offsetof(type, member) ((size_t)&(((type *)0)->member))\n"
    "#endif\n"
    "";
        if (cc_streq(name, "stdint.h"))
            return "#ifndef _CCPLUS_STDINT_H\n"
    "#define _CCPLUS_STDINT_H\n"
    "typedef signed char int8_t;\n"
    "typedef short int16_t;\n"
    "typedef int int32_t;\n"
    "typedef long long int64_t;\n"
    "typedef unsigned char uint8_t;\n"
    "typedef unsigned short uint16_t;\n"
    "typedef unsigned int uint32_t;\n"
    "typedef unsigned long long uint64_t;\n"
    "typedef long intptr_t;\n"
    "typedef unsigned long uintptr_t;\n"
    "typedef long intmax_t;\n"
    "typedef unsigned long uintmax_t;\n"
    "typedef unsigned long size_t;\n"
    "#define INT8_MAX 127\n"
    "#define INT16_MAX 32767\n"
    "#define INT32_MAX 2147483647\n"
    "#define INT64_MAX 9223372036854775807LL\n"
    "#define UINT8_MAX 255\n"
    "#define UINT16_MAX 65535\n"
    "#define UINT32_MAX 4294967295U\n"
    "#define UINT64_MAX 18446744073709551615ULL\n"
    "#define SIZE_MAX 18446744073709551615UL\n"
    "#endif\n"
    "";
        if (cc_streq(name, "stdbool.h"))
            return "#ifndef _CCPLUS_STDBOOL_H\n"
    "#define _CCPLUS_STDBOOL_H\n"
    "#define bool _Bool\n"
    "#define true 1\n"
    "#define false 0\n"
    "#define __bool_true_false_are_defined 1\n"
    "#endif\n"
    "";
        if (cc_streq(name, "stdarg.h"))
            return "#ifndef _CCPLUS_STDARG_H\n"
    "#define _CCPLUS_STDARG_H\n"
    "typedef char *va_list;\n"
    "#define va_start(ap, last) ((ap) = (char *)0)\n"
    "#define va_end(ap) ((void)0)\n"
    "#define va_arg(ap, type) (*(type *)0)\n"
    "#define va_copy(dest, src) ((dest) = (src))\n"
    "#endif\n"
    "";
        if (cc_streq(name, "stdio.h"))
            return "#ifndef _CCPLUS_STDIO_H\n"
    "#define _CCPLUS_STDIO_H\n"
    "#include <stddef.h>\n"
    "#include <stdarg.h>\n"
    "typedef struct __ccplus_file FILE;\n"
    "extern FILE *stdin;\n"
    "extern FILE *stdout;\n"
    "extern FILE *stderr;\n"
    "#define EOF (-1)\n"
    "#define SEEK_SET 0\n"
    "#define SEEK_CUR 1\n"
    "#define SEEK_END 2\n"
    "int printf(const char *fmt, ...);\n"
    "int fprintf(FILE *stream, const char *fmt, ...);\n"
    "int sprintf(char *buf, const char *fmt, ...);\n"
    "int snprintf(char *buf, size_t size, const char *fmt, ...);\n"
    "int vprintf(const char *fmt, va_list ap);\n"
    "int vfprintf(FILE *stream, const char *fmt, va_list ap);\n"
    "int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);\n"
    "int puts(const char *s);\n"
    "int fputs(const char *s, FILE *stream);\n"
    "int putchar(int c);\n"
    "int fputc(int c, FILE *stream);\n"
    "int putc(int c, FILE *stream);\n"
    "int getchar(void);\n"
    "int fgetc(FILE *stream);\n"
    "char *fgets(char *buf, int size, FILE *stream);\n"
    "int scanf(const char *fmt, ...);\n"
    "int sscanf(const char *str, const char *fmt, ...);\n"
    "FILE *fopen(const char *path, const char *mode);\n"
    "FILE *fdopen(int fd, const char *mode);\n"
    "int fclose(FILE *stream);\n"
    "size_t fread(void *ptr, size_t size, size_t count, FILE *stream);\n"
    "size_t fwrite(const void *ptr, size_t size, size_t count, FILE *stream);\n"
    "int fseek(FILE *stream, long offset, int whence);\n"
    "long ftell(FILE *stream);\n"
    "int fflush(FILE *stream);\n"
    "int feof(FILE *stream);\n"
    "int ferror(FILE *stream);\n"
    "void perror(const char *msg);\n"
    "int remove(const char *path);\n"
    "int rename(const char *oldpath, const char *newpath);\n"
    "#endif\n"
    "";
        if (cc_streq(name, "stdlib.h"))
            return "#ifndef _CCPLUS_STDLIB_H\n"
    "#define _CCPLUS_STDLIB_H\n"
    "#include <stddef.h>\n"
    "#define EXIT_SUCCESS 0\n"
    "#define EXIT_FAILURE 1\n"
    "#define RAND_MAX 2147483647\n"
    "void *malloc(size_t size);\n"
    "void *calloc(size_t count, size_t size);\n"
    "void *realloc(void *ptr, size_t size);\n"
    "void free(void *ptr);\n"
    "void exit(int status);\n"
    "void abort(void);\n"
    "int atexit(void (*fn)(void));\n"
    "int atoi(const char *s);\n"
    "long atol(const char *s);\n"
    "double atof(const char *s);\n"
    "long strtol(const char *s, char **end, int base);\n"
    "unsigned long strtoul(const char *s, char **end, int base);\n"
    "long long strtoll(const char *s, char **end, int base);\n"
    "double strtod(const char *s, char **end);\n"
    "void qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *));\n"
    "void *bsearch(const void *key, const void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *));\n"
    "int rand(void);\n"
    "void srand(unsigned int seed);\n"
    "int abs(int x);\n"
    "long labs(long x);\n"
    "char *getenv(const char *name);\n"
    "int system(const char *cmd);\n"
    "#endif\n"
    "";
        if (cc_streq(name, "string.h"))
            return "#ifndef _CCPLUS_STRING_H\n"
    "#define _CCPLUS_STRING_H\n"
    "#include <stddef.h>\n"
    "size_t strlen(const char *s);\n"
    "size_t strnlen(const char *s, size_t max);\n"
    "char *strcpy(char *dst, const char *src);\n"
    "char *strncpy(char *dst, const char *src, size_t n);\n"
    "char *strcat(char *dst, const char *src);\n"
    "char *strncat(char *dst, const char *src, size_t n);\n"
    "int strcmp(const char *a, const char *b);\n"
    "int strncmp(const char *a, const char *b, size_t n);\n"
    "int strcasecmp(const char *a, const char *b);\n"
    "char *strchr(const char *s, int c);\n"
    "char *strrchr(const char *s, int c);\n"
    "char *strstr(const char *haystack, const char *needle);\n"
    "char *strdup(const char *s);\n"
    "char *strndup(const char *s, size_t n);\n"
    "char *strtok(char *s, const char *delim);\n"
    "char *strerror(int errnum);\n"
    "size_t strspn(const char *s, const char *accept);\n"
    "size_t strcspn(const char *s, const char *reject);\n"
    "void *memcpy(void *dst, const void *src, size_t n);\n"
    "void *memmove(void *dst, const void *src, size_t n);\n"
    "void *memset(void *dst, int c, size_t n);\n"
    "int memcmp(const void *a, const void *b, size_t n);\n"
    "void *memchr(const void *s, int c, size_t n);\n"
    "#endif\n"
    "";
        if (cc_streq(name, "ctype.h"))
            return "#ifndef _CCPLUS_CTYPE_H\n"
    "#define _CCPLUS_CTYPE_H\n"
    "int isalpha(int c);\n"
    "int isdigit(int c);\n"
    "int isalnum(int c);\n"
    "int isspace(int c);\n"
    "int isupper(int c);\n"
    "int islower(int c);\n"
    "int isxdigit(int c);\n"
    "int ispunct(int c);\n"
    "int isprint(int c);\n"
    "int isgraph(int c);\n"
    "int iscntrl(int c);\n"
    "int isblank(int c);\n"
    "int toupper(int c);\n"
    "int tolower(int c);\n"
    "#endif\n"
    "";
        if (cc_streq(name, "math.h"))
            return "#ifndef _CCPLUS_MATH_H\n"
    "#define _CCPLUS_MATH_H\n"
    "#define M_PI 3.14159265358979323846\n"
    "double fabs(double x);\n"
    "double sqrt(double x);\n"
    "double pow(double x, double y);\n"
    "double exp(double x);\n"
    "double log(double x);\n"
    "double log10(double x);\n"
    "double sin(double x);\n"
    "double cos(double x);\n"
    "double tan(double x);\n"
    "double atan2(double y, double x);\n"
    "double floor(double x);\n"
    "double ceil(double x);\n"
    "double fmod(double x, double y);\n"
    "double round(double x);\n"
    "double fmin(double x, double y);\n"
    "double fmax(double x, double y);\n"
    "float sqrtf(float x);\n"
    "float fabsf(float x);\n"
    "#endif\n"
    "";
        if (cc_streq(name, "limits.h"))
            return "#ifndef _CCPLUS_LIMITS_H\n"
    "#define _CCPLUS_LIMITS_H\n"
    "#define CHAR_BIT 8\n"
    "#define SCHAR_MIN (-128)\n"
    "#define SCHAR_MAX 127\n"
    "#define UCHAR_MAX 255\n"
    "#define CHAR_MIN (-128)\n"
    "#define CHAR_MAX 127\n"
    "#define SHRT_MIN (-32768)\n"
    "#define SHRT_MAX 32767\n"
    "#define USHRT_MAX 65535\n"
    "#define INT_MIN (-2147483647 - 1)\n"
    "#define INT_MAX 2147483647\n"
    "#define UINT_MAX 4294967295U\n"
    "#define LONG_MIN (-9223372036854775807L - 1)\n"
    "#define LONG_MAX 9223372036854775807L\n"
    "#define ULONG_MAX 18446744073709551615UL\n"
    "#define LLONG_MIN (-9223372036854775807LL - 1)\n"
    "#define LLONG_MAX 9223372036854775807LL\n"
    "#define ULLONG_MAX 18446744073709551615ULL\n"
    "#endif\n"
    "";
        if (cc_streq(name, "errno.h"))
            return "#ifndef _CCPLUS_ERRNO_H\n"
    "#define _CCPLUS_ERRNO_H\n"
    "extern int errno;\n"
    "#define EPERM 1\n"
    "#define ENOENT 2\n"
    "#define EIO 5\n"
    "#define EBADF 9\n"
    "#define ENOMEM 12\n"
    "#define EACCES 13\n"
    "#define EEXIST 17\n"
    "#define EINVAL 22\n"
    "#define ERANGE 34\n"
    "#endif\n"
    "";
        if (cc_streq(name, "assert.h"))
            return "#ifndef _CCPLUS_ASSERT_H\n"
    "#define _CCPLUS_ASSERT_H\n"
    "void __ccplus_assert_fail(const char *expr, const char *file, unsigned int line);\n"
    "#ifdef NDEBUG\n"
    "#define assert(expr) ((void)0)\n"
    "#else\n"
    "#define assert(expr) ((expr) ? (void)0 : __ccplus_assert_fail(#expr, __FILE__, __LINE__))\n"
    "#endif\n"
    "#endif\n"
    "";
        if (cc_streq(name, "time.h"))
            return "#ifndef _CCPLUS_TIME_H\n"
    "#define _CCPLUS_TIME_H\n"
    "#include <stddef.h>\n"
    "typedef long time_t;\n"
    "typedef long clock_t;\n"
    "#define CLOCKS_PER_SEC 1000000L\n"
    "struct tm {\n"
    "    int tm_sec;\n"
    "    int tm_min;\n"
    "    int tm_hour;\n"
    "    int tm_mday;\n"
    "    int tm_mon;\n"
    "    int tm_year;\n"
    "    int tm_wday;\n"
    "    int tm_yday;\n"
    "    int tm_isdst;\n"
    "};\n"
    "time_t time(time_t *tloc);\n"
    "clock_t clock(void);\n"
    "double difftime(time_t a, time_t b);\n"
    "struct tm *localtime(const time_t *timer);\n"
    "struct tm *gmtime(const time_t *timer);\n"
    "size_t strftime(char *buf, size_t max, const char *fmt, const struct tm *tm);\n"
    "#endif\n"
    "";
        if (cc_streq(name, "inttypes.h"))
            return "#ifndef _CCPLUS_INTTYPES_H\n"
    "#define _CCPLUS_INTTYPES_H\n"
    "#include <stdint.h>\n"
    "#define PRId64 \"lld\"\n"
    "#define PRIu64 \"llu\"\n"
    "#define PRIx64 \"llx\"\n"
    "#define PRId32 \"d\"\n"
    "#define PRIu32 \"u\"\n"
    "#define PRIx32 \"x\"\n"
    "#endif\n"
    "";
        if (cc_streq(name, "float.h"))
            return "#ifndef _CCPLUS_FLOAT_H\n"
    "#define _CCPLUS_FLOAT_H\n"
    "#define FLT_MAX 3.402823466e+38F\n"
    "#define FLT_MIN 1.175494351e-38F\n"
    "#define DBL_MAX 1.7976931348623158e+308\n"
    "#define DBL_MIN 2.2250738585072014e-308\n"
    "#define DBL_EPSILON 2.2204460492503131e-16\n"
    "#endif\n"
    "";
        if (cc_streq(name, "stdnoreturn.h"))
            return "#ifndef _CCPLUS_STDNORETURN_H\n"
    "#define _CCPLUS_STDNORETURN_H\n"
    "#define noreturn _Noreturn\n"
    "#endif\n"
    "";
        if (cc_streq(name, "unistd.h"))
            return "#ifndef _CCPLUS_UNISTD_H\n"
    "#define _CCPLUS_UNISTD_H\n"
    "#include <stddef.h>\n"
    "typedef int ssize_t;\n"
    "#define STDIN_FILENO 0\n"
    "#define STDOUT_FILENO 1\n"
    "#define STDERR_FILENO 2\n"
    "ssize_t read(int fd, void *buf, size_t count);\n"
    "ssize_t write(int fd, const void *buf, size_t count);\n"
    "int close(int fd);\n"
    "int unlink(const char *path);\n"
    "#endif\n"
    "";
        return (const char *)0;
    }
};

BuiltinHeaders g_builtin_headers;

static const char *CPLUS_NULLABLE builtin_header_lookup(const char *name) {
    return g_builtin_headers.lookup(name);
}
/* ccplus preprocessor: directives, object/function-like macros with # and ##,
 * variadic macros, conditional compilation, #include with include paths,
 * #pragma once and integer constant expression evaluation for #if.
 */


#define PP_MAX_INCLUDE_DEPTH 64
#define PP_MAX_ARGS 32

/* ------------------------------------------------------------------ */
/* Integer literal parsing (shared with the parser)                    */
/* ------------------------------------------------------------------ */

/* Parse a C integer literal without suffix validation errors; returns 1 on
 * success.  Octal, hex and binary prefixes plus u/U/l/L suffixes supported. */
static int cc_parse_int_text(const char *s, long long *out, int *out_unsigned, int *out_ok) {
    int i, base, ndigits, is_unsigned;
    unsigned long long v, digit;
    *out_ok = 1;
    *out_unsigned = 0;
    v = 0;
    i = 0;
    base = 10;
    if (s == (const char *)0 || s[0] == '\0') {
        *out_ok = 0;
        return 0;
    }
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        i = 2;
    } else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
        base = 2;
        i = 2;
    } else if (s[0] == '0') {
        base = 8;
        i = 1;
        if (s[1] == '\0' || s[1] == 'u' || s[1] == 'U' || s[1] == 'l' || s[1] == 'L') {
            *out = 0;
            *out_unsigned = 0;
            *out_ok = 1;
            return 1;
        }
    }
    ndigits = 0;
    while (s[i] != '\0') {
        int c = (unsigned char)s[i];
        digit = 0;
        if (base == 16 && cc_is_xdigit(c)) {
            if (c >= '0' && c <= '9')
                digit = (unsigned long long)(c - '0');
            else if (c >= 'a' && c <= 'f')
                digit = (unsigned long long)(c - 'a' + 10);
            else
                digit = (unsigned long long)(c - 'A' + 10);
        } else if (base != 16 && c >= '0' && c <= '9' && (c - '0') < base) {
            digit = (unsigned long long)(c - '0');
        } else {
            break;
        }
        v = v * (unsigned long long)base + digit;
        ndigits++;
        i++;
    }
    if (base == 8 && ndigits == 0)
        ndigits = 0;
    if (ndigits == 0) {
        *out_ok = 0;
        *out = 0;
        return 0;
    }
    (void)ndigits;
    is_unsigned = 0;
    while (s[i] != '\0') {
        int c = (unsigned char)s[i];
        if (c == 'u' || c == 'U') {
            is_unsigned = 1;
            i++;
        } else if (c == 'l' || c == 'L') {
            i++;
        } else {
            *out_ok = 0;
            *out = (long long)v;
            *out_unsigned = is_unsigned;
            return 0;
        }
    }
    *out = (long long)v;
    *out_unsigned = is_unsigned;
    if (v > 0x7fffffffffffffffULL)
        *out_unsigned = 1;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Macro table                                                         */
/* ------------------------------------------------------------------ */

class Macro {
    char *name;
    int is_func;
    int nparams;
    char *params[PP_MAX_ARGS];
    int variadic;
    TokVec body;
    int active;
};

static Macro *g_macros = (Macro *)0;
static int g_macro_count = 0;
static int g_macro_cap = 0;

/* -I search directories */
static char *g_inc_dirs[64];
static int g_inc_dir_count = 0;

static int g_use_builtin_headers = 1;

/* files marked #pragma once */
static const char *g_once_paths[128];
static int g_once_count = 0;

/* expansion statistics */
static long long g_macro_expansions = 0;
static long long g_include_count = 0;
static int g_pp_depth = 0;

static void pp_add_include_dir(const char *dir) {
    if (g_inc_dir_count >= 64)
        return;
    g_inc_dirs[g_inc_dir_count] = cc_strdup(dir);
    g_inc_dir_count++;
}

static int macro_lookup_id(const char *name) {
    int i;
    for (i = g_macro_count - 1; i >= 0; i--) {
        if (g_macros[i].active && cc_streq(g_macros[i].name, name))
            return i;
    }
    return -1;
}

static int macro_is_defined(const char *name) {
    return macro_lookup_id(name) >= 0;
}

static int macro_undef(const char *name) {
    int id = macro_lookup_id(name);
    if (id < 0)
        return 0;
    g_macros[id].active = 0;
    return 1;
}

/* Define (or redefine) a macro from token text.  `body_tokens` is borrowed. */
static int macro_define(const char *name, int is_func, int nparams, char **CPLUS_NULLABLE params, int variadic,
                        TokVec *body, const char *file, int line, int col) {
    Macro *m;
    int id, i;
    id = macro_lookup_id(name);
    if (id >= 0) {
        Macro *old = &g_macros[id];
        int same = old->is_func == is_func && old->nparams == nparams && old->variadic == variadic &&
                   old->body.n == body->n && body->n >= 0;
        if (same) {
            for (i = 0; i < body->n && same; i++) {
                if (!cc_streq(old->body.items[i].text, (*body->item(i)).text))
                    same = 0;
            }
            for (i = 0; i < nparams && same; i++) {
                if (!cc_streq(old->params[i], params[i]))
                    same = 0;
            }
        }
        if (!same)
            diag_warn(file, line, col, cc_fmt("macro '%s' redefined", name));
        old->active = 1;
        old->is_func = is_func;
        old->nparams = nparams;
        for (i = 0; i < nparams; i++)
            old->params[i] = cc_strdup(params[i]);
        old->variadic = variadic;
        old->body = *body;
        return id;
    }
    if (g_macro_count >= g_macro_cap) {
        int next = g_macro_cap == 0 ? 64 : g_macro_cap * 2;
        g_macros = (Macro *)cc_realloc(g_macros, (size_t)next * sizeof(Macro));
        g_macro_cap = next;
    }
    m = &g_macros[g_macro_count];
    m->name = cc_strdup(name);
    m->is_func = is_func;
    m->nparams = nparams;
    for (i = 0; i < nparams; i++)
        m->params[i] = cc_strdup(params[i]);
    m->variadic = variadic;
    m->body = *body;
    m->active = 1;
    g_macro_count++;
    return g_macro_count - 1;
}

static void macro_define_simple(const char *name, const char *body_text, const char *file) {
    TokVec body = TokVec();
    const char *s;
    char *tmp;
    int len;
    tmp = cc_strdup(body_text);
    body.init();
    len = (int)strlen(tmp);
    /* Lex the body as a tiny translation unit and keep only value tokens. */
    {
        TokVec scratch = TokVec();
        int i;
        scratch.init();
        cc_lex(file, tmp, len, &scratch);
        for (i = 0; i < scratch.n; i++) {
            if ((*scratch.item(i)).kind == TK_NEWLINE || (*scratch.item(i)).kind == TK_EOF)
                continue;
            body.push((*scratch.item(i)));
        }
    }
    s = name;
    (void)s;
    macro_define(name, 0, 0, (char **)0, 0, &body, file, 0, 0);
}

/* ------------------------------------------------------------------ */
/* Hide sets                                                           */
/* ------------------------------------------------------------------ */

class HSet {
    int n;
    int ids[32];
};

static HSet *g_hsets = (HSet *)0;
static int g_hset_count = 0;
static int g_hset_cap = 0;

static int hset_empty(void) {
    return -1;
}

static int hset_has(int idx, int macro_id) {
    int i;
    HSet *h;
    if (idx < 0)
        return 0;
    h = &g_hsets[idx];
    for (i = 0; i < h->n; i++) {
        if (h->ids[i] == macro_id)
            return 1;
    }
    return 0;
}

static int hset_add(int idx, int macro_id) {
    HSet *h;
    if (g_hset_count >= g_hset_cap) {
        int next = g_hset_cap == 0 ? 128 : g_hset_cap * 2;
        g_hsets = (HSet *)cc_realloc(g_hsets, (size_t)next * sizeof(HSet));
        g_hset_cap = next;
    }
    h = &g_hsets[g_hset_count];
    h->n = 0;
    if (idx >= 0) {
        int i;
        for (i = 0; i < g_hsets[idx].n && h->n < 32; i++)
            h->ids[h->n++] = g_hsets[idx].ids[i];
    }
    if (h->n < 32)
        h->ids[h->n++] = macro_id;
    g_hset_count++;
    return g_hset_count - 1;
}

/* ------------------------------------------------------------------ */
/* Token stack helpers                                                 */
/* ------------------------------------------------------------------ */

static void pp_push_reverse(TokVec *stk, TokVec *src, int lo, int hi, int hide, const Tok *loc) {
    int i;
    for (i = hi - 1; i >= lo; i--) {
        Tok t = (*src->item(i));
        if (t.kind == TK_NEWLINE || t.kind == TK_EOF)
            continue;
        t.hide = hide;
        if (loc != (const Tok *)0) {
            t.file = loc->file;
            t.line = loc->line;
            t.col = loc->col;
        }
        stk->push(t);
    }
}

static void pp_push_reverse_one(TokVec *stk, Tok t, int hide) {
    t.hide = hide;
    stk->push(*t);
}

/* Expand a token list.  `out` receives fully preprocessed tokens. */
static void pp_expand_tokens(TokVec *input, TokVec *out) {
    TokVec stk = TokVec();
    int i, depth;
    stk.init();
    for (i = input->n - 1; i >= 0; i--) {
        Tok t = (*input->item(i));
        if (t.kind == TK_NEWLINE || t.kind == TK_EOF)
            continue;
        stk.push(t);
    }
    depth = 0;
    while (stk.n > 0) {
        Tok t;
        int mid;
        t = (*stk.item(stk.n - 1));
        stk.n--;
        if (depth > 2000) {
            diag_error(t.file, t.line, t.col, "macro expansion too deep");
            return;
        }
        if (t.kind == TK_IDENT) {
            /* dynamic builtin macros */
            if (cc_streq(t.text, "__LINE__")) {
                out->push(tok_make(TK_NUM, cc_fmt("%d", t.line), t.file, t.line, t.col, t.bol));
                continue;
            }
            if (cc_streq(t.text, "__FILE__")) {
                out->push(tok_make(TK_STR, cc_fmt("\"%s\"", t.file), t.file, t.line, t.col, t.bol));
                continue;
            }
            mid = macro_lookup_id(t.text);
            if (mid >= 0 && !hset_has(t.hide, mid)) {
                Macro *m = &g_macros[mid];
                if (m->is_func) {
                    int top, paren_ok, hs, k;
                    TokVec args[PP_MAX_ARGS];
                    int nargs;
                    TokVec cur = TokVec();
                    int d2, done, too_many;
                    top = stk.n - 1;
                    while (top >= 0 && (*stk.item(top)).kind == TK_NEWLINE)
                        top--;
                    paren_ok = 0;
                    if (top >= 0 && (*stk.item(top)).kind == TK_PUNCT && cc_streq((*stk.item(top)).text, "("))
                        paren_ok = 1;
                    if (!paren_ok) {
                        out->push(t);
                        continue;
                    }
                    /* consume the '(' and the newlines above it */
                    while (stk.n > top)
                        stk.n--;
                    /* collect arguments */
                    nargs = 0;
                    d2 = 0;
                    done = 0;
                    too_many = 0;
                    cur.init();
                    while (!done) {
                        Tok a;
                        if (stk.n <= 0) {
                            diag_error(t.file, t.line, t.col,
                                       cc_fmt("unterminated invocation of macro '%s'", m->name));
                            done = 1;
                            too_many = 1;
                            break;
                        }
                        a = (*stk.item(stk.n - 1));
                        stk.n--;
                        if (a.kind == TK_NEWLINE)
                            continue;
                        if (a.kind == TK_PUNCT && cc_streq(a.text, "(")) {
                            d2++;
                            cur.push(a);
                            continue;
                        }
                        if (a.kind == TK_PUNCT && cc_streq(a.text, ")")) {
                            if (d2 == 0) {
                                if (nargs < PP_MAX_ARGS) {
                                    args[nargs] = cur;
                                    nargs++;
                                } else {
                                    too_many = 1;
                                }
                                done = 1;
                                break;
                            }
                            d2--;
                            cur.push(a);
                            continue;
                        }
                        if (a.kind == TK_PUNCT && cc_streq(a.text, ",") && d2 == 0) {
                            if (nargs < PP_MAX_ARGS - 1) {
                                args[nargs] = cur;
                                nargs++;
                                cur.init();
                            } else {
                                too_many = 1;
                            }
                            continue;
                        }
                        cur.push(a);
                    }
                    if (too_many) {
                        diag_error(t.file, t.line, t.col, cc_fmt("too many arguments for macro '%s'", m->name));
                        {
                            Tok zero = tok_make(TK_NUM, "0", t.file, t.line, t.col, 0);
                            pp_push_reverse_one(&stk, zero, t.hide);
                        }
                        continue;
                    }
                    /* empty argument list for a zero-parameter macro */
                    if (!m->variadic && m->nparams == 0 && nargs == 1 && args[0].n == 0)
                        nargs = 0;
                    if (m->variadic) {
                        /* merge the trailing arguments into __VA_ARGS__ */
                        if (nargs < m->nparams) {
                            diag_error(t.file, t.line, t.col,
                                       cc_fmt("macro '%s' requires at least %d argument(s), but %d given", m->name,
                                              m->nparams, nargs));
                            {
                            Tok zero = tok_make(TK_NUM, "0", t.file, t.line, t.col, 0);
                            pp_push_reverse_one(&stk, zero, t.hide);
                        }
                            continue;
                        }
                        if (nargs > m->nparams) {
                            int j;
                            TokVec merged = TokVec();
                            merged.init();
                            for (j = m->nparams; j < nargs; j++) {
                                int q;
                                if (j > m->nparams) {
                                    Tok comma = tok_make(TK_PUNCT, ",", t.file, t.line, t.col, 0);
                                    merged.push(comma);
                                }
                                for (q = 0; q < args[j].n; q++)
                                    merged.push(args[j].items[q]);
                            }
                            args[m->nparams] = merged;
                            nargs = m->nparams + 1;
                        } else {
                            /* variadic part is empty */
                            TokVec empty = TokVec();
                            empty.init();
                            args[m->nparams] = empty;
                            nargs = m->nparams + 1;
                        }
                    } else if (nargs != m->nparams) {
                        diag_error(t.file, t.line, t.col,
                                   cc_fmt("macro '%s' requires %d argument(s), but %d given", m->name, m->nparams,
                                          nargs));
                        {
                            Tok zero = tok_make(TK_NUM, "0", t.file, t.line, t.col, 0);
                            pp_push_reverse_one(&stk, zero, t.hide);
                        }
                        continue;
                    }
                    g_macro_expansions++;
                    hs = hset_add(t.hide, mid);
                    {
                        /* substitute parameters into the body */
                        TokVec body2 = TokVec();
                        int bi, paste_pending;
                        body2.init();
                        paste_pending = 0;
                        for (bi = 0; bi < m->body.n; bi++) {
                            Tok bt = m->body.items[bi];
                            int pidx;
                            if (bt.kind == TK_PUNCT && cc_streq(bt.text, "##")) {
                                paste_pending = 1;
                                continue;
                            }
                            if (bt.kind == TK_PUNCT && cc_streq(bt.text, "#") && bi + 1 < m->body.n &&
                                m->body.items[bi + 1].kind == TK_IDENT) {
                                pidx = -1;
                                if (cc_streq(m->body.items[bi + 1].text, "__VA_ARGS__") && m->variadic)
                                    pidx = m->nparams;
                                else {
                                    for (k = 0; k < m->nparams; k++) {
                                        if (cc_streq(m->params[k], m->body.items[bi + 1].text))
                                            pidx = k;
                                    }
                                }
                                if (pidx >= 0) {
                                    StrBuf qb;
                                    int q;
                                    TokVec raw = args[pidx];
                                    qb.init();
                                    qb.push('"');
                                    for (q = 0; q < raw.n; q++) {
                                        const char *tx = (*raw.item(q)).text;
                                        int ti;
                                        if (q > 0)
                                            qb.push(' ');
                                        for (ti = 0; tx[ti] != '\0'; ti++) {
                                            if (tx[ti] == '"' || tx[ti] == '\\')
                                                qb.push('\\');
                                            qb.push(tx[ti]);
                                        }
                                    }
                                    qb.push('"');
                                    {
                                        Tok st = tok_make(TK_STR, qb.cstr(), t.file, t.line, t.col, 0);
                                        TokVec one = TokVec();
                                        one.init();
                                        one.push(st);
                                        /* paste not possible into a stringized token; just append */
                                        body2.push(st);
                                    }
                                    qb.free_all();
                                    bi++;
                                    paste_pending = 0;
                                    continue;
                                }
                            }
                            pidx = -1;
                            if (bt.kind == TK_IDENT) {
                                if (cc_streq(bt.text, "__VA_ARGS__") && m->variadic)
                                    pidx = m->nparams;
                                else {
                                    for (k = 0; k < m->nparams; k++) {
                                        if (cc_streq(m->params[k], bt.text))
                                            pidx = k;
                                    }
                                }
                            }
                            if (pidx >= 0) {
                                int prev_paste, next_paste;
                                TokVec expanded_arg = TokVec();
                                TokVec *use;
                                int q;
                                prev_paste = paste_pending;
                                next_paste = 0;
                                if (bi + 1 < m->body.n) {
                                    Tok nb = m->body.items[bi + 1];
                                    if (nb.kind == TK_PUNCT && cc_streq(nb.text, "##"))
                                        next_paste = 1;
                                }
                                expanded_arg.init();
                                if (prev_paste || next_paste) {
                                    use = &args[pidx];
                                } else {
                                    pp_expand_tokens(&args[pidx], &expanded_arg);
                                    use = &expanded_arg;
                                }
                                if (prev_paste && use->n == 0 && m->variadic && pidx == m->nparams && body2.n > 0 &&
                                    (*body2.item(body2.n - 1)).kind == TK_PUNCT &&
                                    cc_streq((*body2.item(body2.n - 1)).text, ",")) {
                                    body2.n--;
                                    paste_pending = 0;
                                    continue;
                                }
                                if (prev_paste && body2.n > 0 && use->n > 0) {
                                    /* paste last token of body2 with first token of use */
                                    Tok last = (*body2.item(body2.n - 1));
                                    Tok first = (*use->item(0));
                                    char *joined;
                                    TokVec rel = TokVec();
                                    int ri;
                                    joined = (char *)cc_alloc(strlen(last.text) + strlen(first.text) + 1);
                                    strcpy(joined, last.text);
                                    strcat(joined, first.text);
                                    rel.init();
                                    cc_lex(t.file, joined, (int)strlen(joined), &rel);
                                    body2.n--;
                                    for (ri = 0; ri < rel.n; ri++) {
                                        if ((*rel.item(ri)).kind == TK_NEWLINE || (*rel.item(ri)).kind == TK_EOF)
                                            continue;
                                        (*rel.item(ri)).file = t.file;
                                        (*rel.item(ri)).line = t.line;
                                        (*rel.item(ri)).col = t.col;
                                        body2.push((*rel.item(ri)));
                                    }
                                    for (q = 1; q < use->n; q++)
                                        body2.push((*use->item(q)));
                                } else {
                                    for (q = 0; q < use->n; q++) {
                                        Tok u = (*use->item(q));
                                        u.file = t.file;
                                        u.line = t.line;
                                        u.col = t.col;
                                        body2.push(u);
                                    }
                                }
                                paste_pending = 0;
                                continue;
                            }
                            if (paste_pending && body2.n > 0) {
                                Tok last = (*body2.item(body2.n - 1));
                                char *joined;
                                TokVec rel = TokVec();
                                int ri;
                                joined = (char *)cc_alloc(strlen(last.text) + strlen(bt.text) + 1);
                                strcpy(joined, last.text);
                                strcat(joined, bt.text);
                                rel.init();
                                cc_lex(t.file, joined, (int)strlen(joined), &rel);
                                body2.n--;
                                for (ri = 0; ri < rel.n; ri++) {
                                    if ((*rel.item(ri)).kind == TK_NEWLINE || (*rel.item(ri)).kind == TK_EOF)
                                        continue;
                                    (*rel.item(ri)).file = t.file;
                                    (*rel.item(ri)).line = t.line;
                                    (*rel.item(ri)).col = t.col;
                                    body2.push((*rel.item(ri)));
                                }
                                paste_pending = 0;
                                continue;
                            }
                            {
                                Tok nt = bt;
                                nt.file = t.file;
                                nt.line = t.line;
                                nt.col = t.col;
                                body2.push(nt);
                            }
                        }
                        pp_push_reverse(&stk, &body2, 0, body2.n, hs, (const Tok *)0);
                    }
                    continue;
                } else {
                    int hs;
                    g_macro_expansions++;
                    hs = hset_add(t.hide, mid);
                    if (m->body.n > 0)
                        pp_push_reverse(&stk, &m->body, 0, m->body.n, hs, &t);
                    continue;
                }
            }
            out->push(t);
            continue;
        }
        out->push(t);
    }
}

/* ------------------------------------------------------------------ */
/* Conditional stack                                                   */
/* ------------------------------------------------------------------ */

class CondFrame {
    int parent_active;
    int active;
    int any_taken;
    int seen_else;
    int line;
};

class PpCtx {
    const char *path;
    char *dir;
    int ncond;
    int capcond;
    CondFrame *cond;
    int line_delta;
};

static void pp_cond_push(PpCtx *ctx, int active, int line) {
    CondFrame *f;
    if (ctx->ncond >= ctx->capcond) {
        int next = ctx->capcond == 0 ? 16 : ctx->capcond * 2;
        CondFrame *grown = (CondFrame *)cc_alloc((size_t)next * sizeof(CondFrame));
        int i;
        for (i = 0; i < ctx->ncond; i++)
            grown[i] = ctx->cond[i];
        ctx->cond = grown;
        ctx->capcond = next;
    }
    f = &ctx->cond[ctx->ncond];
    f->parent_active = ctx->ncond == 0 ? 1 : ctx->cond[ctx->ncond - 1].active;
    f->active = f->parent_active && active;
    f->any_taken = f->parent_active && active;
    f->seen_else = 0;
    f->line = line;
    ctx->ncond++;
}

static int pp_is_active(PpCtx *ctx) {
    if (ctx->ncond == 0)
        return 1;
    return ctx->cond[ctx->ncond - 1].active;
}

/* ------------------------------------------------------------------ */
/* #if expression evaluation                                           */
/* ------------------------------------------------------------------ */

class PpExpr {
    TokVec *toks;
    int pos;
    int ok;
};

static long long pp_e_unary(PpExpr *e);
static long long pp_e_ternary(PpExpr *e);

static long long pp_e_primary(PpExpr *e) {
    Tok t;
    if (e->pos >= e->toks->n) {
        e->ok = 0;
        return 0;
    }
    t = e->toks->items[e->pos];
    if (t.kind == TK_PUNCT && cc_streq(t.text, "(")) {
        long long v;
        e->pos++;
        v = pp_e_ternary(e);
        if (e->pos < e->toks->n && e->toks->items[e->pos].kind == TK_PUNCT &&
            cc_streq(e->toks->items[e->pos].text, ")"))
            e->pos++;
        else
            e->ok = 0;
        return v;
    }
    if (t.kind == TK_NUM) {
        long long v = 0;
        int uns = 0, ok = 0;
        e->pos++;
        cc_parse_int_text(t.text, &v, &uns, &ok);
        if (!ok) {
            diag_error(t.file, t.line, t.col, cc_fmt("invalid integer constant '%s' in #if", t.text));
            e->ok = 0;
        }
        return v;
    }
    if (t.kind == TK_CHAR) {
        e->pos++;
        if (strlen(t.text) >= 3)
            return (long long)t.text[1];
        return 0;
    }
    if (t.kind == TK_IDENT) {
        e->pos++;
        return 0;
    }
    e->ok = 0;
    return 0;
}

static long long pp_e_unary(PpExpr *e) {
    Tok t;
    if (e->pos < e->toks->n) {
        t = e->toks->items[e->pos];
        if (t.kind == TK_PUNCT) {
            if (cc_streq(t.text, "-")) {
                e->pos++;
                return -pp_e_unary(e);
            }
            if (cc_streq(t.text, "+")) {
                e->pos++;
                return pp_e_unary(e);
            }
            if (cc_streq(t.text, "!")) {
                e->pos++;
                return !pp_e_unary(e);
            }
            if (cc_streq(t.text, "~")) {
                e->pos++;
                return ~pp_e_unary(e);
            }
        }
    }
    return pp_e_primary(e);
}

static int pp_e_is(PpExpr *e, const char *op) {
    if (e->pos >= e->toks->n)
        return 0;
    return e->toks->items[e->pos].kind == TK_PUNCT && cc_streq(e->toks->items[e->pos].text, op);
}

static long long pp_e_mul(PpExpr *e) {
    long long v = pp_e_unary(e);
    while (pp_e_is(e, "*") || pp_e_is(e, "/") || pp_e_is(e, "%")) {
        const char *op = e->toks->items[e->pos].text;
        long long r;
        e->pos++;
        r = pp_e_unary(e);
        if (cc_streq(op, "*"))
            v = v * r;
        else if (r == 0) {
            Tok t = e->toks->items[e->pos - 1];
            diag_error(t.file, t.line, t.col, "division by zero in #if expression");
            e->ok = 0;
            v = 0;
        } else if (cc_streq(op, "/"))
            v = v / r;
        else
            v = v % r;
    }
    return v;
}

static long long pp_e_add(PpExpr *e) {
    long long v = pp_e_mul(e);
    while (pp_e_is(e, "+") || pp_e_is(e, "-")) {
        int add = pp_e_is(e, "+");
        long long r;
        e->pos++;
        r = pp_e_mul(e);
        v = add ? v + r : v - r;
    }
    return v;
}

static long long pp_e_shift(PpExpr *e) {
    long long v = pp_e_add(e);
    while (pp_e_is(e, "<<") || pp_e_is(e, ">>")) {
        int left = pp_e_is(e, "<<");
        long long r;
        e->pos++;
        r = pp_e_add(e);
        v = left ? (v << r) : (v >> r);
    }
    return v;
}

static long long pp_e_rel(PpExpr *e) {
    long long v = pp_e_shift(e);
    while (pp_e_is(e, "<") || pp_e_is(e, ">") || pp_e_is(e, "<=") || pp_e_is(e, ">=")) {
        const char *op = e->toks->items[e->pos].text;
        long long r;
        e->pos++;
        r = pp_e_shift(e);
        if (cc_streq(op, "<"))
            v = v < r;
        else if (cc_streq(op, ">"))
            v = v > r;
        else if (cc_streq(op, "<="))
            v = v <= r;
        else
            v = v >= r;
    }
    return v;
}

static long long pp_e_eq(PpExpr *e) {
    long long v = pp_e_rel(e);
    while (pp_e_is(e, "==") || pp_e_is(e, "!=")) {
        int eq = pp_e_is(e, "==");
        long long r;
        e->pos++;
        r = pp_e_rel(e);
        v = eq ? v == r : v != r;
    }
    return v;
}

static long long pp_e_bitand(PpExpr *e) {
    long long v = pp_e_eq(e);
    while (pp_e_is(e, "&")) {
        e->pos++;
        v = v & pp_e_eq(e);
    }
    return v;
}

static long long pp_e_bitxor(PpExpr *e) {
    long long v = pp_e_bitand(e);
    while (pp_e_is(e, "^")) {
        e->pos++;
        v = v ^ pp_e_bitand(e);
    }
    return v;
}

static long long pp_e_bitor(PpExpr *e) {
    long long v = pp_e_bitxor(e);
    while (pp_e_is(e, "|")) {
        e->pos++;
        v = v | pp_e_bitxor(e);
    }
    return v;
}

static long long pp_e_logand(PpExpr *e) {
    long long v = pp_e_bitor(e);
    while (pp_e_is(e, "&&")) {
        long long r;
        e->pos++;
        r = pp_e_bitor(e);
        v = (v != 0) && (r != 0);
    }
    return v;
}

static long long pp_e_logor(PpExpr *e) {
    long long v = pp_e_logand(e);
    while (pp_e_is(e, "||")) {
        long long r;
        e->pos++;
        r = pp_e_logand(e);
        v = (v != 0) || (r != 0);
    }
    return v;
}

static long long pp_e_ternary(PpExpr *e) {
    long long v = pp_e_logor(e);
    if (pp_e_is(e, "?")) {
        long long a, b;
        e->pos++;
        a = pp_e_ternary(e);
        if (!pp_e_is(e, ":")) {
            e->ok = 0;
            return v;
        }
        e->pos++;
        b = pp_e_ternary(e);
        return v != 0 ? a : b;
    }
    return v;
}

/* Evaluate a directive's expression tokens; returns 1 when valid. */
static long long pp_eval_if(PpExpr *e, int *ok) {
    long long v;
    e->pos = 0;
    e->ok = 1;
    v = pp_e_ternary(e);
    if (e->pos < e->toks->n)
        e->ok = 0;
    *ok = e->ok;
    return v;
}

/* ------------------------------------------------------------------ */
/* File helpers                                                        */
/* ------------------------------------------------------------------ */

static char *CPLUS_NULLABLE pp_read_file(const char *path, int *out_len) {
    FILE *f;
    long size;
    char *CPLUS_NULLABLE buf;
    size_t got;
    int failed;
    buf = (char *)0;
    failed = 0;
    f = fopen(path, "rb");
    if (f == (FILE *)0)
        return (char *)0;
    if (fseek(f, 0, SEEK_END) != 0)
        failed = 1;
    size = failed ? -1 : ftell(f);
    if (size < 0)
        failed = 1;
    if (!failed && fseek(f, 0, SEEK_SET) != 0)
        failed = 1;
    if (!failed) {
        buf = (char *)cc_alloc((size_t)size + 1);
        got = fread(buf, 1, (size_t)size, f);
        buf[got] = 0;
        *out_len = (int)got;
    }
    fclose(f);
    if (failed) {
        buf = (char *)0;
        *out_len = 0;
    }
    return buf;
}

static char *pp_path_dir(const char *path) {
    int i, slash;
    slash = -1;
    for (i = 0; path[i] != '\0'; i++) {
        if (path[i] == '/')
            slash = i;
    }
    if (slash < 0)
        return cc_strdup(".");
    if (slash == 0)
        return cc_strdup("/");
    return cc_strndup(path, (size_t)slash);
}

static char *pp_path_join(const char *dir, const char *name) {
    int dl;
    char *out;
    if (name[0] == '/')
        return cc_strdup(name);
    dl = (int)strlen(dir);
    out = (char *)cc_alloc((size_t)dl + strlen(name) + 2);
    strcpy(out, dir);
    if (dl > 0 && out[dl - 1] != '/')
        strcat(out, "/");
    strcat(out, name);
    return out;
}

static int pp_file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f == (FILE *)0)
        return 0;
    fclose(f);
    return 1;
}

static int pp_is_once(const char *path) {
    int i;
    for (i = 0; i < g_once_count; i++) {
        if (cc_streq(g_once_paths[i], path))
            return 1;
    }
    return 0;
}

static void pp_mark_once(const char *path) {
    if (g_once_count < 128) {
        g_once_paths[g_once_count] = cc_strdup(path);
        g_once_count++;
    }
}

/* ------------------------------------------------------------------ */
/* Forward declaration                                                 */
/* ------------------------------------------------------------------ */
static void pp_process_file(const char *path, const char *src, int len, TokVec *out);

/* Handle an #include directive.  `d` holds the directive tokens (excluding
 * the leading '#'), starting at d[1] after the "include" keyword. */
static void pp_handle_include(PpCtx *ctx, Tok *d, int n, TokVec *out) {
    char *CPLUS_NULLABLE name;
    int i, quoted, found, depth;
    char *CPLUS_NULLABLE resolved;
    int len = 0;
    char *text;
    if (n < 2) {
        diag_error(ctx->path, d[0].line, d[0].col, "#include expects a file name");
        return;
    }
    quoted = 0;
    name = (char *)0;
    if (d[1].kind == TK_STR) {
        size_t sl = strlen(d[1].text);
        name = cc_strndup(d[1].text + 1, sl >= 2 ? sl - 2 : 0);
        quoted = 1;
    } else if (d[1].kind == TK_PUNCT && cc_streq(d[1].text, "<")) {
        StrBuf hb;
        hb.init();
        for (i = 2; i < n; i++) {
            if (d[i].kind == TK_PUNCT && cc_streq(d[i].text, ">"))
                break;
            hb.append(d[i].text);
        }
        if (i >= n) {
            diag_error(ctx->path, d[0].line, d[0].col, "missing '>' in #include");
            hb.free_all();
            return;
        }
        name = cc_strdup(hb.cstr());
        hb.free_all();
    } else {
        /* Computed include: macro-expand the rest and retry as a string. */
        TokVec in = TokVec();
        TokVec ex = TokVec();
        int k;
        in.init();
        for (k = 1; k < n; k++)
            in.push(d[k]);
        ex.init();
        pp_expand_tokens(&in, &ex);
        if (ex.n > 0 && (*ex.item(0)).kind == TK_STR) {
            size_t sl = strlen((*ex.item(0)).text);
            name = cc_strndup((*ex.item(0)).text + 1, sl >= 2 ? sl - 2 : 0);
            quoted = 1;
        } else if (ex.n > 0 && (*ex.item(0)).kind == TK_PUNCT && cc_streq((*ex.item(0)).text, "<")) {
            StrBuf hb;
            int q;
            hb.init();
            for (q = 1; q < ex.n; q++) {
                if ((*ex.item(q)).kind == TK_PUNCT && cc_streq((*ex.item(q)).text, ">"))
                    break;
                hb.append((*ex.item(q)).text);
            }
            name = cc_strdup(hb.cstr());
            hb.free_all();
        }
    }
    if (name == (const char *)0) {
        diag_error(ctx->path, d[0].line, d[0].col, "cannot determine file name for #include");
        return;
    }
    found = 0;
    resolved = (char *)0;
    if (quoted) {
        resolved = pp_path_join(ctx->dir, name);
        if (pp_file_exists(resolved))
            found = 1;
    }
    if (!found) {
        for (i = 0; i < g_inc_dir_count; i++) {
            char *cand = pp_path_join(g_inc_dirs[i], name);
            if (pp_file_exists(cand)) {
                resolved = cand;
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        const char *builtin;
        builtin = g_use_builtin_headers ? builtin_header_lookup(name) : (const char *)0;
        if (builtin != (const char *)0) {
            char *vpath;
            if (g_pp_depth + 1 > PP_MAX_INCLUDE_DEPTH) {
                diag_error(ctx->path, d[0].line, d[0].col, cc_fmt("include nesting too deep at '%s'", name));
                return;
            }
            vpath = cc_fmt("<ccplus>/%s", name);
            g_include_count++;
            pp_process_file(cc_strdup(vpath), builtin, (int)strlen(builtin), out);
            return;
        }
        diag_error(ctx->path, d[0].line, d[0].col, cc_fmt("cannot open include file '%s'", name));
        return;
    }
    depth = g_pp_depth + 1;
    if (depth > PP_MAX_INCLUDE_DEPTH) {
        diag_error(ctx->path, d[0].line, d[0].col, cc_fmt("include nesting too deep at '%s'", resolved));
        return;
    }
    if (pp_is_once(resolved))
        return;
    text = pp_read_file(resolved, &len);
    if (text == (char *)0) {
        diag_error(ctx->path, d[0].line, d[0].col, cc_fmt("cannot read include file '%s'", resolved));
        return;
    }
    g_include_count++;
    pp_process_file(resolved, text, len, out);
}

/* Handle one directive; returns 1 when the directive was a conditional
 * opener/closer that the caller's flow handles, always returns 1. */
static void pp_handle_directive(PpCtx *ctx, Tok *d, int n, TokVec *out) {
    const char *kw;
    int line;
    if (n <= 0)
        return; /* null directive */
    if (d[0].kind != TK_IDENT) {
        if (pp_is_active(ctx))
            diag_error(ctx->path, d[0].line, d[0].col, cc_fmt("invalid preprocessing directive #%s", d[0].text));
        return;
    }
    kw = d[0].text;
    line = d[0].line;

    if (cc_streq(kw, "ifdef") || cc_streq(kw, "ifndef")) {
        int want, defined;
        int is_not = cc_streq(kw, "ifndef");
        if (!pp_is_active(ctx)) {
            pp_cond_push(ctx, 0, line);
            return;
        }
        if (n < 2 || d[1].kind != TK_IDENT) {
            diag_error(ctx->path, line, d[0].col, cc_fmt("#%s expects an identifier", kw));
            pp_cond_push(ctx, 0, line);
            return;
        }
        defined = macro_is_defined(d[1].text);
        want = is_not ? !defined : defined;
        pp_cond_push(ctx, want, line);
        return;
    }
    if (cc_streq(kw, "if")) {
        int ok = 0, val = 0;
        TokVec pre = TokVec();
        TokVec ex = TokVec();
        int i;
        if (!pp_is_active(ctx)) {
            pp_cond_push(ctx, 0, line);
            return;
        }
        pre.init();
        for (i = 1; i < n; i++) {
            if (d[i].kind == TK_IDENT && cc_streq(d[i].text, "defined")) {
                const char *nm;
                int j;
                j = i + 1;
                if (j < n && d[j].kind == TK_PUNCT && cc_streq(d[j].text, "("))
                    j++;
                if (j < n && d[j].kind == TK_IDENT) {
                    nm = d[j].text;
                    j++;
                    if (j < n && d[j].kind == TK_PUNCT && cc_streq(d[j].text, ")"))
                        j++;
                    pre.push(tok_make(TK_NUM, macro_is_defined(nm) ? "1" : "0", d[i].file, d[i].line, d[i].col, 0));
                    i = j - 1;
                    continue;
                }
            }
            pre.push(d[i]);
        }
        ex.init();
        pp_expand_tokens(&pre, &ex);
        {
            PpExpr pe;
            pe.toks = &ex;
            pe.pos = 0;
            pe.ok = 1;
            val = (int)pp_eval_if(&pe, &ok);
            if (!ok)
                diag_error(ctx->path, line, d[0].col, "invalid #if expression");
        }
        pp_cond_push(ctx, val != 0, line);
        return;
    }
    if (cc_streq(kw, "elif")) {
        CondFrame *f;
        if (ctx->ncond == 0) {
            diag_error(ctx->path, line, d[0].col, "#elif without #if");
            return;
        }
        f = &ctx->cond[ctx->ncond - 1];
        if (f->seen_else) {
            diag_error(ctx->path, line, d[0].col, "#elif after #else");
            return;
        }
        if (!f->parent_active || f->any_taken) {
            f->active = 0;
            return;
        }
        {
            int ok = 0, val = 0;
            TokVec pre = TokVec();
        TokVec ex = TokVec();
            int i;
            pre.init();
            for (i = 1; i < n; i++) {
                if (d[i].kind == TK_IDENT && cc_streq(d[i].text, "defined")) {
                    const char *nm;
                    int j;
                    j = i + 1;
                    if (j < n && d[j].kind == TK_PUNCT && cc_streq(d[j].text, "("))
                        j++;
                    if (j < n && d[j].kind == TK_IDENT) {
                        nm = d[j].text;
                        j++;
                        if (j < n && d[j].kind == TK_PUNCT && cc_streq(d[j].text, ")"))
                            j++;
                        pre.push(
                                    tok_make(TK_NUM, macro_is_defined(nm) ? "1" : "0", d[i].file, d[i].line, d[i].col, 0));
                        i = j - 1;
                        continue;
                    }
                }
                pre.push(d[i]);
            }
            ex.init();
            pp_expand_tokens(&pre, &ex);
            {
                PpExpr pe;
                pe.toks = &ex;
                pe.pos = 0;
                pe.ok = 1;
                val = (int)pp_eval_if(&pe, &ok);
                if (!ok)
                    diag_error(ctx->path, line, d[0].col, "invalid #elif expression");
            }
            f->active = val != 0;
            if (f->active)
                f->any_taken = 1;
        }
        return;
    }
    if (cc_streq(kw, "else")) {
        CondFrame *f;
        if (ctx->ncond == 0) {
            diag_error(ctx->path, line, d[0].col, "#else without #if");
            return;
        }
        f = &ctx->cond[ctx->ncond - 1];
        if (f->seen_else)
            diag_error(ctx->path, line, d[0].col, "#else after #else");
        f->seen_else = 1;
        f->active = f->parent_active && !f->any_taken;
        if (f->active)
            f->any_taken = 1;
        return;
    }
    if (cc_streq(kw, "endif")) {
        if (ctx->ncond == 0) {
            diag_error(ctx->path, line, d[0].col, "#endif without #if");
            return;
        }
        ctx->ncond--;
        return;
    }

    if (!pp_is_active(ctx))
        return;

    if (cc_streq(kw, "define")) {
        const char *CPLUS_NULLABLE name;
        int is_func, nparams, variadic, i, body_start;
        char *params[PP_MAX_ARGS];
        TokVec body = TokVec();
        if (n < 2 || d[1].kind != TK_IDENT) {
            diag_error(ctx->path, line, d[0].col, "#define expects a macro name");
            return;
        }
        name = d[1].text;
        is_func = 0;
        nparams = 0;
        variadic = 0;
        body_start = 2;
        if (n >= 3 && d[2].kind == TK_PUNCT && cc_streq(d[2].text, "(") && d[2].line == d[1].line &&
            d[2].col == d[1].col + (int)strlen(name)) {
            is_func = 1;
            i = 3;
            if (i < n && d[i].kind == TK_PUNCT && cc_streq(d[i].text, ")")) {
                i++;
            } else {
                for (;;) {
                    if (i >= n) {
                        diag_error(ctx->path, line, d[0].col, "missing ')' in macro parameter list");
                        return;
                    }
                    if (d[i].kind == TK_PUNCT && cc_streq(d[i].text, "...")) {
                        variadic = 1;
                        i++;
                    } else if (d[i].kind == TK_IDENT) {
                        if (i + 1 < n && d[i + 1].kind == TK_PUNCT && cc_streq(d[i + 1].text, "...")) {
                            /* GNU named variadic: treat as the variadic pack */
                            variadic = 1;
                            i += 2;
                        } else {
                            if (nparams < PP_MAX_ARGS - 1)
                                params[nparams++] = d[i].text;
                            i++;
                        }
                    } else {
                        diag_error(ctx->path, line, d[i].line, "invalid macro parameter list");
                        return;
                    }
                    if (i < n && d[i].kind == TK_PUNCT && cc_streq(d[i].text, ",")) {
                        i++;
                        continue;
                    }
                    if (i < n && d[i].kind == TK_PUNCT && cc_streq(d[i].text, ")")) {
                        i++;
                        break;
                    }
                    diag_error(ctx->path, line, d[i < n ? i : 0].line, "expected ',' or ')' in macro parameter list");
                    return;
                }
            }
            body_start = i;
        }
        body.init();
        for (i = body_start; i < n; i++) {
            if (d[i].kind == TK_NEWLINE || d[i].kind == TK_EOF)
                continue;
            body.push(d[i]);
        }
        macro_define(name, is_func, nparams, params, variadic, &body, d[0].file, line, d[1].col);
        return;
    }
    if (cc_streq(kw, "undef")) {
        if (n < 2 || d[1].kind != TK_IDENT) {
            diag_error(ctx->path, line, d[0].col, "#undef expects a macro name");
            return;
        }
        macro_undef(d[1].text);
        return;
    }
    if (cc_streq(kw, "include")) {
        pp_handle_include(ctx, d, n, out);
        return;
    }
    if (cc_streq(kw, "error") || cc_streq(kw, "warning")) {
        StrBuf mb;
        int i;
        mb.init();
        for (i = 1; i < n; i++) {
            if (mb.size() > 0)
                mb.push(' ');
            mb.append(d[i].text);
        }
        if (cc_streq(kw, "error"))
            diag_error(ctx->path, line, d[0].col, cc_fmt("#error %s", mb.cstr()));
        else
            diag_warn(ctx->path, line, d[0].col, cc_fmt("#warning %s", mb.cstr()));
        mb.free_all();
        return;
    }
    if (cc_streq(kw, "line")) {
        long long v = 0;
        int uns = 0, ok = 0;
        if (n >= 2) {
            cc_parse_int_text(d[1].text, &v, &uns, &ok);
            if (!ok) {
                diag_error(ctx->path, line, d[0].col, "#line expects a positive integer");
                return;
            }
            ctx->line_delta = (int)v - (line + 1);
        }
        return;
    }
    if (cc_streq(kw, "pragma")) {
        if (n >= 2 && d[1].kind == TK_IDENT && cc_streq(d[1].text, "once"))
            pp_mark_once(ctx->path);
        return;
    }
    diag_error(ctx->path, line, d[0].col, cc_fmt("invalid preprocessing directive #%s", kw));
}

/* ------------------------------------------------------------------ */
/* File driver                                                         */
/* ------------------------------------------------------------------ */

static void pp_process_file(const char *path, const char *src, int len, TokVec *out) {
    TokVec toks = TokVec();
    PpCtx ctx;
    int i;
    toks.init();
    g_pp_depth++;
    cc_lex(path, src, len, &toks);
    ctx.path = cc_strdup(path);
    ctx.dir = pp_path_dir(path);
    ctx.ncond = 0;
    ctx.capcond = 0;
    ctx.cond = (CondFrame *)0;
    ctx.line_delta = 0;

    i = 0;
    while (i < toks.n) {
        Tok t = (*toks.item(i));
        if (t.kind == TK_EOF)
            break;
        if (t.kind == TK_NEWLINE) {
            i++;
            continue;
        }
        if (t.bol && t.kind == TK_PUNCT && cc_streq(t.text, "#")) {
            int j;
            Tok *dtoks;
            int dn;
            j = i + 1;
            while (j < toks.n && (*toks.item(j)).kind != TK_NEWLINE && (*toks.item(j)).kind != TK_EOF)
                j++;
            dn = j - (i + 1);
            dtoks = (Tok *)cc_alloc((size_t)(dn + 1) * sizeof(Tok));
            {
                int k;
                for (k = 0; k < dn; k++)
                    dtoks[k] = (*toks.item(i + 1 + k));
            }
            pp_handle_directive(&ctx, dtoks, dn, out);
            i = j;
            if (diag_limit_hit()) {
                /* stop processing this file on hard error budget exhaustion */
                break;
            }
            continue;
        }
        {
            int j;
            TokVec run = TokVec();
            j = i;
            while (j < toks.n && (*toks.item(j)).kind != TK_EOF) {
                Tok tj = (*toks.item(j));
                if (j > i && tj.bol && tj.kind == TK_PUNCT && cc_streq(tj.text, "#"))
                    break;
                j++;
            }
            if (pp_is_active(&ctx)) {
                run.init();
                {
                    int k;
                    for (k = i; k < j; k++) {
                        if ((*toks.item(k)).kind == TK_NEWLINE)
                            continue;
                        run.push((*toks.item(k)));
                    }
                }
                pp_expand_tokens(&run, out);
            }
            i = j;
        }
    }
    if (ctx.ncond > 0) {
        diag_error(ctx.path, ctx.cond[ctx.ncond - 1].line + 1, 1, "unterminated conditional directive");
    }
    g_pp_depth--;
}

/* Preprocess one already loaded source buffer. */
static void pp_preprocess_file(const char *path, const char *src, int len, TokVec *out) {
    pp_process_file(path, src, len, out);
}

/* Number of source lines after preprocessing (count of tokens' max line). */
static void pp_emit_text(TokVec *toks, StrBuf *sb) {
    int i;
    int line_start = 1;
    for (i = 0; i < toks->n; i++) {
        Tok t = (*toks->item(i));
        if (i > 0 && !line_start) {
            Tok p = (*toks->item(i - 1));
            int space = 0;
            if (p.file == t.file && p.line == t.line && p.col >= 0 && t.col >= 0 &&
                p.col + (int)strlen(p.text) < t.col)
                space = 1;
            if (p.line != t.line)
                space = 1;
            else if ((p.kind == TK_IDENT || p.kind == TK_NUM) && (t.kind == TK_IDENT || t.kind == TK_NUM))
                space = 1;
            else if (p.kind == TK_PUNCT && t.kind == TK_PUNCT) {
                char a = p.text[0];
                char b = t.text[0];
                if (cc_streq(p.text, "+") && (cc_streq(t.text, "+") || cc_streq(t.text, "=")))
                    space = 1;
                else if (cc_streq(p.text, "-") && (cc_streq(t.text, "-") || cc_streq(t.text, "=") || cc_streq(t.text, ">")))
                    space = 1;
                else if (cc_streq(p.text, "<") && (cc_streq(t.text, "<") || cc_streq(t.text, "=")))
                    space = 1;
                else if (cc_streq(p.text, ">") && (cc_streq(t.text, ">") || cc_streq(t.text, "=")))
                    space = 1;
                else if ((a == '=' || a == '!' || a == '*' || a == '/' || a == '%' || a == '&' || a == '^' || a == '|' ||
                          a == '<' || a == '>') &&
                         b == '=')
                    space = 1;
                else if (cc_streq(p.text, "#") && cc_streq(t.text, "#"))
                    space = 1;
                else if (cc_streq(p.text, "&") && cc_streq(t.text, "&"))
                    space = 1;
                else if (cc_streq(p.text, "|") && cc_streq(t.text, "|"))
                    space = 1;
            }
            if (p.kind == TK_IDENT && t.kind == TK_STR)
                space = 1;
            if (space)
                sb->push(' ');
        }
        sb->append(t.text);
        line_start = 0;
        if (t.line != (i + 1 < toks->n ? (*toks->item(i + 1)).line : t.line)) {
            sb->push('\n');
            line_start = 1;
        }
    }
    sb->push('\n');
}/* ------------------------------------------------------------------ */
/* Parser                                                              */
/* ------------------------------------------------------------------ */

/* ccplus parser: recursive-descent C11 parser producing the typed AST.
 *
 * Declarations, declarators (including function pointers), initializers,
 * every statement form and the full expression precedence ladder.
 */


/* ------------------------------------------------------------------ */
/* Parse-time scope: typedef names and enumeration constants           */
/* ------------------------------------------------------------------ */

class PEntry {
    char *name;
    int kind; /* 0 typedef, 1 enum constant, 2 ordinary identifier */
    int type_id;
    long long val;
};

class PScope {
    PEntry *entries;
    int n;
    int cap;
    struct PScope *parent;
};




static PScope *pscope_new(PScope *parent) {
    PScope *s = (PScope *)cc_alloc(sizeof(PScope));
    s->entries = (PEntry *)0;
    s->n = 0;
    s->cap = 0;
    s->parent = parent;
    return s;
}

static void pscope_add(PScope *s, const char *name, int kind, int type_id, long long val) {
    PEntry *e;
    if (s->n >= s->cap) {
        int next = s->cap == 0 ? 16 : s->cap * 2;
        PEntry *grown = (PEntry *)cc_alloc((size_t)next * sizeof(PEntry));
        int i;
        for (i = 0; i < s->n; i++)
            grown[i] = s->entries[i];
        s->entries = grown;
        s->cap = next;
    }
    e = &s->entries[s->n];
    e->name = cc_strdup(name);
    e->kind = kind;
    e->type_id = type_id;
    e->val = val;
    s->n++;
}

static PEntry *pscope_lookup(PScope *s, const char *name) {
    int i;
    while (s != (PScope *)0) {
        for (i = s->n - 1; i >= 0; i--) {
            if (cc_streq(s->entries[i].name, name))
                return &s->entries[i];
        }
        s = s->parent;
    }
    return (PEntry *)0;
}

/* ------------------------------------------------------------------ */
/* Token helpers                                                       */
/* ------------------------------------------------------------------ */

static const char *p_tok_desc(Tok *t) {
    if (t->kind == TK_EOF)
        return "end of file";
    return cc_fmt("'%s'", t->text);
}

static int is_type_keyword(const char *s) {
    return cc_streq(s, "void") || cc_streq(s, "char") || cc_streq(s, "short") || cc_streq(s, "int") ||
           cc_streq(s, "long") || cc_streq(s, "float") || cc_streq(s, "double") || cc_streq(s, "signed") ||
           cc_streq(s, "unsigned") || cc_streq(s, "_Bool") || cc_streq(s, "struct") || cc_streq(s, "union") ||
           cc_streq(s, "enum");
}

static int is_qualifier_keyword(const char *s) {
    return cc_streq(s, "const") || cc_streq(s, "volatile") || cc_streq(s, "restrict") || cc_streq(s, "_Atomic");
}

static int is_storage_keyword(const char *s) {
    return cc_streq(s, "typedef") || cc_streq(s, "extern") || cc_streq(s, "static") || cc_streq(s, "auto") ||
           cc_streq(s, "register") || cc_streq(s, "inline") || cc_streq(s, "_Noreturn") ||
           cc_streq(s, "_Thread_local");
}

static int is_function_type(int ty) {
    return g_types.is_func(ty);
}

/* specifier-qualifier-list is a declspec without storage classes. */
class DeclSpec {
    int storage;
    int type_id;
    int is_const;
    int is_volatile;
    int is_restrict;
    int record_node;
    int has_type;
};

class Parser {
    TokVec *toks;
    int pos;
    PScope *scope;
    char *last_params[32];
    int last_nparams;
    int last_variadic;
    int last_has_proto;
    int anon_counter;
    int depth;
    int n_errors_seen;
    Tok * tok_at(int index) {
    if (index < 0)
        index = 0;
    if (index >= this->toks->n)
        index = this->toks->n - 1;
    return &this->toks->items[index];
}

    Tok * pk_at(int ahead) {
    int i = this->pos + ahead;
    if (i >= this->toks->n)
        i = this->toks->n - 1;
    if (i < 0)
        i = 0;
    return &this->toks->items[i];
}

    Tok * pk() {
    return this->pk_at(0);
}

    int at_eof() {
    return this->pk()->kind == TK_EOF;
}

    int pk_is(const char *s) {
    Tok *t = this->pk();
    if (t->kind == TK_PUNCT || t->kind == TK_IDENT)
        return cc_streq(t->text, s);
    return 0;
}

    int pk_is_at(int ahead, const char *s) {
    Tok *t = this->pk_at(ahead);
    if (t->kind == TK_PUNCT || t->kind == TK_IDENT)
        return cc_streq(t->text, s);
    return 0;
}

    int match(const char *s) {
    if (this->pk_is(s)) {
        if (this->pk()->kind != TK_EOF)
            this->pos++;
        return 1;
    }
    return 0;
}

    Tok advance_tok() {
    Tok t = *this->pk();
    if (this->pk()->kind != TK_EOF)
        this->pos++;
    return t;
}

    void p_error(const char *msg) {
    Tok *t = this->pk();
    diag_error(t->file, t->line, t->col, msg);
}

    int expect(const char *s) {
    if (this->match(s))
        return 1;
    {
        Tok *t = this->pk();
        diag_error(t->file, t->line, t->col, cc_fmt("expected '%s' before %s", s, p_tok_desc(t)));
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Forward declarations                                                */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* Type specifier keywords                                             */
/* ------------------------------------------------------------------ */

    int is_typedef_name(Tok *t) {
    PEntry *e;
    if (t->kind != TK_IDENT)
        return 0;
    e = pscope_lookup(this->scope, t->text);
    if (e == (PEntry *)0)
        return 0;
    return e->kind == 0;
}

    int tok_is_decl_start(Tok *t) {
    if (t->kind == TK_IDENT) {
        if (is_type_keyword(t->text) || is_qualifier_keyword(t->text) || is_storage_keyword(t->text))
            return 1;
        if (cc_streq(t->text, "_Alignas") || cc_streq(t->text, "_Static_assert"))
            return 1;
        return this->is_typedef_name(t);
    }
    return 0;
}

    int is_decl_start() {
    return this->tok_is_decl_start(this->pk());
}

/* ------------------------------------------------------------------ */
/* Struct / union / enum specifiers                                    */
/* ------------------------------------------------------------------ */


    int p_declarator_abstract(int ty) {
    char *CPLUS_NULLABLE name = (char *)0;
    return this->p_declarator(ty, &name);
}

    void parse_declspec(DeclSpec *ds) {
    int n_void = 0, n_char = 0, n_short = 0, n_int = 0, n_long = 0, n_float = 0, n_double = 0;
    int n_signed = 0, n_unsigned = 0, n_bool = 0, n_complex = 0;
    int base_type = 0;
    int got_typedef_name = 0;
    ds->storage = 0;
    ds->is_const = 0;
    ds->is_volatile = 0;
    ds->is_restrict = 0;
    ds->record_node = -1;
    ds->has_type = 0;

    for (;;) {
        Tok *t = this->pk();
        if (t->kind == TK_IDENT) {
            if (cc_streq(t->text, "typedef")) {
                ds->storage |= SC_TYPEDEF;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "extern")) {
                ds->storage |= SC_EXTERN;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "static")) {
                ds->storage |= SC_STATIC;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "auto")) {
                ds->storage |= SC_AUTO;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "register")) {
                ds->storage |= SC_REGISTER;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "inline")) {
                ds->storage |= SC_INLINE;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "_Noreturn")) {
                ds->storage |= SC_NORETURN;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "_Thread_local")) {
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "const")) {
                ds->is_const = 1;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "volatile")) {
                ds->is_volatile = 1;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "restrict") || cc_streq(t->text, "_Atomic")) {
                if (cc_streq(t->text, "restrict"))
                    ds->is_restrict = 1;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "void")) {
                n_void++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "char")) {
                n_char++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "short")) {
                n_short++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "int")) {
                n_int++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "long")) {
                n_long++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "float")) {
                n_float++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "double")) {
                n_double++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "signed") || cc_streq(t->text, "__signed__")) {
                n_signed++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "unsigned")) {
                n_unsigned++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "_Bool")) {
                n_bool++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "_Complex")) {
                n_complex++;
                this->pos++;
                continue;
            }
            if (cc_streq(t->text, "struct") || cc_streq(t->text, "union")) {
                int is_union = cc_streq(t->text, "union");
                int rid;
                int node_id = -1;
                this->pos++;
                rid = this->parse_struct_spec(is_union, &node_id);
                if (rid >= 0) {
                    base_type = is_union ? g_types.union_type(rid) : g_types.struct_type(rid);
                    ds->has_type = 1;
                }
                if (node_id >= 0)
                    ds->record_node = node_id;
                continue;
            }
            if (cc_streq(t->text, "enum")) {
                int node_id = -1;
                this->pos++;
                {
                    int rid = this->parse_enum_spec(&node_id);
                    if (rid >= 0) {
                        base_type = g_types.enum_type(rid);
                        ds->has_type = 1;
                    }
                }
                if (node_id >= 0)
                    ds->record_node = node_id;
                continue;
            }
        }
        if (t->kind == TK_IDENT && base_type == 0 && !n_void && !n_char && !n_short && !n_int && !n_long &&
            !n_float && !n_double && !n_signed && !n_unsigned && !n_bool && !got_typedef_name) {
            PEntry *e = pscope_lookup(this->scope, t->text);
            if (e != (PEntry *)0 && e->kind == 0) {
                base_type = e->type_id;
                got_typedef_name = 1;
                ds->has_type = 1;
                this->pos++;
                continue;
            }
        }
        if (t->kind == TK_IDENT && cc_streq(t->text, "_Alignas")) {
            this->pos++;
            if (this->match("(")) {
                if (this->is_decl_start()) {
                    this->parse_type_name((char **)0);
                } else {
                    this->parse_expr();
                }
                this->expect(")");
            }
            continue;
        }
        break;
    }

    if (base_type == 0) {
        if (n_void)
            base_type = TY_VOID;
        else if (n_bool)
            base_type = TY_BOOL;
        else if (n_float)
            base_type = TY_FLOAT;
        else if (n_double)
            base_type = n_long > 0 ? TY_LDOUBLE : TY_DOUBLE;
        else if (n_char)
            base_type = n_unsigned > 0 ? TY_UCHAR : (n_signed > 0 ? TY_SCHAR : TY_CHAR);
        else if (n_short)
            base_type = n_unsigned > 0 ? TY_USHORT : TY_SHORT;
        else if (n_long >= 2)
            base_type = n_unsigned > 0 ? TY_ULLONG : TY_LLONG;
        else if (n_long == 1)
            base_type = n_unsigned > 0 ? TY_ULONG : TY_LONG;
        else if (n_int || n_signed || n_unsigned)
            base_type = n_unsigned > 0 ? TY_UINT : TY_INT;
    }
    if (n_complex > 0)
        diag_error(this->pk()->file, this->pk()->line, this->pk()->col, "_Complex is not supported by ccplus");

    if (base_type == 0) {
        if (ds->storage == 0 && !ds->is_const && !ds->is_volatile && !ds->is_restrict) {
            Tok *t = this->pk();
            diag_error(t->file, t->line, t->col, cc_fmt("expected a type specifier before %s", p_tok_desc(t)));
        } else {
            Tok *t = this->pk();
            diag_error(t->file, t->line, t->col, cc_fmt("missing type specifier before %s", p_tok_desc(t)));
        }
        base_type = TY_INT;
    }
    if (ds->is_const || ds->is_volatile || ds->is_restrict)
        base_type = g_types.with_qual(base_type, ds->is_const, ds->is_volatile, ds->is_restrict);
    ds->type_id = base_type;
    ds->has_type = 1;
}

/* ------------------------------------------------------------------ */
/* Declarators                                                         */
/* ------------------------------------------------------------------ */


    int p_pointer_part(int ty) {
    while (this->pk_is("*")) {
        int is_const = 0, is_vol = 0, is_res = 0;
        this->pos++;
        while (this->pk_is("const") || this->pk_is("volatile") || this->pk_is("restrict") || this->pk_is("_Atomic")) {
            if (this->pk_is("const"))
                is_const = 1;
            else if (this->pk_is("volatile"))
                is_vol = 1;
            else if (this->pk_is("restrict"))
                is_res = 1;
            this->pos++;
        }
        ty = g_types.ptr(ty);
        if (is_const || is_vol || is_res)
            ty = g_types.with_qual(ty, is_const, is_vol, is_res);
    }
    return ty;
}

/* Parse a declarator; returns the resulting type id and sets *out_name. */
    int p_declarator(int ty, char **CPLUS_NULLABLE out_name) {
    ty = this->p_pointer_part(ty);
    if (this->pk_is("(")) {
        int save;
        int inner_ty;
        int result;
        save = this->pos;
        this->pos++;
        if (!this->is_decl_start() && !this->pk_is("*") && !this->pk_is("(") && !this->pk_is(")")) {
            /* parameter list of an abstract function declarator: not a nested declarator */
            this->pos = save;
        } else {
            if (this->pk_is(")")) {
                /* "( )" abstract function declarator, e.g. int f(void) is handled below;
                 * here "()" means a function type with no prototype */
                this->pos = save;
            } else {
                char *CPLUS_NULLABLE dummy = (char *)0;
                this->p_declarator(TY_INT, &dummy);
                if (this->pk_is(")")) {
                    int after_suffix;
                    this->pos++;
                    ty = this->p_type_suffix(ty);
                    after_suffix = this->pos;
                    this->pos = save + 1;
                    inner_ty = this->p_declarator(ty, out_name);
                    if (this->pk_is(")"))
                        this->pos++;
                    this->pos = after_suffix;
                    result = inner_ty;
                    return result;
                }
                /* Not a nested declarator (e.g. a parameter list): rewind. */
                this->pos = save;
            }
        }
    }
    if (this->pk()->kind == TK_IDENT && !is_type_keyword(this->pk()->text)) {
        *out_name = cc_strdup(this->pk()->text);
        this->pos++;
    } else {
        *out_name = (char *)0;
    }
    ty = this->p_type_suffix(ty);
    return ty;
}

    int p_type_suffix(int ty) {
    if (this->pk_is("[")) {
        int len;
        int save;
        this->pos++;
        while (this->pk_is("static") || this->pk_is("const") || this->pk_is("volatile") || this->pk_is("restrict"))
            this->pos++;
        if (this->pk_is("]")) {
            this->pos++;
            return g_types.array(this->p_type_suffix(ty), -1);
        }
        save = this->pos;
        {
            int e = this->parse_assign();
            int ok = 0;
            long long v = 0;
            v = this->p_const_eval(e, &ok);
            if (!ok) {
                diag_error(this->tok_at(save)->file, this->tok_at(save)->line, this->tok_at(save)->col,
                           "array size must be an integer constant expression");
                v = -1;
            } else if (v < 0) {
                diag_error(this->tok_at(save)->file, this->tok_at(save)->line, this->tok_at(save)->col,
                           "array size must be non-negative");
                v = -1;
            }
            len = (int)v;
        }
        this->expect("]");
        return g_types.array(this->p_type_suffix(ty), len);
    }
    if (this->pk_is("(")) {
        int params[64];
        int nparams = 0;
        int variadic = 0;
        int has_proto = 1;
        int i;
        int ft;
        char *names[64];
        for (i = 0; i < 64; i++)
            names[i] = (char *)0;
        this->pos++;
        if (this->pk_is(")")) {
            this->pos++;
            for (i = 0; i < 32; i++)
                this->last_params[i] = (char *)0;
            this->last_nparams = 0;
            this->last_variadic = 0;
            this->last_has_proto = 0;
            return g_types.func(this->p_type_suffix(ty), params, 0, 0, 0);
        }
        if (this->pk_is("void") && this->pk_is_at(1, ")")) {
            this->pos += 2;
            for (i = 0; i < 32; i++)
                this->last_params[i] = (char *)0;
            this->last_nparams = 0;
            this->last_variadic = 0;
            this->last_has_proto = 1;
            return g_types.func(this->p_type_suffix(ty), params, 0, 0, 1);
        }
        for (;;) {
            if (this->pk_is("...")) {
                variadic = 1;
                this->pos++;
                break;
            }
            {
                DeclSpec pds;
                char *CPLUS_NULLABLE pname = (char *)0;
                int pty;
                this->parse_declspec(&pds);
                pty = this->p_declarator(pds.type_id, &pname);
                /* arrays in parameters decay to pointers */
                if (g_types.is_array(pty))
                    pty = g_types.decay(pty);
                if (g_types.is_func(pty))
                    pty = g_types.decay(pty);
                if (nparams < 64) {
                    params[nparams] = pty;
                    names[nparams] = pname;
                    nparams++;
                }
            }
            if (this->match(","))
                continue;
            break;
        }
        this->expect(")");
        for (i = 0; i < 32; i++)
            this->last_params[i] = i < nparams ? names[i] : (char *)0;
        this->last_variadic = variadic;
        this->last_nparams = nparams;
        this->last_has_proto = has_proto;
        ft = g_types.func(this->p_type_suffix(ty), params, nparams, variadic, has_proto);
        return ft;
    }
    return ty;
}

/* Parse a type-name (for casts, sizeof, compound literals). */
    int parse_type_name(char **CPLUS_NULLABLE out_name) {
    DeclSpec ds;
    char *CPLUS_NULLABLE name = (char *)0;
    int ty;
    this->parse_declspec(&ds);
    ty = this->p_declarator(ds.type_id, &name);
    if (out_name != (char **)0)
        *out_name = name;
    return ty;
}

/* ------------------------------------------------------------------ */
/* Constant expressions                                                */
/* ------------------------------------------------------------------ */

    long long p_const_eval(int nid, int *ok) {
    Node *n = g_nodes.get(nid);
    *ok = 1;
    if (n == (Node *)0) {
        *ok = 0;
        return 0;
    }
    switch (n->kind) {
    case ND_INT:
    case ND_CHAR:
        return n->ival;
    case ND_FLOAT:
        *ok = 0;
        return 0;
    case ND_IDENT: {
        PEntry *e = pscope_lookup(this->scope, n->name);
        if (e != (PEntry *)0 && e->kind == 1)
            return e->val;
        *ok = 0;
        return 0;
    }
    case ND_UNARY: {
        int k = 1;
        long long v = this->p_const_eval(n->a, &k);
        if (!k) {
            *ok = 0;
            return 0;
        }
        if (cc_streq(n->name, "-"))
            return -v;
        if (cc_streq(n->name, "+"))
            return v;
        if (cc_streq(n->name, "~"))
            return ~v;
        if (cc_streq(n->name, "!"))
            return !v;
        *ok = 0;
        return 0;
    }
    case ND_BINARY: {
        int ka = 1, kb = 1;
        long long a = this->p_const_eval(n->a, &ka);
        long long b = this->p_const_eval(n->b, &kb);
        const char *op = n->name;
        if (!ka || !kb) {
            *ok = 0;
            return 0;
        }
        if (cc_streq(op, "+"))
            return a + b;
        if (cc_streq(op, "-"))
            return a - b;
        if (cc_streq(op, "*"))
            return a * b;
        if (cc_streq(op, "/")) {
            if (b == 0) {
                *ok = 0;
                return 0;
            }
            return a / b;
        }
        if (cc_streq(op, "%")) {
            if (b == 0) {
                *ok = 0;
                return 0;
            }
            return a % b;
        }
        if (cc_streq(op, "<<"))
            return a << (b & 63);
        if (cc_streq(op, ">>"))
            return a >> (b & 63);
        if (cc_streq(op, "<"))
            return a < b;
        if (cc_streq(op, ">"))
            return a > b;
        if (cc_streq(op, "<="))
            return a <= b;
        if (cc_streq(op, ">="))
            return a >= b;
        if (cc_streq(op, "=="))
            return a == b;
        if (cc_streq(op, "!="))
            return a != b;
        if (cc_streq(op, "&"))
            return a & b;
        if (cc_streq(op, "^"))
            return a ^ b;
        if (cc_streq(op, "|"))
            return a | b;
        if (cc_streq(op, "&&"))
            return a && b;
        if (cc_streq(op, "||"))
            return a || b;
        *ok = 0;
        return 0;
    }
    case ND_COND: {
        int k = 1;
        long long c = this->p_const_eval(n->a, &k);
        if (!k) {
            *ok = 0;
            return 0;
        }
        return c ? this->p_const_eval(n->b, ok) : this->p_const_eval(n->c, ok);
    }
    case ND_CAST: {
        long long v = this->p_const_eval(n->a, ok);
        if (!*ok)
            return 0;
        if (g_types.is_integer(n->type_id))
            return v;
        if (g_types.is_float(n->type_id))
            return v;
        *ok = 0;
        return 0;
    }
    case ND_SIZEOF_TYPE:
        return (long long)g_types.size(n->type_id);
    case ND_SIZEOF_EXPR: {
        int t = g_nodes.get(n->a) != (Node *)0 ? g_nodes.get(n->a)->type_id : 0;
        (void)t;
        *ok = 0;
        return 0;
    }
    case ND_ALIGNOF:
        return 4;
    default:
        *ok = 0;
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* Struct / union / enum                                               */
/* ------------------------------------------------------------------ */

    void p_record_enum_const(const char *name, long long val) {
    pscope_add(this->scope, name, 1, TY_INT, val);
}

    int parse_struct_spec(int is_union, int *out_node) {
    char *CPLUS_NULLABLE tag = (char *)0;
    int rid = -1;
    int node_id;
    Node *sn;
    int i;
    if (out_node != (int *)0)
        *out_node = -1;
    if (this->pk()->kind == TK_IDENT && !is_type_keyword(this->pk()->text)) {
        tag = cc_strdup(this->pk()->text);
        this->pos++;
        for (i = 0; i < g_recs.count(); i++) {
            Record *r = g_recs.get(i);
            if (r->kind == (is_union ? REC_UNION : REC_STRUCT) && r->tag != (char *)0 && cc_streq(r->tag, tag)) {
                rid = i;
                break;
            }
        }
    }
    if (!this->pk_is("{")) {
        if (rid < 0)
            rid = g_recs.new_record(is_union ? REC_UNION : REC_STRUCT, tag, -1);
        return rid;
    }
    if (rid < 0)
        rid = g_recs.new_record(is_union ? REC_UNION : REC_STRUCT, tag, -1);
    {
        Tok *t = this->pk();
        sn = g_nodes.new_node(ND_STRUCT, t);
        node_id = g_nodes.id_of(sn);
        if (out_node != (int *)0)
            *out_node = node_id;
        sn->n1 = is_union ? 1 : 0;
        if (tag != (char *)0)
            sn->set_name(tag);
        this->pos++; /* '{' */
        while (!this->pk_is("}") && !this->at_eof()) {
            if (this->match(";")) {
                if (g_recs.get(rid)->nfields > 0 || 1)
                    diag_warn(this->pk()->file, this->pk()->line, this->pk()->col, "extra ';' inside struct");
                continue;
            }
            if (this->pk_is("_Static_assert")) {
                /* evaluate and skip */
                int save_err = g_diags.error_total();
                this->pos++;
                this->expect("(");
                {
                    int e = this->parse_assign();
                    int ok = 0;
                    long long v = this->p_const_eval(e, &ok);
                    if (ok && v == 0)
                        diag_error(this->pk()->file, this->pk()->line, this->pk()->col, "static assertion failed");
                }
                while (!this->pk_is(")") && !this->at_eof())
                    this->pos++;
                this->match(")");
                this->expect(";");
                (void)save_err;
                continue;
            }
            {
                DeclSpec fds;
                int progress_guard = this->pos;
                this->parse_declspec(&fds);
                if (fds.record_node >= 0)
                    sn->push(fds.record_node);
                if (this->pk_is(";")) {
                    /* anonymous struct/union member */
                    this->pos++;
                    g_recs.add_field(rid, (const char *)0, fds.type_id, -1, -1);
                    continue;
                }
                for (;;) {
                    char *CPLUS_NULLABLE fname = (char *)0;
                    int fty;
                    int bitw = -1;
                    int fidx;
                    fty = this->p_declarator(fds.type_id, &fname);
                    if (this->match(":")) {
                        int e = this->parse_cond();
                        int ok = 0;
                        long long v = this->p_const_eval(e, &ok);
                        if (!ok) {
                            diag_error(this->pk()->file, this->pk()->line, this->pk()->col, "bit-field width must be a constant");
                        }
                        bitw = ok ? (int)v : 0;
                    }
                    fidx = g_recs.get(rid)->nfields;
                    g_recs.add_field(rid, fname, fty, bitw, -1);
                    {
                        Tok *ft = this->pk();
                        Node *fn = g_nodes.new_node(ND_FIELD, ft);
                        fn->type_id = fty;
                        if (fname != (char *)0)
                            fn->set_name(fname);
                        fn->n1 = bitw;
                        sn->push(g_nodes.id_of(fn));
                    }
                    (void)fidx;
                    if (this->match(","))
                        continue;
                    break;
                }
                this->expect(";");
                if (this->pos == progress_guard) {
                    this->pos++;
                }
            }
        }
        this->expect("}");
        g_recs.get(rid)->complete = 1;
        g_recs.get(rid)->node = node_id;
        /* compute layout (used for sizeof / diagnostics) */
        {
            Record *r = g_recs.get(rid);
            int off = 0;
            int max_align = 1;
            for (i = 0; i < r->nfields; i++) {
                int sz = g_types.size(r->fields[i].type_id);
                int al = sz > 8 ? 8 : (sz > 0 ? sz : 1);
                if (al > max_align)
                    max_align = al;
                if (is_union) {
                    if (sz > r->size)
                        r->size = sz;
                } else {
                    if (al > 1 && off % al != 0)
                        off += al - (off % al);
                    off += sz;
                }
            }
            if (!is_union) {
                if (max_align > 1 && off % max_align != 0)
                    off += max_align - (off % max_align);
                r->size = off;
            }
            r->align = max_align;
        }
        sn->n2 = 1;
        sn->type_id = is_union ? g_types.union_type(rid) : g_types.struct_type(rid);
        sn->n3 = rid;
        return rid;
    }
}

    int parse_enum_spec(int *out_node) {
    char *CPLUS_NULLABLE tag = (char *)0;
    int rid = -1;
    int i;
    Node *en;
    long long next_val = 0;
    if (out_node != (int *)0)
        *out_node = -1;
    if (this->pk()->kind == TK_IDENT && !is_type_keyword(this->pk()->text)) {
        tag = cc_strdup(this->pk()->text);
        this->pos++;
        for (i = 0; i < g_recs.count(); i++) {
            Record *r = g_recs.get(i);
            if (r->kind == REC_ENUM && r->tag != (char *)0 && cc_streq(r->tag, tag)) {
                rid = i;
                break;
            }
        }
    }
    if (!this->pk_is("{")) {
        if (rid < 0)
            rid = g_recs.new_record(REC_ENUM, tag, -1);
        return rid;
    }
    if (rid < 0)
        rid = g_recs.new_record(REC_ENUM, tag, -1);
    en = g_nodes.new_node(ND_ENUM, this->pk());
    if (out_node != (int *)0)
        *out_node = g_nodes.id_of(en);
    if (tag != (char *)0)
        en->set_name(tag);
    this->pos++; /* '{' */
    while (!this->pk_is("}") && !this->at_eof()) {
        Tok *nt;
        char *name;
        long long val;
        Node *ev;
        if (this->pk()->kind != TK_IDENT) {
            this->p_error(cc_fmt("expected enumerator name before %s", p_tok_desc(this->pk())));
            break;
        }
        nt = this->pk();
        name = cc_strdup(nt->text);
        this->pos++;
        if (this->match("=")) {
            int e = this->parse_cond();
            int ok = 0;
            val = this->p_const_eval(e, &ok);
            if (!ok) {
                diag_error(nt->file, nt->line, nt->col, cc_fmt("enumerator value for '%s' is not a constant", name));
                val = next_val;
            }
        } else {
            val = next_val;
        }
        next_val = val + 1;
        this->p_record_enum_const(name, val);
        ev = g_nodes.new_node(ND_ENUMERATOR, nt);
        ev->set_name(name);
        ev->ival = val;
        ev->type_id = TY_INT;
        en->push(g_nodes.id_of(ev));
        if (!this->match(","))
            break;
    }
    this->expect("}");
    g_recs.get(rid)->complete = 1;
    return rid;
}

/* ------------------------------------------------------------------ */
/* Initializers                                                        */
/* ------------------------------------------------------------------ */

    int parse_initializer() {
    if (this->pk_is("{")) {
        Tok *t = this->pk();
        Node *il = g_nodes.new_node(ND_INIT_LIST, t);
        this->pos++;
        while (!this->pk_is("}") && !this->at_eof()) {
            Node *item;
            int guard = this->pos;
            item = g_nodes.new_node(ND_INIT_ITEM, this->pk());
            /* designators */
            while (this->pk_is(".") || this->pk_is("[")) {
                if (this->match(".")) {
                    Tok *ft = this->pk();
                    if (ft->kind == TK_IDENT) {
                        Node *dg = g_nodes.new_node(ND_DESIG, ft);
                        dg->n1 = 0;
                        dg->set_name(ft->text);
                        this->pos++;
                        item->push(g_nodes.id_of(dg));
                    } else {
                        this->p_error("expected field name in designator");
                        break;
                    }
                } else {
                    this->pos++;
                    {
                        int e = this->parse_cond();
                        Node *dg = g_nodes.new_node(ND_DESIG, this->pk());
                        dg->n1 = 1;
                        dg->a = e;
                        item->push(g_nodes.id_of(dg));
                    }
                    this->expect("]");
                }
            }
            if (this->pk_is(".") || this->pk_is("[") || this->match("=")) {
                item->a = this->parse_initializer();
            } else {
                item->a = this->parse_initializer();
            }
            il->push(g_nodes.id_of(item));
            if (!this->match(","))
                break;
            if (this->pos == guard) {
                this->pos++;
            }
        }
        this->expect("}");
        return g_nodes.id_of(il);
    }
    return this->parse_assign();
}

/* ------------------------------------------------------------------ */
/* Expressions                                                         */
/* ------------------------------------------------------------------ */

    int new_binary(const char *op, int lhs, int rhs, const Tok *t) {
    Node *n = g_nodes.new_node(ND_BINARY, t);
    n->set_name(op);
    n->a = lhs;
    n->b = rhs;
    return g_nodes.id_of(n);
}

    int parse_primary() {
    Tok *t = this->pk();
    if (t->kind == TK_NUM) {
        const char *s = t->text;
        int is_float = 0;
        int i;
        for (i = 0; s[i] != '\0'; i++) {
            if (s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == 'p' || s[i] == 'P')
                is_float = 1;
        }
        /* hex integer constants may contain 'e'/'E' as a digit */
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            int has_p = 0, has_dot = 0;
            for (i = 0; s[i] != '\0'; i++) {
                if (s[i] == 'p' || s[i] == 'P')
                    has_p = 1;
                if (s[i] == '.')
                    has_dot = 1;
            }
            is_float = has_p || has_dot;
        }
        if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B'))
            is_float = 0;
        this->pos++;
        if (is_float) {
            Node *n = g_nodes.new_node(ND_FLOAT, t);
            n->fval = strtod(s, (char **)0);
            return g_nodes.id_of(n);
        }
        {
            long long v = 0;
            int uns = 0, ok = 0;
            Node *n;
            cc_parse_int_text(s, &v, &uns, &ok);
            if (!ok) {
                diag_error(t->file, t->line, t->col, cc_fmt("invalid integer constant '%s'", s));
                v = 0;
            }
            n = g_nodes.new_node(ND_INT, t);
            n->ival = v;
            n->n1 = uns;
            n->type_id = uns ? TY_ULLONG : TY_LONG;
            return g_nodes.id_of(n);
        }
    }
    if (t->kind == TK_CHAR) {
        int val;
        int i;
        const char *s = t->text;
        size_t len = strlen(s);
        this->pos++;
        val = 0;
        i = 1;
        while (i < (int)len - 1) {
            int c;
            if (s[i] == '\\' && i + 1 < (int)len - 1) {
                char e = s[i + 1];
                if (e == 'n')
                    c = '\n';
                else if (e == 't')
                    c = '\t';
                else if (e == 'r')
                    c = '\r';
                else if (e == '0')
                    c = 0;
                else if (e == '\\')
                    c = '\\';
                else if (e == '\'')
                    c = '\'';
                else if (e == '"')
                    c = '"';
                else if (e == 'a')
                    c = '\a';
                else if (e == 'b')
                    c = '\b';
                else if (e == 'f')
                    c = '\f';
                else if (e == 'v')
                    c = '\v';
                else if (e == '?')
                    c = '?';
                else if (e == 'x') {
                    int v = 0, j = i + 2;
                    while (j < (int)len - 1 && cc_is_xdigit(s[j])) {
                        int c2 = s[j];
                        int d = (c2 >= '0' && c2 <= '9') ? c2 - '0' : ((c2 >= 'a' && c2 <= 'f') ? c2 - 'a' + 10 : c2 - 'A' + 10);
                        v = v * 16 + d;
                        j++;
                    }
                    c = v;
                    i = j - 2;
                } else if (e >= '0' && e <= '7') {
                    int v = 0, j = i + 1, k = 0;
                    while (j < (int)len - 1 && s[j] >= '0' && s[j] <= '7' && k < 3) {
                        v = v * 8 + (s[j] - '0');
                        j++;
                        k++;
                    }
                    c = v;
                    i = j - 2;
                } else {
                    c = e;
                }
                i += 2;
            } else {
                c = (unsigned char)s[i];
                i++;
            }
            val = (val << 8) | (c & 0xff);
        }
        {
            Node *n = g_nodes.new_node(ND_CHAR, t);
            n->ival = val;
            n->type_id = TY_INT;
            return g_nodes.id_of(n);
        }
    }
    if (t->kind == TK_STR) {
        StrBuf sb;
        Node *n;
        sb.init();
        while (this->pk()->kind == TK_STR) {
            const char *s = this->pk()->text;
            size_t len = strlen(s);
            sb.append_n(s + 1, (int)(len >= 2 ? len - 2 : 0));
            this->pos++;
        }
        n = g_nodes.new_node(ND_STRING, t);
        n->name = cc_strdup(sb.cstr());
        sb.free_all();
        return g_nodes.id_of(n);
    }
    if (t->kind == TK_IDENT && !is_type_keyword(t->text)) {
        Node *n;
        if (cc_streq(t->text, "sizeof"))
            return this->parse_unary();
        if (cc_streq(t->text, "_Alignof"))
            return this->parse_unary();
        this->pos++;
        n = g_nodes.new_node(ND_IDENT, t);
        n->set_name(t->text);
        return g_nodes.id_of(n);
    }
    if (this->pk_is("(")) {
        int e;
        this->pos++;
        e = this->parse_expr();
        this->expect(")");
        return e;
    }
    this->p_error(cc_fmt("expected expression before %s", p_tok_desc(t)));
    if (!this->at_eof())
        this->pos++;
    {
        Node *n = g_nodes.new_node(ND_NOP, t);
        return g_nodes.id_of(n);
    }
}

    int parse_postfix() {
    int e = this->parse_primary();
    for (;;) {
        Tok *t = this->pk();
        if (this->pk_is("[")) {
            Node *n;
            int idx;
            this->pos++;
            idx = this->parse_expr();
            this->expect("]");
            n = g_nodes.new_node(ND_INDEX, t);
            n->a = e;
            n->b = idx;
            e = g_nodes.id_of(n);
            continue;
        }
        if (this->pk_is("(")) {
            Node *n = g_nodes.new_node(ND_CALL, t);
            this->pos++;
            n->a = e;
            if (!this->pk_is(")")) {
                for (;;) {
                    int a = this->parse_assign();
                    n->push(a);
                    if (this->match(","))
                        continue;
                    break;
                }
            }
            this->expect(")");
            e = g_nodes.id_of(n);
            continue;
        }
        if (this->pk_is(".") || this->pk_is("->")) {
            int arrow = this->pk_is("->");
            Node *n;
            Tok *ft;
            this->pos++;
            ft = this->pk();
            n = g_nodes.new_node(ND_MEMBER, t);
            n->n1 = arrow;
            n->a = e;
            if (ft->kind == TK_IDENT) {
                n->set_name(ft->text);
                this->pos++;
            } else {
                this->p_error("expected member name");
            }
            e = g_nodes.id_of(n);
            continue;
        }
        if (this->pk_is("++") || this->pk_is("--")) {
            Node *n = g_nodes.new_node(ND_UNARY, t);
            n->set_name(cc_streq(t->text, "++") ? "post++" : "post--");
            n->a = e;
            this->pos++;
            e = g_nodes.id_of(n);
            continue;
        }
        break;
    }
    return e;
}

    int parse_unary() {
    Tok *t = this->pk();
    if (t->kind == TK_IDENT && cc_streq(t->text, "sizeof")) {
        int save;
        this->pos++;
        if (this->pk_is("(") && (this->tok_is_decl_start(this->pk_at(1)) || this->pk_is_at(1, ")"))) {
            /* could be sizeof(type) or sizeof(expr): try type first */
            save = this->pos;
            this->pos++;
            if (this->pk_is(")")) {
                this->p_error("expected type name in sizeof");
                this->pos++;
                return g_nodes.id_of(g_nodes.new_node(ND_SIZEOF_TYPE, t));
            }
            {
                int ty = this->parse_type_name((char **)0);
                if (this->pk_is(")")) {
                    Node *n;
                    this->pos++;
                    n = g_nodes.new_node(ND_SIZEOF_TYPE, t);
                    n->type_id = ty;
                    return g_nodes.id_of(n);
                }
                this->pos = save;
            }
        }
        {
            int e = this->parse_unary();
            Node *n = g_nodes.new_node(ND_SIZEOF_EXPR, t);
            n->a = e;
            return g_nodes.id_of(n);
        }
    }
    if (t->kind == TK_IDENT && cc_streq(t->text, "_Alignof")) {
        this->pos++;
        if (this->expect("(")) {
            int ty = this->parse_type_name((char **)0);
            Node *n;
            this->expect(")");
            n = g_nodes.new_node(ND_ALIGNOF, t);
            n->type_id = ty;
            return g_nodes.id_of(n);
        }
        return g_nodes.id_of(g_nodes.new_node(ND_ALIGNOF, t));
    }
    if (this->pk_is("++") || this->pk_is("--")) {
        Node *n = g_nodes.new_node(ND_UNARY, t);
        n->set_name(cc_streq(t->text, "++") ? "pre++" : "pre--");
        this->pos++;
        n->a = this->parse_unary();
        return g_nodes.id_of(n);
    }
    if (this->pk_is("&") || this->pk_is("*") || this->pk_is("+") || this->pk_is("-") || this->pk_is("~") || this->pk_is("!")) {
        Node *n = g_nodes.new_node(ND_UNARY, t);
        n->set_name(t->text);
        this->pos++;
        n->a = this->parse_cast();
        return g_nodes.id_of(n);
    }
    return this->parse_postfix();
}

    int parse_cast() {
    if (this->pk_is("(")) {
        int save = this->pos;
        if (this->tok_is_decl_start(this->pk_at(1))) {
            this->pos++;
            {
                int ty = this->parse_type_name((char **)0);
                if (this->pk_is(")") && !this->pk_is_at(1, "{")) {
                    Tok *t = this->tok_at(save);
                    int e;
                    Node *n;
                    this->pos++;
                    e = this->parse_cast();
                    n = g_nodes.new_node(ND_CAST, t);
                    n->type_id = ty;
                    n->a = e;
                    return g_nodes.id_of(n);
                }
                if (this->pk_is(")") && this->pk_is_at(1, "{")) {
                    /* compound literal: (type){ init } */
                    Tok *t = this->tok_at(save);
                    Node *n;
                    this->pos++;
                    n = g_nodes.new_node(ND_COMPOUND_LIT, t);
                    n->type_id = ty;
                    n->a = this->parse_initializer();
                    return g_nodes.id_of(n);
                }
            }
            this->pos = save;
        }
    }
    return this->parse_unary();
}

    int parse_mul() {
    int e = this->parse_cast();
    while (this->pk_is("*") || this->pk_is("/") || this->pk_is("%")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_cast();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_add() {
    int e = this->parse_mul();
    while (this->pk_is("+") || this->pk_is("-")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_mul();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_shift() {
    int e = this->parse_add();
    while (this->pk_is("<<") || this->pk_is(">>")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_add();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_rel() {
    int e = this->parse_shift();
    while (this->pk_is("<") || this->pk_is(">") || this->pk_is("<=") || this->pk_is(">=")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_shift();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_eq() {
    int e = this->parse_rel();
    while (this->pk_is("==") || this->pk_is("!=")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_rel();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_bitand() {
    int e = this->parse_eq();
    while (this->pk_is("&")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_eq();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_bitxor() {
    int e = this->parse_bitand();
    while (this->pk_is("^")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_bitand();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_bitor() {
    int e = this->parse_bitxor();
    while (this->pk_is("|")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_bitxor();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_logand() {
    int e = this->parse_bitor();
    while (this->pk_is("&&")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_bitor();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_logor() {
    int e = this->parse_logand();
    while (this->pk_is("||")) {
        Tok *t = this->pk();
        int r;
        this->pos++;
        r = this->parse_logand();
        e = this->new_binary(t->text, e, r, t);
    }
    return e;
}

    int parse_cond() {
    int e = this->parse_logor();
    if (this->pk_is("?")) {
        Tok *t = this->pk();
        Node *n;
        this->pos++;
        n = g_nodes.new_node(ND_COND, t);
        n->a = e;
        n->b = this->parse_expr();
        this->expect(":");
        n->c = this->parse_cond();
        return g_nodes.id_of(n);
    }
    return e;
}

    int parse_assign() {
    int e = this->parse_cond();
    if (this->pk_is("=") || this->pk_is("+=") || this->pk_is("-=") || this->pk_is("*=") || this->pk_is("/=") || this->pk_is("%=") ||
        this->pk_is("<<=") || this->pk_is(">>=") || this->pk_is("&=") || this->pk_is("^=") || this->pk_is("|=")) {
        Tok *t = this->pk();
        Node *n;
        this->pos++;
        n = g_nodes.new_node(ND_ASSIGN, t);
        n->set_name(t->text);
        n->a = e;
        n->b = this->parse_assign();
        return g_nodes.id_of(n);
    }
    return e;
}

    int parse_expr() {
    int e = this->parse_assign();
    while (this->pk_is(",")) {
        Tok *t = this->pk();
        Node *n;
        int r;
        this->pos++;
        r = this->parse_assign();
        n = g_nodes.new_node(ND_COMMA, t);
        n->a = e;
        n->b = r;
        e = g_nodes.id_of(n);
    }
    return e;
}

/* ------------------------------------------------------------------ */
/* Statements                                                          */
/* ------------------------------------------------------------------ */

    int parse_compound() {
    Tok *t = this->pk();
    Node *n = g_nodes.new_node(ND_COMPOUND, t);
    PScope *saved = this->scope;
    this->expect("{");
    this->scope = pscope_new(saved);
    while (!this->pk_is("}") && !this->at_eof()) {
        int guard = this->pos;
        if (this->is_decl_start()) {
            this->parse_declaration(n, 0);
        } else {
            int st = this->parse_statement();
            if (st >= 0)
                n->push(st);
        }
        if (this->pos == guard)
            this->pos++;
        if (diag_limit_hit())
            break;
    }
    this->expect("}");
    this->scope = saved;
    return g_nodes.id_of(n);
}

    int parse_statement() {
    Tok *t = this->pk();
    if (this->pk_is("{"))
        return this->parse_compound();
    if (this->pk_is(";")) {
        this->pos++;
        return g_nodes.id_of(g_nodes.new_node(ND_EMPTY, t));
    }
    if (this->pk_is("if")) {
        Node *n = g_nodes.new_node(ND_IF, t);
        this->pos++;
        this->expect("(");
        n->a = this->parse_expr();
        this->expect(")");
        n->b = this->parse_statement();
        if (this->match("else"))
            n->c = this->parse_statement();
        return g_nodes.id_of(n);
    }
    if (this->pk_is("while")) {
        Node *n = g_nodes.new_node(ND_WHILE, t);
        this->pos++;
        this->expect("(");
        n->a = this->parse_expr();
        this->expect(")");
        n->b = this->parse_statement();
        return g_nodes.id_of(n);
    }
    if (this->pk_is("do")) {
        Node *n = g_nodes.new_node(ND_DO, t);
        this->pos++;
        n->a = this->parse_statement();
        this->expect("while");
        this->expect("(");
        n->b = this->parse_expr();
        this->expect(")");
        this->expect(";");
        return g_nodes.id_of(n);
    }
    if (this->pk_is("for")) {
        Node *n = g_nodes.new_node(ND_FOR, t);
        PScope *saved = this->scope;
        this->pos++;
        this->scope = pscope_new(saved);
        this->expect("(");
        if (this->pk_is(";")) {
            this->pos++;
        } else if (this->is_decl_start()) {
            TokVec dummy = TokVec();
            Node *holder = g_nodes.new_node(ND_COMPOUND, this->pk());
            dummy.init();
            this->parse_declaration(holder, 0);
            n->a = g_nodes.id_of(holder);
        } else {
            n->a = this->parse_expr();
            this->expect(";");
        }
        if (!this->pk_is(";"))
            n->b = this->parse_expr();
        this->expect(";");
        if (!this->pk_is(")"))
            n->c = this->parse_expr();
        this->expect(")");
        n->d = this->parse_statement();
        this->scope = saved;
        return g_nodes.id_of(n);
    }
    if (this->pk_is("switch")) {
        Node *n = g_nodes.new_node(ND_SWITCH, t);
        this->pos++;
        this->expect("(");
        n->a = this->parse_expr();
        this->expect(")");
        n->b = this->parse_statement();
        return g_nodes.id_of(n);
    }
    if (this->pk_is("case")) {
        Node *n = g_nodes.new_node(ND_CASE, t);
        this->pos++;
        n->a = this->parse_cond();
        this->expect(":");
        if (!this->pk_is("}") && !this->at_eof())
            n->b = this->parse_statement();
        return g_nodes.id_of(n);
    }
    if (this->pk_is("default")) {
        Node *n = g_nodes.new_node(ND_DEFAULT, t);
        this->pos++;
        this->expect(":");
        if (!this->pk_is("}") && !this->at_eof())
            n->a = this->parse_statement();
        return g_nodes.id_of(n);
    }
    if (this->pk_is("return")) {
        Node *n = g_nodes.new_node(ND_RETURN, t);
        this->pos++;
        if (!this->pk_is(";"))
            n->a = this->parse_expr();
        this->expect(";");
        return g_nodes.id_of(n);
    }
    if (this->pk_is("break")) {
        this->pos++;
        this->expect(";");
        return g_nodes.id_of(g_nodes.new_node(ND_BREAK, t));
    }
    if (this->pk_is("continue")) {
        this->pos++;
        this->expect(";");
        return g_nodes.id_of(g_nodes.new_node(ND_CONTINUE, t));
    }
    if (this->pk_is("goto")) {
        Node *n = g_nodes.new_node(ND_GOTO, t);
        this->pos++;
        if (this->pk()->kind == TK_IDENT) {
            n->set_name(this->pk()->text);
            this->pos++;
        } else {
            this->p_error("expected label name after 'goto'");
        }
        this->expect(";");
        return g_nodes.id_of(n);
    }
    if (this->pk()->kind == TK_IDENT && this->pk_is_at(1, ":")) {
        Node *n = g_nodes.new_node(ND_LABEL, t);
        n->set_name(t->text);
        this->pos += 2;
        if (!this->pk_is("}") && !this->at_eof())
            n->a = this->parse_statement();
        return g_nodes.id_of(n);
    }
    {
        Node *n = g_nodes.new_node(ND_EXPR_STMT, t);
        n->a = this->parse_expr();
        this->expect(";");
        return g_nodes.id_of(n);
    }
}

/* ------------------------------------------------------------------ */
/* Declarations                                                        */
/* ------------------------------------------------------------------ */

    int parse_func_def(Node *container, int storage, int type_id, const Tok *name_tok) {
    Node *fn = g_nodes.new_node(ND_FUNC, name_tok);
    CType *ft = g_types.get(type_id);
    int i;
    fn->set_name(name_tok->text);
    fn->type_id = type_id;
    fn->n1 = storage;
    fn->n3 = 1; /* has body */
    for (i = 0; i < this->last_nparams; i++) {
        const char *pname = i < 32 ? this->last_params[i] : (const char *)0;
        Node *pn = g_nodes.new_node(ND_PARAM, name_tok);
        if (pname != (const char *)0)
            pn->set_name(pname);
        pn->type_id = (ft != (CType *)0 && i < ft->nparams) ? ft->params[i] : TY_INT;
        if (pn->type_id == TY_VOID)
            pn->type_id = TY_INT;
        fn->push(g_nodes.id_of(pn));
    }
    fn->a = this->parse_compound();
    container->push(g_nodes.id_of(fn));
    return g_nodes.id_of(fn);
}

    void parse_declaration(Node *container, int top_level) {
    DeclSpec ds;
    int is_function_definition = 0;
    int first = 1;
    this->parse_declspec(&ds);

    if (ds.record_node >= 0) {
        /* a struct/union/enum defined in this specifier */
        int rn = ds.record_node;
        container->push(rn);
        ds.record_node = -1;
    }

    if (this->pk_is(";")) {
        this->pos++;
        return;
    }

    for (;;) {
        char *CPLUS_NULLABLE name = (char *)0;
        int ty;
        Tok *name_tok;
        int save_pos = this->pos;
        ty = this->p_declarator(ds.type_id, &name);
        name_tok = this->pk_at(save_pos);
        {
            int i;
            for (i = save_pos; i < this->pos; i++) {
                Tok *tt = &this->toks->items[i];
                if (tt->kind == TK_IDENT && name != (char *)0 && cc_streq(tt->text, name)) {
                    name_tok = tt;
                    break;
                }
            }
        }
        if (name == (char *)0) {
            this->p_error(cc_fmt("expected declarator name before %s", p_tok_desc(this->pk())));
            /* skip to ';' to recover */
            while (!this->pk_is(";") && !this->pk_is("}") && !this->at_eof())
                this->pos++;
            this->match(";");
            return;
        }

        if (first && top_level && this->pk_is("{") && is_function_type(ty)) {
            is_function_definition = 1;
            this->parse_func_def(container, ds.storage, ty, name_tok);
            return;
        }

        if (ds.storage & SC_TYPEDEF) {
            Node *tn = g_nodes.new_node(ND_TYPEDEF, name_tok);
            tn->set_name(name);
            tn->type_id = ty;
            pscope_add(this->scope, name, 0, ty, 0);
            container->push(g_nodes.id_of(tn));
        } else if (is_function_type(ty)) {
            Node *fn = g_nodes.new_node(ND_FUNC, name_tok);
            fn->set_name(name);
            fn->type_id = ty;
            fn->n1 = ds.storage;
            fn->n3 = 0;
            container->push(g_nodes.id_of(fn));
        } else {
            Node *vn = g_nodes.new_node(ND_VAR, name_tok);
            vn->set_name(name);
            vn->type_id = ty;
            vn->n1 = ds.storage;
            if (this->match("=")) {
                vn->a = this->parse_initializer();
            }
            pscope_add(this->scope, name, 2, ty, 0);
            container->push(g_nodes.id_of(vn));
        }
        first = 0;
        if (this->match(","))
            continue;
        break;
    }
    this->expect(";");
    (void)is_function_definition;
}

/* ------------------------------------------------------------------ */
/* Top level                                                           */
/* ------------------------------------------------------------------ */

    int parse_static_assert() {
    Tok *t = this->pk();
    Node *n = g_nodes.new_node(ND_STATIC_ASSERT, t);
    this->pos++;
    this->expect("(");
    n->a = this->parse_cond();
    if (this->match(",")) {
        if (this->pk()->kind == TK_STR) {
            n->set_name(this->pk()->text);
            this->pos++;
        }
    }
    this->expect(")");
    this->expect(";");
    return g_nodes.id_of(n);
}

    int parse_translation_unit() {
    Node *unit = g_nodes.new_node(ND_UNIT, this->pk());
    this->scope = pscope_new((PScope *)0);
    while (!this->at_eof()) {
        int guard = this->pos;
        if (this->pk_is(";")) {
            this->pos++;
            continue;
        }
        if (this->pk_is("_Static_assert")) {
            unit->push(this->parse_static_assert());
            continue;
        }
        if (this->is_decl_start()) {
            this->parse_declaration(unit, 1);
        } else {
            Tok *t = this->pk();
            diag_error(t->file, t->line, t->col,
                       cc_fmt("expected a declaration before %s", p_tok_desc(t)));
            while (!this->pk_is(";") && !this->at_eof())
                this->pos++;
            this->match(";");
        }
        if (this->pos == guard)
            this->pos++;
        if (diag_limit_hit())
            break;
    }
    return g_nodes.id_of(unit);
}

};

Parser g_p;

static int parse_tokens(TokVec *toks) {
    g_types.init();
    if (toks->n == 0 || toks->items[toks->n - 1].kind != TK_EOF)
        toks->push(tok_make(TK_EOF, "", "<end of input>", 0, 0, 1));
    g_p.toks = toks;
    g_p.pos = 0;
    g_p.scope = (PScope *)0;
    g_p.anon_counter = 0;
    g_p.depth = 0;
    return g_p.parse_translation_unit();
}
/* ccplus semantic analysis and type checker.
 *
 * Scoped symbol resolution, full C11 type checking with the usual arithmetic
 * conversions, lvalue/assignability rules, control-flow checks, switch case
 * validation, goto label resolution and constant expression folding.
 */


#define CK_MAX_SWITCH_DEPTH 16
#define CK_MAX_CASES 256
#define CK_MAX_LABELS 256

class Checker {
    void reset_counters(void) {
        this->var_count = 0;
        this->func_count = 0;
        this->typedef_count = 0;
        this->label_count = 0;
    }

    int cur_ret;
    const char *cur_func;
    int loop_depth;
    int switch_depth;
    int has_default[CK_MAX_SWITCH_DEPTH];
    int case_count[CK_MAX_SWITCH_DEPTH];
    long long case_vals[CK_MAX_SWITCH_DEPTH][CK_MAX_CASES];
    int var_count;
    int func_count;
    int typedef_count;
    char *labels[CK_MAX_LABELS];
    int label_state[CK_MAX_LABELS];
    int label_count;




void ck_error(Node *n, const char *msg) {
    diag_error(n->file, n->line, n->col, msg);
}

void ck_warn(Node *n, const char *msg) {
    diag_warn(n->file, n->line, n->col, msg);
}

void ck_error_at(const char *file, int line, int col, const char *msg) {
    diag_error(file, line, col, msg);
}

void ck_scope_enter(void) {
    g_syms.scope_enter();
}

void ck_scope_leave(void) {
    int i;
    if (g_syms.depth() > 0) {
        for (i = g_syms.scope_base(); i < g_syms.count(); i++) {
            Sym *s = g_syms.at(i);
            if (s->kind == SYM_VAR && !s->used && s->name[0] != '_')
                diag_warn(s->file, s->line, 1, cc_fmt("unused variable '%s'", s->name));
        }
    }
    g_syms.scope_leave();
}

/* ------------------------------------------------------------------ */
/* Type helpers                                                        */
/* ------------------------------------------------------------------ */

int ck_promote(int t) {
    CType *tt = g_types.get(t);
    if (tt == (CType *)0)
        return TY_INT;
    if (tt->kind == TY_BOOL || tt->kind == TY_CHAR || tt->kind == TY_SCHAR || tt->kind == TY_UCHAR ||
        tt->kind == TY_SHORT || tt->kind == TY_USHORT || tt->kind == TY_ENUM)
        return TY_INT;
    return t;
}

int ck_arith_common(int a, int b) {
    if (a == TY_LDOUBLE || b == TY_LDOUBLE)
        return TY_LDOUBLE;
    if (a == TY_DOUBLE || b == TY_DOUBLE)
        return TY_DOUBLE;
    if (a == TY_FLOAT || b == TY_FLOAT)
        return TY_FLOAT;
    a = this->ck_promote(a);
    b = this->ck_promote(b);
    if (a == b)
        return a;
    if (g_types.is_unsigned(a) == g_types.is_unsigned(b)) {
        return g_types.int_rank(a) >= g_types.int_rank(b) ? a : b;
    }
    {
        int u = g_types.is_unsigned(a) ? a : b;
        int s = g_types.is_unsigned(a) ? b : a;
        if (g_types.int_rank(u) >= g_types.int_rank(s))
            return u;
        /* signed type can represent all values of the unsigned type when it is larger */
        if (g_types.size(s) > g_types.size(u))
            return s;
        return u;
    }
}


/* Returns 1 if `src` may be assigned to `dst` (with usual conversions). */
int ck_assignable(int dst, int src) {
    CType *td;
    CType *ts;
    src = g_types.decay(src);
    if (dst == src)
        return 1;
    td = g_types.get(dst);
    ts = g_types.get(src);
    if (td == (CType *)0 || ts == (CType *)0)
        return 1;
    if (g_types.is_arith(dst) && g_types.is_arith(src))
        return 1;
    if (dst == TY_BOOL && (g_types.is_arith(src) || g_types.is_ptr(src)))
        return 1;
    if (g_types.is_ptr(dst) && g_types.is_ptr(src)) {
        if (g_types.is_void(td->base) || g_types.is_void(ts->base))
            return 1;
        if (g_types.compat(td->base, ts->base))
            return 1;
        return 0;
    }
    if (g_types.is_ptr(dst) && g_types.is_integer(src))
        return 0;
    if (g_types.is_integer(dst) && g_types.is_ptr(src))
        return 0;
    if (g_types.is_record(dst) && g_types.is_record(src))
        return td->record == ts->record;
    return 0;
}

void ck_require_assignable(Node *at, int dst, int src, int rhs_nid, const char *what) {
    int rsrc = g_types.decay(src);
    if (this->ck_assignable(dst, src))
        return;
    if (g_types.is_ptr(dst) && g_types.is_integer(rsrc)) {
        long long cv = 0;
        if (rhs_nid >= 0 && this->ck_const(rhs_nid, &cv) && cv == 0)
            return; /* null pointer constant */
        this->ck_error(at, cc_fmt("%s: incompatible integer to pointer conversion from '%s' to '%s'", what, g_types.name(rsrc),
                            g_types.name(dst)));
        return;
    }
    if (g_types.is_integer(dst) && g_types.is_ptr(rsrc)) {
        this->ck_error(at, cc_fmt("%s: incompatible pointer to integer conversion from '%s' to '%s'", what, g_types.name(rsrc),
                            g_types.name(dst)));
        return;
    }
    if (g_types.is_ptr(dst) && g_types.is_ptr(rsrc)) {
        this->ck_error(at, cc_fmt("%s: incompatible pointer types from '%s' to '%s'", what, g_types.name(rsrc), g_types.name(dst)));
        return;
    }
    if (g_types.is_record(dst) && g_types.is_record(rsrc)) {
        this->ck_error(at, cc_fmt("%s: incompatible types from '%s' to '%s'", what, g_types.name(rsrc), g_types.name(dst)));
        return;
    }
    this->ck_error(at, cc_fmt("%s: incompatible types from '%s' to '%s'", what, g_types.name(rsrc), g_types.name(dst)));
}

/* ------------------------------------------------------------------ */
/* Constant folding                                                    */
/* ------------------------------------------------------------------ */


int ck_const(int nid, long long *out) {
    Node *n = g_nodes.get(nid);
    if (n == (Node *)0)
        return 0;
    switch (n->kind) {
    case ND_INT:
    case ND_CHAR:
        *out = n->ival;
        return 1;
    case ND_IDENT: {
        int sid = g_syms.lookup(n->name);
        if (sid >= 0 && g_syms.at(sid)->kind == SYM_ENUM_CONST) {
            *out = g_syms.at(sid)->val;
            return 1;
        }
        return 0;
    }
    case ND_UNARY: {
        long long v = 0;
        if (!this->ck_const(n->a, &v))
            return 0;
        if (cc_streq(n->name, "-")) {
            *out = -v;
            return 1;
        }
        if (cc_streq(n->name, "+")) {
            *out = v;
            return 1;
        }
        if (cc_streq(n->name, "~")) {
            *out = ~v;
            return 1;
        }
        if (cc_streq(n->name, "!")) {
            *out = !v;
            return 1;
        }
        return 0;
    }
    case ND_BINARY: {
        long long a = 0, b = 0;
        if (!this->ck_const(n->a, &a) || !this->ck_const(n->b, &b))
            return 0;
        if (cc_streq(n->name, "+")) {
            *out = a + b;
            return 1;
        }
        if (cc_streq(n->name, "-")) {
            *out = a - b;
            return 1;
        }
        if (cc_streq(n->name, "*")) {
            *out = a * b;
            return 1;
        }
        if (cc_streq(n->name, "/")) {
            if (b == 0)
                return 0;
            *out = a / b;
            return 1;
        }
        if (cc_streq(n->name, "%")) {
            if (b == 0)
                return 0;
            *out = a % b;
            return 1;
        }
        if (cc_streq(n->name, "<<")) {
            *out = a << (b & 63);
            return 1;
        }
        if (cc_streq(n->name, ">>")) {
            *out = a >> (b & 63);
            return 1;
        }
        if (cc_streq(n->name, "<")) {
            *out = a < b;
            return 1;
        }
        if (cc_streq(n->name, ">")) {
            *out = a > b;
            return 1;
        }
        if (cc_streq(n->name, "<=")) {
            *out = a <= b;
            return 1;
        }
        if (cc_streq(n->name, ">=")) {
            *out = a >= b;
            return 1;
        }
        if (cc_streq(n->name, "==")) {
            *out = a == b;
            return 1;
        }
        if (cc_streq(n->name, "!=")) {
            *out = a != b;
            return 1;
        }
        if (cc_streq(n->name, "&")) {
            *out = a & b;
            return 1;
        }
        if (cc_streq(n->name, "^")) {
            *out = a ^ b;
            return 1;
        }
        if (cc_streq(n->name, "|")) {
            *out = a | b;
            return 1;
        }
        if (cc_streq(n->name, "&&")) {
            *out = a && b;
            return 1;
        }
        if (cc_streq(n->name, "||")) {
            *out = a || b;
            return 1;
        }
        return 0;
    }
    case ND_COND: {
        long long c = 0, a = 0, b = 0;
        if (!this->ck_const(n->a, &c))
            return 0;
        if (c != 0)
            return this->ck_const(n->b, out);
        return this->ck_const(n->c, out);
    }
    case ND_CAST: {
        long long v = 0;
        if (!this->ck_const(n->a, &v))
            return 0;
        *out = v;
        return 1;
    }
    case ND_SIZEOF_TYPE:
        *out = (long long)g_types.size(n->n2 > 0 ? n->n2 : n->type_id);
        return 1;
    case ND_SIZEOF_EXPR: {
        Node *x = g_nodes.get(n->a);
        if (x == (Node *)0)
            return 0;
        *out = (long long)g_types.size(x->type_id);
        return 1;
    }
    case ND_ALIGNOF:
        *out = n->ival;
        return 1;
    case ND_COMMA:
        return 0;
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* Expression classification                                           */
/* ------------------------------------------------------------------ */

int ck_is_lvalue(Node *n) {
    if (n == (Node *)0)
        return 0;
    switch (n->kind) {
    case ND_IDENT:
        return n->sym >= 0 && (g_syms.at(n->sym)->kind == SYM_VAR || g_syms.at(n->sym)->kind == SYM_PARAM);
    case ND_INDEX:
    case ND_UNARY:
        if (n->kind == ND_UNARY)
            return cc_streq(n->name, "*");
        return 1;
    case ND_MEMBER:
        if (n->n1)
            return 1;
        return this->ck_is_lvalue(g_nodes.get(n->a));
    case ND_STRING:
    case ND_COMPOUND_LIT:
        return 1;
    case ND_ASSIGN:
    case ND_COND:
    case ND_COMMA:
        return 0;
    default:
        return 0;
    }
}

int ck_is_const_type(int ty) {
    CType *t = g_types.get(ty);
    if (t == (CType *)0)
        return 0;
    return t->is_const;
}

/* ------------------------------------------------------------------ */
/* Forward declarations                                                */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* Expressions                                                         */
/* ------------------------------------------------------------------ */

int ck_binary(Node *n) {
    int lt = this->ck_expr(n->a);
    int rt = this->ck_expr(n->b);
    int ld = g_types.decay(lt);
    int rd = g_types.decay(rt);
    const char *op = n->name;
    int res = TY_INT;

    if (cc_streq(op, "+") || cc_streq(op, "-")) {
        if (g_types.is_arith(ld) && g_types.is_arith(rd)) {
            res = this->ck_arith_common(ld, rd);
        } else if (g_types.is_ptr(ld) && g_types.is_integer(rd)) {
            res = ld;
        } else if (cc_streq(op, "+") && g_types.is_integer(ld) && g_types.is_ptr(rd)) {
            res = rd;
        } else if (cc_streq(op, "-") && g_types.is_ptr(ld) && g_types.is_ptr(rd)) {
            if (!g_types.compat(g_types.base_of(ld), g_types.base_of(rd)))
                this->ck_error(n, cc_fmt("invalid operands to binary '-' ('%s' and '%s')", g_types.name(ld), g_types.name(rd)));
            res = TY_LONG;
        } else {
            this->ck_error(n, cc_fmt("invalid operands to binary '%s' ('%s' and '%s')", op, g_types.name(ld), g_types.name(rd)));
        }
    } else if (cc_streq(op, "*") || cc_streq(op, "/")) {
        if (g_types.is_arith(ld) && g_types.is_arith(rd))
            res = this->ck_arith_common(ld, rd);
        else
            this->ck_error(n, cc_fmt("invalid operands to binary '%s' ('%s' and '%s')", op, g_types.name(ld), g_types.name(rd)));
    } else if (cc_streq(op, "%")) {
        if (g_types.is_integer(ld) && g_types.is_integer(rd))
            res = this->ck_arith_common(ld, rd);
        else
            this->ck_error(n, cc_fmt("invalid operands to binary '%%' ('%s' and '%s')", g_types.name(ld), g_types.name(rd)));
    } else if (cc_streq(op, "<<") || cc_streq(op, ">>")) {
        if (g_types.is_integer(ld) && g_types.is_integer(rd))
            res = this->ck_promote(ld);
        else
            this->ck_error(n, cc_fmt("invalid operands to binary '%s' ('%s' and '%s')", op, g_types.name(ld), g_types.name(rd)));
    } else if (cc_streq(op, "<") || cc_streq(op, ">") || cc_streq(op, "<=") || cc_streq(op, ">=")) {
        int ok = 0;
        if (g_types.is_arith(ld) && g_types.is_arith(rd))
            ok = 1;
        else if (g_types.is_ptr(ld) && g_types.is_ptr(rd))
            ok = 1;
        if (!ok)
            this->ck_error(n, cc_fmt("invalid operands to binary '%s' ('%s' and '%s')", op, g_types.name(ld), g_types.name(rd)));
        res = TY_INT;
    } else if (cc_streq(op, "==") || cc_streq(op, "!=")) {
        int ok = 0;
        if (g_types.is_arith(ld) && g_types.is_arith(rd))
            ok = 1;
        else if (g_types.is_ptr(ld) && g_types.is_ptr(rd))
            ok = 1;
        else if (g_types.is_ptr(ld) && g_types.is_integer(rd))
            ok = 2;
        else if (g_types.is_integer(ld) && g_types.is_ptr(rd))
            ok = 2;
        if (ok == 0)
            this->ck_error(n, cc_fmt("comparison between incompatible types '%s' and '%s'", g_types.name(ld), g_types.name(rd)));
        else if (ok == 2) {
            Node *iv = g_types.is_ptr(ld) ? g_nodes.get(n->b) : g_nodes.get(n->a);
            long long cv = 0;
            int is_null = 0;
            if (iv != (Node *)0 && this->ck_const(n->kind == ND_BINARY ? (g_types.is_ptr(ld) ? n->b : n->a) : n->a, &cv) &&
                cv == 0)
                is_null = 1;
            if (!is_null)
                this->ck_warn(n, cc_fmt("comparison between pointer and integer ('%s' and '%s')", g_types.name(ld), g_types.name(rd)));
        }
        res = TY_INT;
    } else if (cc_streq(op, "&") || cc_streq(op, "^") || cc_streq(op, "|")) {
        if (g_types.is_integer(ld) && g_types.is_integer(rd))
            res = this->ck_arith_common(ld, rd);
        else
            this->ck_error(n, cc_fmt("invalid operands to binary '%s' ('%s' and '%s')", op, g_types.name(ld), g_types.name(rd)));
    } else if (cc_streq(op, "&&") || cc_streq(op, "||")) {
        if (!g_types.is_scalar(ld))
            this->ck_error(n, cc_fmt("invalid operand of type '%s' to logical operator '%s'", g_types.name(ld), op));
        if (!g_types.is_scalar(rd))
            this->ck_error(n, cc_fmt("invalid operand of type '%s' to logical operator '%s'", g_types.name(rd), op));
        res = TY_INT;
    } else {
        this->ck_error(n, cc_fmt("unknown binary operator '%s'", op));
    }
    n->type_id = res;
    return res;
}

int ck_call(Node *n) {
    int ct = this->ck_expr(n->a);
    int cd = g_types.decay(ct);
    CType *ft;
    CType *fn_t = g_types.get(cd);
    int i;
    if (g_types.is_ptr(cd))
        fn_t = g_types.get(g_types.base_of(cd));
    if (fn_t == (CType *)0 || fn_t->kind != TY_FUNC) {
        this->ck_error(n, cc_fmt("called object of type '%s' is not a function or function pointer", g_types.name(ct)));
        for (i = 0; i < n->nlist; i++)
            this->ck_expr(n->list[i]);
        n->type_id = TY_INT;
        return TY_INT;
    }
    ft = fn_t;
    for (i = 0; i < n->nlist; i++) {
        int at = this->ck_expr(n->list[i]);
        if (i < ft->nparams) {
            if (ft->has_proto)
                this->ck_require_assignable(g_nodes.get(n->list[i]), ft->params[i], at, n->list[i],
                                      cc_fmt("passing argument %d of '%s'", i + 1,
                                             g_nodes.get(n->a) != (Node *)0 && g_nodes.get(n->a)->kind == ND_IDENT ? g_nodes.get(n->a)->name : "?"));
        }
    }
    if (ft->has_proto) {
        if (n->nlist < ft->nparams) {
            this->ck_error(n, cc_fmt("too few arguments to function call: expected %d, have %d", ft->nparams, n->nlist));
        } else if (!ft->variadic && n->nlist > ft->nparams) {
            this->ck_error(n, cc_fmt("too many arguments to function call: expected %d, have %d", ft->nparams, n->nlist));
        }
    }
    n->type_id = ft->base;
    return ft->base;
}

int ck_member_lookup(int rec_id, const char *name, int *out_type, int *count, int *ambiguous) {
    Record *r = g_recs.get(rec_id);
    int i;
    if (r == (Record *)0)
        return 0;
    for (i = 0; i < r->nfields; i++) {
        Field *f = &r->fields[i];
        if (f->name != (char *)0 && cc_streq(f->name, name)) {
            *out_type = f->type_id;
            (*count)++;
        } else if (f->name == (char *)0) {
            /* anonymous struct/union member: look inside */
            CType *ft = g_types.get(f->type_id);
            if (ft != (CType *)0 && (ft->kind == TY_STRUCT || ft->kind == TY_UNION)) {
                int inner = 0;
                int cnt = 0;
                int amb = 0;
                if (this->ck_member_lookup(ft->record, name, &inner, &cnt, &amb)) {
                    *out_type = inner;
                    (*count)++;
                }
            }
        }
    }
    if (*count > 1)
        *ambiguous = 1;
    return *count > 0;
}

int ck_member(Node *n) {
    int bt = this->ck_expr(n->a);
    int rec_id = -1;
    int is_const_base = 0;
    CType *t;
    if (n->n1) {
        int bd = g_types.decay(bt);
        CType *pd = g_types.get(bd);
        if (pd == (CType *)0 || pd->kind != TY_PTR || !g_types.is_record(pd->base)) {
            this->ck_error(n, cc_fmt("member reference base type '%s' is not a pointer to a structure or union",
                               g_types.name(bt)));
            n->type_id = TY_INT;
            return TY_INT;
        }
        t = g_types.get(pd->base);
        rec_id = t->record;
        is_const_base = t->is_const;
    } else {
        if (!g_types.is_record(bt)) {
            this->ck_error(n, cc_fmt("member reference base type '%s' is not a structure or union", g_types.name(bt)));
            n->type_id = TY_INT;
            return TY_INT;
        }
        t = g_types.get(bt);
        rec_id = t->record;
        is_const_base = t->is_const;
    }
    {
        int fty = 0;
        int count = 0;
        int amb = 0;
        if (this->ck_member_lookup(rec_id, n->name, &fty, &count, &amb)) {
            if (amb)
                this->ck_error(n, cc_fmt("ambiguous member access to '%s'", n->name));
            if (is_const_base)
                fty = g_types.with_const(fty, 1);
            n->type_id = fty;
            return fty;
        }
        {
            Record *r = g_recs.get(rec_id);
            const char *tag = (r != (Record *)0 && r->tag != (char *)0) ? r->tag : "<anonymous>";
            this->ck_error(n, cc_fmt("no member named '%s' in '%s %s'", n->name,
                               r != (Record *)0 && r->kind == REC_UNION ? "union" : "struct", tag));
        }
    }
    n->type_id = TY_INT;
    return TY_INT;
}

int ck_expr(int nid) {
    Node *n = g_nodes.get(nid);
    if (n == (Node *)0)
        return TY_INT;
    if (n->kind == ND_FUNC || n->kind == ND_VAR)
        return n->type_id;

    switch (n->kind) {
    case ND_IDENT: {
        int sid = g_syms.lookup(n->name);
        if (sid < 0) {
            this->ck_error(n, cc_fmt("use of undeclared identifier '%s'", n->name));
            n->type_id = TY_INT;
            return TY_INT;
        }
        g_syms.at(sid)->used = 1;
        n->sym = sid;
        if (g_syms.at(sid)->kind == SYM_TYPEDEF) {
            this->ck_error(n, cc_fmt("unexpected type name '%s' in expression", n->name));
            n->type_id = TY_INT;
            return TY_INT;
        }
        n->type_id = g_syms.at(sid)->type_id;
        if (g_syms.at(sid)->kind == SYM_ENUM_CONST)
            n->ival = g_syms.at(sid)->val;
        return n->type_id;
    }
    case ND_INT:
        if (n->n1) {
            n->type_id = n->ival <= 4294967295LL ? TY_UINT : TY_ULONG;
        } else if (n->ival <= 2147483647LL && n->ival >= -2147483648LL) {
            n->type_id = TY_INT;
        } else {
            n->type_id = TY_LONG;
        }
        return n->type_id;
    case ND_CHAR:
        n->type_id = TY_INT;
        return TY_INT;
    case ND_FLOAT:
        n->type_id = TY_DOUBLE;
        return TY_DOUBLE;
    case ND_STRING: {
        int len = (int)strlen(n->name);
        n->ival = len;
        n->type_id = g_types.array(TY_CHAR, len + 1);
        return n->type_id;
    }
    case ND_UNARY: {
        const char *op = n->name;
        if (cc_streq(op, "&")) {
            int t = this->ck_expr(n->a);
            if (!this->ck_is_lvalue(g_nodes.get(n->a)) && !g_types.is_func(t) && !g_types.is_array(t)) {
                this->ck_error(n, "cannot take the address of an rvalue");
                n->type_id = g_types.ptr(TY_INT);
                return n->type_id;
            }
            n->type_id = g_types.ptr(t);
            return n->type_id;
        }
        if (cc_streq(op, "*")) {
            int t = g_types.decay(this->ck_expr(n->a));
            CType *pt = g_types.get(t);
            if (pt == (CType *)0 || pt->kind != TY_PTR) {
                this->ck_error(n, cc_fmt("indirection requires a pointer operand (have '%s')", g_types.name(t)));
                n->type_id = TY_INT;
                return TY_INT;
            }
            n->type_id = pt->base;
            return n->type_id;
        }
        if (cc_streq(op, "pre++") || cc_streq(op, "pre--") || cc_streq(op, "post++") || cc_streq(op, "post--")) {
            int t = this->ck_expr(n->a);
            Node *a = g_nodes.get(n->a);
            if (!this->ck_is_lvalue(a)) {
                this->ck_error(n, cc_fmt("expression is not assignable to '%s'", op));
            } else if (this->ck_is_const_type(t)) {
                this->ck_error(n, cc_fmt("cannot modify const-qualified type '%s'", g_types.name(t)));
            } else if (!g_types.is_scalar(g_types.decay(t))) {
                this->ck_error(n, cc_fmt("cannot increment or decrement value of type '%s'", g_types.name(t)));
            }
            n->type_id = g_types.decay(t);
            return n->type_id;
        }
        if (cc_streq(op, "!")) {
            int t = g_types.decay(this->ck_expr(n->a));
            if (!g_types.is_scalar(t))
                this->ck_error(n, cc_fmt("invalid argument type '%s' to unary expression", g_types.name(t)));
            n->type_id = TY_INT;
            return TY_INT;
        }
        {
            int t = this->ck_expr(n->a);
            if (cc_streq(op, "~")) {
                if (!g_types.is_integer(t))
                    this->ck_error(n, cc_fmt("invalid argument type '%s' to unary expression '~'", g_types.name(t)));
                n->type_id = this->ck_promote(t);
                return n->type_id;
            }
            if (!g_types.is_arith(t))
                this->ck_error(n, cc_fmt("invalid argument type '%s' to unary expression '%s'", g_types.name(t), op));
            n->type_id = this->ck_promote(g_types.is_float(t) ? t : g_types.decay(t));
            return n->type_id;
        }
    }
    case ND_BINARY:
        return this->ck_binary(n);
    case ND_ASSIGN: {
        int lt = this->ck_expr(n->a);
        int rt = this->ck_expr(n->b);
        Node *a = g_nodes.get(n->a);
        const char *op = n->name;
        if (!this->ck_is_lvalue(a)) {
            this->ck_error(n, "expression is not assignable");
        } else if (this->ck_is_const_type(lt)) {
            this->ck_error(n, cc_fmt("cannot assign to variable with const-qualified type '%s'", g_types.name(lt)));
        } else if (g_types.is_array(lt)) {
            this->ck_error(n, "array type is not assignable");
        }
        if (cc_streq(op, "=")) {
            this->ck_require_assignable(n, lt, rt, n->b, "assignment");
        } else {
            /* compound assignment */
            int ld = g_types.decay(lt);
            int rd = g_types.decay(rt);
            if (cc_streq(op, "+=") || cc_streq(op, "-=")) {
                if (!((g_types.is_arith(ld) && g_types.is_arith(rd)) || (g_types.is_ptr(ld) && g_types.is_integer(rd))))
                    this->ck_error(n, cc_fmt("invalid operands to compound assignment '%s' ('%s' and '%s')", op, g_types.name(lt),
                                       g_types.name(rt)));
            } else if (cc_streq(op, "<<=") || cc_streq(op, ">>=") || cc_streq(op, "&=") || cc_streq(op, "^=") ||
                       cc_streq(op, "|=")) {
                if (!(g_types.is_integer(ld) && g_types.is_integer(rd)))
                    this->ck_error(n, cc_fmt("invalid operands to compound assignment '%s' ('%s' and '%s')", op, g_types.name(lt),
                                       g_types.name(rt)));
            } else {
                if (!(g_types.is_arith(ld) && g_types.is_arith(rd)))
                    this->ck_error(n, cc_fmt("invalid operands to compound assignment '%s' ('%s' and '%s')", op, g_types.name(lt),
                                       g_types.name(rt)));
            }
        }
        n->type_id = g_types.is_qual(lt) ? g_types.with_qual(lt, 0, 0, 0) : lt;
        return n->type_id;
    }
    case ND_COND: {
        int ct = g_types.decay(this->ck_expr(n->a));
        int t1 = g_types.decay(this->ck_expr(n->b));
        int t2 = g_types.decay(this->ck_expr(n->c));
        int res = TY_INT;
        if (!g_types.is_scalar(ct))
            this->ck_error(n, cc_fmt("condition must have scalar type (have '%s')", g_types.name(ct)));
        if (g_types.is_arith(t1) && g_types.is_arith(t2)) {
            res = this->ck_arith_common(t1, t2);
        } else if (t1 == t2) {
            res = t1;
        } else if (g_types.is_ptr(t1) && g_types.is_ptr(t2)) {
            if (g_types.is_void(g_types.base_of(t1)))
                res = t1;
            else if (g_types.is_void(g_types.base_of(t2)))
                res = t2;
            else if (g_types.compat(g_types.base_of(t1), g_types.base_of(t2)))
                res = t1;
            else
                this->ck_error(n, cc_fmt("pointer type mismatch in conditional expression ('%s' and '%s')", g_types.name(t1),
                                   g_types.name(t2)));
        } else if (g_types.is_record(t1) && g_types.is_record(t2)) {
            if (g_types.compat(t1, t2))
                res = t1;
            else
                this->ck_error(n, cc_fmt("incompatible operand types in conditional ('%s' and '%s')", g_types.name(t1),
                                   g_types.name(t2)));
        } else if (g_types.is_void(t1) && g_types.is_void(t2)) {
            res = TY_VOID;
        } else {
            /* pointer and null pointer constant */
            if (g_types.is_ptr(t1) || g_types.is_ptr(t2))
                res = g_types.is_ptr(t1) ? t1 : t2;
            else
                this->ck_error(n, cc_fmt("incompatible operand types in conditional ('%s' and '%s')", g_types.name(t1),
                                   g_types.name(t2)));
        }
        n->type_id = res;
        return res;
    }
    case ND_CALL:
        return this->ck_call(n);
    case ND_INDEX: {
        int at = this->ck_expr(n->a);
        int bt = this->ck_expr(n->b);
        int ad = g_types.decay(at);
        int bd = g_types.decay(bt);
        int res = TY_INT;
        if (g_types.is_ptr(ad) && g_types.is_integer(bd)) {
            res = g_types.base_of(ad);
        } else if (g_types.is_integer(ad) && g_types.is_ptr(bd)) {
            res = g_types.base_of(bd);
        } else {
            this->ck_error(n, cc_fmt("subscripted value has incompatible types '%s' and '%s'", g_types.name(at), g_types.name(bt)));
        }
        n->type_id = res;
        return res;
    }
    case ND_MEMBER:
        return this->ck_member(n);
    case ND_CAST: {
        int t = g_types.decay(this->ck_expr(n->a));
        int target = n->type_id;
        if (g_types.is_void(target)) {
            n->type_id = target;
            return target;
        }
        if (g_types.is_record(target) || g_types.is_record(t)) {
            if (!(g_types.is_record(target) && g_types.is_record(t) && g_types.compat(target, t)))
                this->ck_error(n, cc_fmt("invalid cast from '%s' to '%s'", g_types.name(t), g_types.name(target)));
        } else if (!g_types.is_scalar(t) && !g_types.is_void(t)) {
            this->ck_error(n, cc_fmt("invalid cast from '%s' to '%s'", g_types.name(t), g_types.name(target)));
        }
        n->type_id = target;
        return target;
    }
    case ND_SIZEOF_TYPE: {
        int t = n->type_id;
        if (g_types.is_void(t) || g_types.is_func(t) || (g_types.is_record(t) && !g_types.record_complete(t)) ||
            (g_types.is_array(t) && g_types.array_incomplete(t))) {
            this->ck_error(n, cc_fmt("invalid application of 'sizeof' to incomplete type '%s'", g_types.name(t)));
        }
        n->n2 = t;
        n->ival = (long long)g_types.size(t);
        n->type_id = TY_ULONG;
        return TY_ULONG;
    }
    case ND_SIZEOF_EXPR: {
        int t = this->ck_expr(n->a);
        if (g_types.is_void(t) || g_types.is_func(t) || (g_types.is_record(t) && !g_types.record_complete(t)) ||
            (g_types.is_array(t) && g_types.array_incomplete(t))) {
            this->ck_error(n, cc_fmt("invalid application of 'sizeof' to incomplete type '%s'", g_types.name(t)));
        }
        n->ival = (long long)g_types.size(t);
        n->type_id = TY_ULONG;
        return TY_ULONG;
    }
    case ND_ALIGNOF: {
        int sz = g_types.size(n->n2 > 0 ? n->n2 : n->type_id);
        n->n2 = n->type_id;
        n->ival = sz >= 8 ? 8 : (sz >= 4 ? 4 : (sz >= 2 ? 2 : 1));
        n->type_id = TY_ULONG;
        return TY_ULONG;
    }
    case ND_INIT_LIST: {
        int i;
        for (i = 0; i < n->nlist; i++) {
            Node *it = g_nodes.get(n->list[i]);
            if (it != (Node *)0 && it->a >= 0) {
                Node *v = g_nodes.get(it->a);
                if (v != (Node *)0 && v->kind == ND_INIT_LIST)
                    this->ck_expr(it->a);
                else
                    this->ck_expr(it->a);
            }
        }
        n->type_id = TY_INT;
        return TY_INT;
    }
    case ND_COMPOUND_LIT: {
        this->ck_initializer(n->a, n->type_id, n);
        return n->type_id;
    }
    case ND_COMMA: {
        int t;
        this->ck_expr(n->a);
        t = this->ck_expr(n->b);
        n->type_id = g_types.decay(t);
        return n->type_id;
    }
    case ND_NOP:
        n->type_id = TY_INT;
        return TY_INT;
    default:
        this->ck_error(n, cc_fmt("internal: cannot check expression node kind %d", n->kind));
        n->type_id = TY_INT;
        return TY_INT;
    }
}

/* ------------------------------------------------------------------ */
/* Initializers                                                        */
/* ------------------------------------------------------------------ */

void ck_initializer_scalar(int expr_id, int target_ty, Node *at, const char *what) {
    int t = this->ck_expr(expr_id);
    if (at != (Node *)0)
        this->ck_require_assignable(at, target_ty, t, expr_id, what);
}

void ck_initializer(int init_id, int target_ty, Node *at) {
    Node *in = g_nodes.get(init_id);
    CType *tt = g_types.get(target_ty);
    if (in == (Node *)0)
        return;
    if (in->kind != ND_INIT_LIST) {
        /* a string literal may initialize a char array directly */
        if (in->kind == ND_STRING && tt != (CType *)0 && tt->kind == TY_ARRAY) {
            CType *elem = g_types.get(tt->base);
            int len = (int)strlen(in->name) + 1;
            if (elem != (CType *)0 && (elem->kind == TY_CHAR || elem->kind == TY_SCHAR || elem->kind == TY_UCHAR)) {
                in->type_id = g_types.array(TY_CHAR, len);
                in->ival = len - 1;
                if (tt->array_len < 0)
                    g_types.get(target_ty)->array_len = len;
                return;
            }
        }
        this->ck_initializer_scalar(init_id, target_ty, g_nodes.get(init_id), "initialization");
        return;
    }
    if (tt == (CType *)0) {
        return;
    }
    if (tt->kind == TY_ARRAY) {
        int elem = tt->base;
        int idx = 0;
        int i;
        int max_used = -1;
        for (i = 0; i < in->nlist; i++) {
            Node *item = g_nodes.get(in->list[i]);
            if (item == (Node *)0)
                continue;
            if (item->nlist > 0) {
                Node *dg = g_nodes.get(item->list[0]);
                if (dg != (Node *)0 && dg->n1 == 1) {
                    long long cv = 0;
                    if (!this->ck_const(dg->a, &cv)) {
                        this->ck_error(dg, "array designator index is not a constant expression");
                    } else {
                        idx = (int)cv;
                    }
                } else if (dg != (Node *)0 && dg->n1 == 0) {
                    this->ck_error(dg, "field designator cannot be used for an array initializer");
                }
            }
            if (idx < 0) {
                this->ck_error(item, "array designator index must be non-negative");
                idx = 0;
            }
            if (tt->array_len >= 0 && idx >= tt->array_len)
                this->ck_error(item, cc_fmt("array initializer index %d exceeds array size %d", idx, tt->array_len));
            if (idx > max_used)
                max_used = idx;
            if (item->a >= 0)
                this->ck_initializer(item->a, elem, item);
            idx++;
        }
        if (tt->array_len < 0)
            g_types.get(target_ty)->array_len = max_used + 1;
        return;
    }
    if (tt->kind == TY_STRUCT || tt->kind == TY_UNION) {
        int rid = tt->record;
        Record *r = g_recs.get(rid);
        int fidx = 0;
        int i;
        int any_desig = 0;
        if (r == (Record *)0)
            return;
        for (i = 0; i < in->nlist; i++) {
            Node *item = g_nodes.get(in->list[i]);
            if (item == (Node *)0)
                continue;
            if (item->nlist > 0) {
                Node *dg = g_nodes.get(item->list[0]);
                if (dg != (Node *)0 && dg->n1 == 0) {
                    int k;
                    int found = -1;
                    any_desig = 1;
                    for (k = 0; k < r->nfields; k++) {
                        if (r->fields[k].name != (char *)0 && cc_streq(r->fields[k].name, dg->name)) {
                            found = k;
                            break;
                        }
                    }
                    if (found < 0) {
                        this->ck_error(dg, cc_fmt("field designator '%s' does not name a field", dg->name));
                    } else {
                        fidx = found;
                    }
                } else if (dg != (Node *)0 && dg->n1 == 1) {
                    this->ck_error(dg, "array designator cannot be used for a structure initializer");
                }
            }
            if (fidx >= 0 && fidx < r->nfields) {
                if (item->a >= 0)
                    this->ck_initializer(item->a, r->fields[fidx].type_id, item);
                fidx++;
            } else {
                this->ck_error(item, cc_fmt("excess elements in initializer for '%s'", g_types.name(target_ty)));
                break;
            }
            (void)any_desig;
        }
        return;
    }
    /* scalar with braces: { expr } */
    if (in->nlist == 1) {
        Node *item = g_nodes.get(in->list[0]);
        if (item != (Node *)0 && item->a >= 0)
            this->ck_initializer(item->a, target_ty, item);
        return;
    }
    if (in->nlist > 1)
        this->ck_error(in, cc_fmt("excess elements in scalar initializer (type '%s')", g_types.name(target_ty)));
}

/* ------------------------------------------------------------------ */
/* Declarations                                                        */
/* ------------------------------------------------------------------ */

void ck_struct_node(Node *n) {
    int rid = n->n3;
    Record *r = g_recs.get(rid);
    int i;
    if (r == (Record *)0)
        return;
    for (i = 0; i < n->nlist; i++) {
        Node *f = g_nodes.get(n->list[i]);
        int j;
        if (f == (Node *)0 || f->kind != ND_FIELD)
            continue;
        if (g_types.is_void(f->type_id))
            this->ck_error(f, cc_fmt("field '%s' has incomplete type 'void'", f->name != (char *)0 ? f->name : "<anonymous>"));
        else if (g_types.is_record(f->type_id) && !g_types.record_complete(f->type_id) && g_types.get(f->type_id)->record != rid)
            this->ck_error(f, cc_fmt("field '%s' has incomplete type '%s'", f->name != (char *)0 ? f->name : "<anonymous>",
                               g_types.name(f->type_id)));
        else if (g_types.is_array(f->type_id) && g_types.array_incomplete(f->type_id))
            this->ck_error(f, cc_fmt("field '%s' has incomplete array type", f->name != (char *)0 ? f->name : "<anonymous>"));
        if (f->name != (char *)0) {
            for (j = 0; j < i; j++) {
                Node *o = g_nodes.get(n->list[j]);
                if (o != (Node *)0 && o->name != (char *)0 && cc_streq(o->name, f->name))
                    this->ck_error(f, cc_fmt("duplicate member '%s'", f->name));
            }
        }
        if (f->n1 > 0) {
            if (!g_types.is_integer(f->type_id))
                this->ck_error(f, "bit-field has non-integer type");
        }
    }
}

void ck_enum_node(Node *n) {
    int i;
    for (i = 0; i < n->nlist; i++) {
        Node *e = g_nodes.get(n->list[i]);
        if (e == (Node *)0)
            continue;
        if (g_syms.lookup_current(e->name) >= 0)
            this->ck_error(e, cc_fmt("redefinition of enumerator '%s'", e->name));
        {
            int sid = g_syms.add(e->name, SYM_ENUM_CONST, TY_INT, g_nodes.id_of(e), (const Tok *)0);
            g_syms.at(sid)->val = e->ival;
            g_syms.at(sid)->file = e->file;
            g_syms.at(sid)->line = e->line;
            e->sym = sid;
        }
    }
}

void ck_decl(int nid, int is_global) {
    Node *n = g_nodes.get(nid);
    if (n == (Node *)0)
        return;
    switch (n->kind) {
    case ND_STRUCT:
        this->ck_struct_node(n);
        return;
    case ND_ENUM:
        this->ck_enum_node(n);
        return;
    case ND_STATIC_ASSERT: {
        long long v = 0;
        int t = this->ck_expr(n->a);
        (void)t;
        if (!this->ck_const(n->a, &v)) {
            this->ck_error(n, "static assertion expression is not an integer constant expression");
        } else if (v == 0) {
            if (n->name != (char *)0)
                this->ck_error(n, cc_fmt("static assertion failed: %s", n->name));
            else
                this->ck_error(n, "static assertion failed");
        }
        return;
    }
    case ND_TYPEDEF: {
        int prev = g_syms.lookup_current(n->name);
        if (prev >= 0) {
            if (g_syms.at(prev)->kind == SYM_TYPEDEF && g_types.compat(g_syms.at(prev)->type_id, n->type_id))
                return;
            this->ck_error(n, cc_fmt("redefinition of typedef '%s'", n->name));
            diag_note(g_syms.at(prev)->file, g_syms.at(prev)->line, 1, "previous definition is here");
            return;
        }
        g_syms.add(n->name, SYM_TYPEDEF, n->type_id, nid, (const Tok *)0);
        g_syms.at(g_syms.count() - 1)->file = n->file;
        g_syms.at(g_syms.count() - 1)->line = n->line;
        this->typedef_count++;
        return;
    }
    case ND_VAR: {
        int prev = g_syms.lookup_current(n->name);
        int t = n->type_id;
        if (prev >= 0) {
            this->ck_error(n, cc_fmt("redefinition of '%s'", n->name));
            diag_note(g_syms.at(prev)->file, g_syms.at(prev)->line, 1, "previous definition is here");
        } else {
            int kind = (n->n1 & SC_STATIC) ? SYM_VAR : SYM_VAR;
            int sid = g_syms.add(n->name, kind, t, nid, (const Tok *)0);
            g_syms.at(sid)->file = n->file;
            g_syms.at(sid)->line = n->line;
            g_syms.at(sid)->is_static = (n->n1 & SC_STATIC) != 0;
            g_syms.at(sid)->is_extern = (n->n1 & SC_EXTERN) != 0;
            n->sym = sid;
        }
        if (g_types.is_void(t))
            this->ck_error(n, cc_fmt("variable '%s' has incomplete type 'void'", n->name));
        if (n->a >= 0) {
            this->ck_initializer(n->a, t, n);
            /* an incomplete array takes its length from the initializer */
            if (g_types.is_array(t) && g_types.get(t)->array_len >= 0)
                n->type_id = t;
        } else if (t > 0 && g_types.get(t) != (CType *)0 && g_types.get(t)->kind == TY_ARRAY && g_types.get(t)->array_len < 0 &&
                   !(n->n1 & SC_EXTERN) && is_global) {
            this->ck_warn(n, cc_fmt("tentative definition of '%s' with incomplete array type", n->name));
        }
        if (g_types.is_record(t) && !g_types.record_complete(t) && !(n->n1 & SC_EXTERN))
            this->ck_error(n, cc_fmt("variable '%s' has incomplete type '%s'", n->name, g_types.name(t)));
        this->var_count++;
        return;
    }
    case ND_FUNC: {
        int prev = g_syms.lookup_current(n->name);
        int t = n->type_id;
        if (prev >= 0) {
            Sym *s = g_syms.at(prev);
            if (s->kind != SYM_FUNC) {
                this->ck_error(n, cc_fmt("redefinition of '%s' as a different kind of symbol", n->name));
                diag_note(s->file, s->line, 1, "previous definition is here");
            } else if (!g_types.compat(s->type_id, t)) {
                this->ck_error(n, cc_fmt("conflicting types for '%s'", n->name));
                diag_note(s->file, s->line, 1, cc_fmt("previous declaration of '%s' had type '%s'", n->name,
                                                      g_types.name(s->type_id)));
            } else if (n->n3 && g_nodes.get(s->node) != (Node *)0 && g_nodes.get(s->node)->n3) {
                this->ck_error(n, cc_fmt("redefinition of '%s'", n->name));
                diag_note(s->file, s->line, 1, "previous definition is here");
            }
            n->sym = prev;
            if (n->n3)
                g_syms.at(prev)->node = nid;
        } else {
            int sid = g_syms.add(n->name, SYM_FUNC, t, nid, (const Tok *)0);
            g_syms.at(sid)->file = n->file;
            g_syms.at(sid)->line = n->line;
            n->sym = sid;
        }
        if (n->n3) {
            CType *ft = g_types.get(t);
            int i;
            this->cur_ret = ft != (CType *)0 ? ft->base : TY_INT;
            this->cur_func = n->name;
            this->loop_depth = 0;
            this->switch_depth = 0;
            this->label_count = 0;
            this->ck_scope_enter();
            for (i = 0; i < n->nlist; i++) {
                Node *pn = g_nodes.get(n->list[i]);
                int pt;
                if (pn == (Node *)0)
                    continue;
                pt = pn->type_id;
                if (g_types.is_void(pt))
                    this->ck_error(pn, cc_fmt("parameter '%s' has incomplete type 'void'",
                                        pn->name != (char *)0 ? pn->name : "<unnamed>"));
                if (pn->name != (char *)0) {
                    if (g_syms.lookup_current(pn->name) >= 0) {
                        this->ck_error(pn, cc_fmt("redefinition of parameter '%s'", pn->name));
                    } else {
                        int sid = g_syms.add(pn->name, SYM_PARAM, pt, n->list[i], (const Tok *)0);
                        g_syms.at(sid)->file = pn->file;
                        g_syms.at(sid)->line = pn->line;
                        pn->sym = sid;
                    }
                }
            }
            if (n->a >= 0) {
                Node *body = g_nodes.get(n->a);
                int k;
                /* the function body shares the parameter scope */
                for (k = 0; k < body->nlist; k++) {
                    Node *st = g_nodes.get(body->list[k]);
                    if (st != (Node *)0 && (st->kind == ND_VAR || st->kind == ND_TYPEDEF || st->kind == ND_STRUCT ||
                                            st->kind == ND_ENUM || st->kind == ND_STATIC_ASSERT))
                        this->ck_decl(body->list[k], 0);
                    else if (st != (Node *)0)
                        this->ck_stmt(body->list[k]);
                }
            }
            for (i = 0; i < this->label_count; i++) {
                if (this->label_state[i] == 2) {
                    diag_error(n->file, n->line, n->col, cc_fmt("use of undeclared label '%s'", this->labels[i]));
                }
            }
            this->cur_ret = TY_VOID;
            this->cur_func = (const char *)0;
            this->ck_scope_leave();
            this->func_count++;
        }
        return;
    }
    default:
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Statements                                                          */
/* ------------------------------------------------------------------ */

void ck_label_ref(const char *name, int state, Node *at) {
    int i;
    for (i = 0; i < this->label_count; i++) {
        if (cc_streq(this->labels[i], name)) {
            if (state == 1 && this->label_state[i] == 1)
                this->ck_error(at, cc_fmt("duplicate label '%s'", name));
            this->label_state[i] = state;
            return;
        }
    }
    if (this->label_count < CK_MAX_LABELS) {
        this->labels[this->label_count] = cc_strdup(name);
        this->label_state[this->label_count] = state;
        this->label_count++;
    }
}

void ck_stmt(int nid) {
    Node *n = g_nodes.get(nid);
    if (n == (Node *)0)
        return;
    switch (n->kind) {
    case ND_COMPOUND: {
        int i;
        this->ck_scope_enter();
        for (i = 0; i < n->nlist; i++) {
            Node *st = g_nodes.get(n->list[i]);
            if (st == (Node *)0)
                continue;
            if (st->kind == ND_VAR || st->kind == ND_TYPEDEF || st->kind == ND_STRUCT || st->kind == ND_ENUM ||
                st->kind == ND_STATIC_ASSERT)
                this->ck_decl(n->list[i], 0);
            else
                this->ck_stmt(n->list[i]);
        }
        this->ck_scope_leave();
        return;
    }
    case ND_EXPR_STMT:
        this->ck_expr(n->a);
        return;
    case ND_IF: {
        int t = g_types.decay(this->ck_expr(n->a));
        if (!g_types.is_scalar(t))
            this->ck_error(n, cc_fmt("condition must have scalar type (have '%s')", g_types.name(t)));
        this->ck_stmt(n->b);
        if (n->c >= 0)
            this->ck_stmt(n->c);
        return;
    }
    case ND_WHILE: {
        int t = g_types.decay(this->ck_expr(n->a));
        if (!g_types.is_scalar(t))
            this->ck_error(n, cc_fmt("condition must have scalar type (have '%s')", g_types.name(t)));
        this->loop_depth++;
        this->ck_stmt(n->b);
        this->loop_depth--;
        return;
    }
    case ND_DO: {
        int t;
        this->loop_depth++;
        this->ck_stmt(n->a);
        this->loop_depth--;
        t = g_types.decay(this->ck_expr(n->b));
        if (!g_types.is_scalar(t))
            this->ck_error(n, cc_fmt("condition must have scalar type (have '%s')", g_types.name(t)));
        return;
    }
    case ND_FOR: {
        this->ck_scope_enter();
        if (n->a >= 0) {
            Node *init = g_nodes.get(n->a);
            if (init != (Node *)0 && init->kind == ND_COMPOUND) {
                int k;
                for (k = 0; k < init->nlist; k++) {
                    Node *st = g_nodes.get(init->list[k]);
                    if (st != (Node *)0 && (st->kind == ND_VAR || st->kind == ND_TYPEDEF || st->kind == ND_STRUCT ||
                                            st->kind == ND_ENUM))
                        this->ck_decl(init->list[k], 0);
                    else if (st != (Node *)0)
                        this->ck_stmt(init->list[k]);
                }
            } else {
                this->ck_expr(n->a);
            }
        }
        if (n->b >= 0) {
            int t = g_types.decay(this->ck_expr(n->b));
            if (!g_types.is_scalar(t))
                this->ck_error(n, cc_fmt("condition must have scalar type (have '%s')", g_types.name(t)));
        }
        if (n->c >= 0)
            this->ck_expr(n->c);
        this->loop_depth++;
        this->ck_stmt(n->d);
        this->loop_depth--;
        this->ck_scope_leave();
        return;
    }
    case ND_SWITCH: {
        int t = g_types.decay(this->ck_expr(n->a));
        if (!g_types.is_integer(t))
            this->ck_error(n, cc_fmt("switch condition must have integer type (have '%s')", g_types.name(t)));
        if (this->switch_depth < CK_MAX_SWITCH_DEPTH) {
            this->switch_depth++;
            this->case_count[this->switch_depth - 1] = 0;
            this->has_default[this->switch_depth - 1] = 0;
            this->ck_stmt(n->b);
            this->switch_depth--;
        } else {
            this->ck_error(n, "switch statements nested too deeply");
        }
        return;
    }
    case ND_CASE: {
        long long v = 0;
        int t = g_types.decay(this->ck_expr(n->a));
        if (this->switch_depth == 0) {
            this->ck_error(n, "'case' label not within a switch statement");
        } else {
            int depth = this->switch_depth - 1;
            if (!g_types.is_integer(t))
                this->ck_error(n, "'case' label expression must have integer type");
            if (!this->ck_const(n->a, &v)) {
                this->ck_error(n, "'case' label does not reduce to an integer constant");
            } else {
                int i;
                for (i = 0; i < this->case_count[depth]; i++) {
                    if (this->case_vals[depth][i] == v) {
                        this->ck_error(n, cc_fmt("duplicate case value '%lld'", v));
                        break;
                    }
                }
                if (this->case_count[depth] < CK_MAX_CASES) {
                    this->case_vals[depth][this->case_count[depth]] = v;
                    this->case_count[depth]++;
                }
            }
        }
        if (n->b >= 0)
            this->ck_stmt(n->b);
        return;
    }
    case ND_DEFAULT:
        if (this->switch_depth == 0) {
            this->ck_error(n, "'default' label not within a switch statement");
        } else if (this->has_default[this->switch_depth - 1]) {
            this->ck_error(n, "multiple default labels in one switch");
        } else {
            this->has_default[this->switch_depth - 1] = 1;
        }
        if (n->a >= 0)
            this->ck_stmt(n->a);
        return;
    case ND_RETURN: {
        int rt = this->cur_ret;
        if (n->a >= 0) {
            int t = this->ck_expr(n->a);
            if (g_types.is_void(rt)) {
                this->ck_error(n, cc_fmt("void function '%s' should not return a value",
                                   this->cur_func != (const char *)0 ? this->cur_func : "?"));
            } else {
                this->ck_require_assignable(n, rt, t, n->a, "return");
            }
        } else if (!g_types.is_void(rt)) {
            this->ck_warn(n, cc_fmt("non-void function '%s' should return a value",
                              this->cur_func != (const char *)0 ? this->cur_func : "?"));
        }
        return;
    }
    case ND_BREAK:
        if (this->loop_depth == 0 && this->switch_depth == 0)
            this->ck_error(n, "'break' statement not in loop or switch statement");
        return;
    case ND_CONTINUE:
        if (this->loop_depth == 0)
            this->ck_error(n, "'continue' statement not in loop statement");
        return;
    case ND_GOTO:
        this->ck_label_ref(n->name, 2, n);
        return;
    case ND_LABEL:
        this->ck_label_ref(n->name, 1, n);
        if (n->a >= 0)
            this->ck_stmt(n->a);
        return;
    case ND_EMPTY:
        return;
    default:
        /* declarations used as statements at block scope */
        this->ck_decl(nid, 0);
        return;
    }
}

void ck_unit(int root) {
    Node *unit = g_nodes.get(root);
    int i;
    this->cur_ret = TY_VOID;
    this->cur_func = (const char *)0;
    this->loop_depth = 0;
    this->switch_depth = 0;
    g_syms.reset();
    g_syms.scope_enter();
    for (i = 0; i < unit->nlist; i++) {
        this->ck_decl(unit->list[i], 1);
    }
    g_syms.scope_leave();
}
};

Checker g_ck;

/* ccplus output emitters: AST dump, typed JSON, normalized C, typed IR,
 * symbol table and statistics.
 */


/* ------------------------------------------------------------------ */
/* JSON helpers                                                        */
/* ------------------------------------------------------------------ */

static void json_escape(FILE *out, const char *s) {
    int i;
    fputc('"', out);
    if (s != (const char *)0) {
        for (i = 0; s[i] != '\0'; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == '"')
                fputs("\\\"", out);
            else if (c == '\\')
                fputs("\\\\", out);
            else if (c == '\n')
                fputs("\\n", out);
            else if (c == '\t')
                fputs("\\t", out);
            else if (c == '\r')
                fputs("\\r", out);
            else if (c < 0x20)
                fprintf(out, "\\u%04x", c);
            else
                fputc(c, out);
        }
    }
    fputc('"', out);
}

static const char *storage_name(int storage) {
    if (storage & SC_TYPEDEF)
        return "typedef";
    if (storage & SC_EXTERN)
        return "extern";
    if (storage & SC_STATIC)
        return "static";
    if (storage & SC_AUTO)
        return "auto";
    if (storage & SC_REGISTER)
        return "register";
    return "none";
}

/* ------------------------------------------------------------------ */
/* AST dump                                                            */
/* ------------------------------------------------------------------ */

static const char *nd_kind_name(int kind) {
    switch (kind) {
    case ND_UNIT: return "translation_unit";
    case ND_FUNC: return "function";
    case ND_VAR: return "variable";
    case ND_PARAM: return "parameter";
    case ND_TYPEDEF: return "typedef";
    case ND_STRUCT: return "record";
    case ND_ENUM: return "enum";
    case ND_ENUMERATOR: return "enumerator";
    case ND_FIELD: return "field";
    case ND_STATIC_ASSERT: return "static_assert";
    case ND_COMPOUND: return "compound";
    case ND_EXPR_STMT: return "expression_statement";
    case ND_IF: return "if";
    case ND_WHILE: return "while";
    case ND_DO: return "do_while";
    case ND_FOR: return "for";
    case ND_SWITCH: return "switch";
    case ND_CASE: return "case";
    case ND_DEFAULT: return "default";
    case ND_RETURN: return "return";
    case ND_BREAK: return "break";
    case ND_CONTINUE: return "continue";
    case ND_GOTO: return "goto";
    case ND_LABEL: return "label";
    case ND_EMPTY: return "empty";
    case ND_IDENT: return "identifier";
    case ND_INT: return "integer_literal";
    case ND_FLOAT: return "float_literal";
    case ND_CHAR: return "char_literal";
    case ND_STRING: return "string_literal";
    case ND_BINARY: return "binary";
    case ND_UNARY: return "unary";
    case ND_ASSIGN: return "assign";
    case ND_COND: return "conditional";
    case ND_CALL: return "call";
    case ND_INDEX: return "subscript";
    case ND_MEMBER: return "member";
    case ND_CAST: return "cast";
    case ND_SIZEOF_TYPE: return "sizeof_type";
    case ND_SIZEOF_EXPR: return "sizeof_expr";
    case ND_ALIGNOF: return "alignof";
    case ND_INIT_LIST: return "init_list";
    case ND_INIT_ITEM: return "init_item";
    case ND_DESIG: return "designator";
    case ND_COMMA: return "comma";
    case ND_COMPOUND_LIT: return "compound_literal";
    case ND_NOP: return "nop";
    default: return "unknown";
    }
}

static void dump_child_slot(FILE *out, int id, int depth);

static void dump_indent(FILE *out, int depth) {
    int i;
    for (i = 0; i < depth; i++)
        fputs("  ", out);
}

static void dump_node(FILE *out, int nid, int depth) {
    Node *n = g_nodes.get(nid);
    int i;
    if (n == (Node *)0)
        return;
    dump_indent(out, depth);
    if (n->kind == ND_INT || n->kind == ND_CHAR)
        fprintf(out, "%s %lld", nd_kind_name(n->kind), n->ival);
    else if (n->kind == ND_FLOAT)
        fprintf(out, "%s %g", nd_kind_name(n->kind), n->fval);
    else if (n->kind == ND_STRING)
        fprintf(out, "%s \"%s\"", nd_kind_name(n->kind), n->name != (const char *)0 ? n->name : "");
    else if (n->kind == ND_MEMBER && n->name != (const char *)0)
        fprintf(out, "%s %s%s", nd_kind_name(n->kind), n->n1 ? "->" : ".", n->name);
    else if (n->name != (const char *)0)
        fprintf(out, "%s %s", nd_kind_name(n->kind), n->name);
    else
        fprintf(out, "%s", nd_kind_name(n->kind));
    if (n->type_id > 0)
        fprintf(out, " : %s", g_types.name(n->type_id));
    fprintf(out, "  [%s:%d:%d]\n", n->file, n->line, n->col);

    if (n->kind == ND_INT || n->kind == ND_FLOAT || n->kind == ND_CHAR || n->kind == ND_STRING)
        return;

    dump_child_slot(out, n->a, depth + 1);
    dump_child_slot(out, n->b, depth + 1);
    dump_child_slot(out, n->c, depth + 1);
    dump_child_slot(out, n->d, depth + 1);
    for (i = 0; i < n->nlist; i++)
        dump_node(out, n->list[i], depth + 1);
}

static void dump_child_slot(FILE *out, int id, int depth) {
    if (id >= 0)
        dump_node(out, id, depth);
}

/* ------------------------------------------------------------------ */
/* JSON AST                                                            */
/* ------------------------------------------------------------------ */

static void json_node(FILE *out, int nid);

static void json_child(FILE *out, const char *key, int nid) {
    fprintf(out, ",\"%s\":", key);
    if (nid < 0)
        fputs("null", out);
    else
        json_node(out, nid);
}

static void json_list(FILE *out, const char *key, Node *n) {
    int i;
    fprintf(out, ",\"%s\":[", key);
    for (i = 0; i < n->nlist; i++) {
        if (i > 0)
            fputc(',', out);
        json_node(out, n->list[i]);
    }
    fputc(']', out);
}

static void json_node(FILE *out, int nid) {
    Node *n = g_nodes.get(nid);
    if (n == (Node *)0) {
        fputs("null", out);
        return;
    }
    fprintf(out, "{\"kind\":\"%s\"", nd_kind_name(n->kind));
    switch (n->kind) {
    case ND_INT:
        fprintf(out, ",\"value\":%lld", n->ival);
        break;
    case ND_FLOAT:
        fprintf(out, ",\"value\":%.17g", n->fval);
        break;
    case ND_CHAR:
        fprintf(out, ",\"value\":%lld", n->ival);
        break;
    case ND_FLOAT + 1000:
        break;
    case ND_STRING:
        fputs(",\"value\":", out);
        json_escape(out, n->name);
        fprintf(out, ",\"length\":%lld", n->ival);
        break;
    case ND_IDENT:
    case ND_LABEL:
    case ND_GOTO:
        fputs(",\"name\":", out);
        json_escape(out, n->name);
        break;
    case ND_BINARY:
    case ND_ASSIGN:
    case ND_UNARY:
        fputs(",\"op\":", out);
        json_escape(out, n->name);
        break;
    default:
        break;
    }
    if (n->name != (char *)0 && (n->kind == ND_VAR || n->kind == ND_PARAM || n->kind == ND_TYPEDEF ||
                                 n->kind == ND_FIELD || n->kind == ND_ENUMERATOR || n->kind == ND_FUNC ||
                                 n->kind == ND_STRUCT || n->kind == ND_ENUM || n->kind == ND_MEMBER ||
                                 n->kind == ND_DESIG || n->kind == ND_STATIC_ASSERT)) {
        fputs(",\"name\":", out);
        json_escape(out, n->name);
    }
    if (n->type_id > 0) {
        fputs(",\"type\":", out);
        json_escape(out, g_types.name(n->type_id));
    }
    if (n->kind == ND_VAR || n->kind == ND_FUNC)
        fprintf(out, ",\"storage\":\"%s\"", storage_name(n->n1));
    if (n->kind == ND_FUNC)
        fprintf(out, ",\"has_body\":%s", n->n3 ? "true" : "false");
    if (n->kind == ND_STRUCT)
        fprintf(out, ",\"record_kind\":\"%s\"", n->n1 ? "union" : "struct");
    if (n->kind == ND_MEMBER)
        fprintf(out, ",\"arrow\":%s", n->n1 ? "true" : "false");
    if (n->kind == ND_SIZEOF_TYPE || n->kind == ND_SIZEOF_EXPR || n->kind == ND_ALIGNOF)
        fprintf(out, ",\"size\":%lld", n->ival);
    if (n->kind == ND_FIELD && n->n1 >= 0)
        fprintf(out, ",\"bitwidth\":%d", n->n1);
    if (n->kind == ND_ENUMERATOR)
        fprintf(out, ",\"value\":%lld", n->ival);
    fprintf(out, ",\"line\":%d,\"col\":%d", n->line, n->col);

    switch (n->kind) {
    case ND_INT:
    case ND_FLOAT:
    case ND_CHAR:
    case ND_STRING:
    case ND_IDENT:
    case ND_LABEL:
    case ND_GOTO:
    case ND_BREAK:
    case ND_CONTINUE:
    case ND_EMPTY:
    case ND_NOP:
    case ND_PARAM:
    case ND_TYPEDEF:
    case ND_FIELD:
    case ND_ENUMERATOR:
        break;
    case ND_UNARY:
        json_child(out, "operand", n->a);
        break;
    case ND_BINARY:
    case ND_ASSIGN:
    case ND_COMMA:
        json_child(out, "lhs", n->a);
        json_child(out, "rhs", n->b);
        break;
    case ND_COND:
        json_child(out, "cond", n->a);
        json_child(out, "then", n->b);
        json_child(out, "else", n->c);
        break;
    case ND_CAST:
        json_child(out, "expr", n->a);
        break;
    case ND_SIZEOF_TYPE:
    case ND_ALIGNOF:
        break;
    case ND_SIZEOF_EXPR:
        json_child(out, "expr", n->a);
        break;
    case ND_COMPOUND_LIT:
        json_child(out, "init", n->a);
        break;
    case ND_CALL:
        json_child(out, "callee", n->a);
        json_list(out, "args", n);
        break;
    case ND_INDEX:
        json_child(out, "base", n->a);
        json_child(out, "index", n->b);
        break;
    case ND_MEMBER:
        json_child(out, "base", n->a);
        break;
    case ND_INIT_LIST:
        json_list(out, "items", n);
        break;
    case ND_INIT_ITEM:
        json_child(out, "value", n->a);
        json_list(out, "designators", n);
        break;
    case ND_DESIG:
        if (n->n1 == 1)
            json_child(out, "index", n->a);
        break;
    case ND_VAR:
        json_child(out, "init", n->a);
        break;
    case ND_FUNC:
        json_child(out, "body", n->a);
        json_list(out, "params", n);
        break;
    case ND_STRUCT:
    case ND_ENUM:
        json_list(out, "members", n);
        break;
    case ND_UNIT:
        json_list(out, "declarations", n);
        break;
    case ND_COMPOUND:
        json_list(out, "statements", n);
        break;
    case ND_EXPR_STMT:
        json_child(out, "expr", n->a);
        break;
    case ND_IF:
        json_child(out, "cond", n->a);
        json_child(out, "then", n->b);
        json_child(out, "else", n->c);
        break;
    case ND_WHILE:
        json_child(out, "cond", n->a);
        json_child(out, "body", n->b);
        break;
    case ND_DO:
        json_child(out, "body", n->a);
        json_child(out, "cond", n->b);
        break;
    case ND_FOR:
        json_child(out, "init", n->a);
        json_child(out, "cond", n->b);
        json_child(out, "step", n->c);
        json_child(out, "body", n->d);
        break;
    case ND_SWITCH:
        json_child(out, "cond", n->a);
        json_child(out, "body", n->b);
        break;
    case ND_CASE:
        json_child(out, "value", n->a);
        json_child(out, "stmt", n->b);
        break;
    case ND_DEFAULT:
        json_child(out, "stmt", n->a);
        break;
    case ND_RETURN:
        json_child(out, "value", n->a);
        break;
    case ND_STATIC_ASSERT:
        json_child(out, "expr", n->a);
        break;
    default:
        break;
    }
    fputc('}', out);
}

static void emit_json(FILE *out, const char *path, int unit_id) {
    Node *unit = g_nodes.get(unit_id);
    int i;
    fputs("{\n", out);
    fputs("  \"tool\":\"ccplus\",\n  \"version\":\"" CC_VERSION "\",\n  \"file\":", out);
    json_escape(out, path);
    fprintf(out, ",\n  \"error_count\":%d,\n  \"warning_count\":%d,\n", g_diags.error_total(), g_diags.warn_total());
    fputs("  \"diagnostics\":[", out);
    for (i = 0; i < g_diags.count(); i++) {
        DiagEntry *d = g_diags.at(i);
        if (i > 0)
            fputc(',', out);
        fprintf(out, "{\"severity\":\"%s\",\"file\":", g_diags.kind_name(d->kind));
        json_escape(out, d->file);
        fprintf(out, ",\"line\":%d,\"col\":%d,\"message\":", d->line, d->col);
        json_escape(out, d->msg);
        fputc('}', out);
    }
    fputs("],\n  \"records\":[", out);
    for (i = 0; i < g_recs.count(); i++) {
        Record *r = g_recs.at(i);
        int k;
        if (i > 0)
            fputc(',', out);
        fprintf(out, "{\"kind\":\"%s\",\"tag\":", r->kind == REC_STRUCT ? "struct" : (r->kind == REC_UNION ? "union" : "enum"));
        if (r->tag != (char *)0)
            json_escape(out, r->tag);
        else
            fputs("null", out);
        fprintf(out, ",\"complete\":%s,\"size\":%d,\"fields\":[", r->complete ? "true" : "false", r->size);
        for (k = 0; k < r->nfields; k++) {
            if (k > 0)
                fputc(',', out);
            fputs("{\"name\":", out);
            if (r->fields[k].name != (char *)0)
                json_escape(out, r->fields[k].name);
            else
                fputs("null", out);
            fputs(",\"type\":", out);
            json_escape(out, g_types.name(r->fields[k].type_id));
            if (r->fields[k].bitwidth >= 0)
                fprintf(out, ",\"bitwidth\":%d", r->fields[k].bitwidth);
            fputc('}', out);
        }
        fputs("]}", out);
    }
    fputs("],\n  \"declarations\":[", out);
    if (unit != (Node *)0) {
        for (i = 0; i < unit->nlist; i++) {
            if (i > 0)
                fputc(',', out);
            json_node(out, unit->list[i]);
        }
    }
    fputs("]\n}\n", out);
}

/* ------------------------------------------------------------------ */
/* Normalized C emitter                                                */
/* ------------------------------------------------------------------ */

static void emit_c_expr(FILE *out, int nid);
static void emit_c_stmt(FILE *out, int nid, int depth);
static void emit_c_decl(FILE *out, int nid);
static void emit_c_init(FILE *out, int nid);

static void emit_c_expr(FILE *out, int nid) {
    Node *n = g_nodes.get(nid);
    int i;
    if (n == (Node *)0) {
        fputs("0", out);
        return;
    }
    switch (n->kind) {
    case ND_IDENT:
        fputs(n->name, out);
        return;
    case ND_INT:
        fprintf(out, "%lld%s", n->ival, n->n1 ? "U" : "");
        return;
    case ND_FLOAT:
        fprintf(out, "%.17g", n->fval);
        return;
    case ND_CHAR:
        fprintf(out, "%lld", n->ival);
        return;
    case ND_STRING:
        fputs("\"", out);
        fputs(n->name != (const char *)0 ? n->name : "", out);
        fputs("\"", out);
        return;
    case ND_BINARY:
        fputs("(", out);
        emit_c_expr(out, n->a);
        fprintf(out, " %s ", n->name);
        emit_c_expr(out, n->b);
        fputs(")", out);
        return;
    case ND_ASSIGN:
        fputs("(", out);
        emit_c_expr(out, n->a);
        fprintf(out, " %s ", n->name);
        emit_c_expr(out, n->b);
        fputs(")", out);
        return;
    case ND_COMMA:
        fputs("(", out);
        emit_c_expr(out, n->a);
        fputs(", ", out);
        emit_c_expr(out, n->b);
        fputs(")", out);
        return;
    case ND_COND:
        fputs("(", out);
        emit_c_expr(out, n->a);
        fputs(" ? ", out);
        emit_c_expr(out, n->b);
        fputs(" : ", out);
        emit_c_expr(out, n->c);
        fputs(")", out);
        return;
    case ND_UNARY:
        if (cc_streq(n->name, "post++") || cc_streq(n->name, "post--")) {
            fputs("(", out);
            emit_c_expr(out, n->a);
            fputs(cc_streq(n->name, "post++") ? "++" : "--", out);
            fputs(")", out);
            return;
        }
        if (cc_streq(n->name, "pre++") || cc_streq(n->name, "pre--")) {
            fputs(cc_streq(n->name, "pre++") ? "(++" : "(--", out);
            emit_c_expr(out, n->a);
            fputs(")", out);
            return;
        }
        fputs("(", out);
        fputs(n->name, out);
        if (cc_streq(n->name, "sizeof") || cc_streq(n->name, "sizeof"))
            fputs(" ", out);
        emit_c_expr(out, n->a);
        fputs(")", out);
        return;
    case ND_CALL:
        emit_c_expr(out, n->a);
        fputs("(", out);
        for (i = 0; i < n->nlist; i++) {
            if (i > 0)
                fputs(", ", out);
            emit_c_expr(out, n->list[i]);
        }
        fputs(")", out);
        return;
    case ND_INDEX:
        fputs("(", out);
        emit_c_expr(out, n->a);
        fputs(")[", out);
        emit_c_expr(out, n->b);
        fputs("]", out);
        return;
    case ND_MEMBER:
        fputs("(", out);
        emit_c_expr(out, n->a);
        fputs(n->n1 ? ")->" : ").", out);
        fputs(n->name, out);
        return;
    case ND_CAST: {
        StrBuf sb;
        sb.init();
        g_types.name_decl(n->type_id, "", &sb);
        fprintf(out, "((%s)", sb.cstr());
        sb.free_all();
        emit_c_expr(out, n->a);
        fputs(")", out);
        return;
    }
    case ND_SIZEOF_TYPE: {
        StrBuf sb;
        sb.init();
        g_types.name_decl(n->type_id, "", &sb);
        fprintf(out, "(sizeof(%s))", sb.cstr());
        sb.free_all();
        return;
    }
    case ND_SIZEOF_EXPR:
        fputs("(sizeof ", out);
        emit_c_expr(out, n->a);
        fputs(")", out);
        return;
    case ND_ALIGNOF: {
        StrBuf sb;
        sb.init();
        g_types.name_decl(n->type_id, "", &sb);
        fprintf(out, "(_Alignof(%s))", sb.cstr());
        sb.free_all();
        return;
    }
    case ND_INIT_LIST:
        fputs("{", out);
        for (i = 0; i < n->nlist; i++) {
            if (i > 0)
                fputs(", ", out);
            emit_c_init(out, n->list[i]);
        }
        fputs("}", out);
        return;
    case ND_COMPOUND_LIT: {
        StrBuf sb;
        sb.init();
        g_types.name_decl(n->type_id, "", &sb);
        fprintf(out, "((%s)", sb.cstr());
        sb.free_all();
        emit_c_init(out, n->a);
        fputs(")", out);
        return;
    }
    case ND_NOP:
        fputs("0", out);
        return;
    default:
        fputs("/* unsupported */", out);
        return;
    }
}

static void emit_c_init(FILE *out, int nid) {
    Node *n = g_nodes.get(nid);
    int i;
    if (n == (Node *)0)
        return;
    if (n->kind == ND_INIT_LIST) {
        fputs("{", out);
        for (i = 0; i < n->nlist; i++) {
            if (i > 0)
                fputs(", ", out);
            emit_c_init(out, n->list[i]);
        }
        fputs("}", out);
        return;
    }
    if (n->kind == ND_INIT_ITEM) {
        int k;
        for (k = 0; k < n->nlist; k++) {
            Node *dg = g_nodes.get(n->list[k]);
            if (dg == (Node *)0)
                continue;
            if (dg->n1 == 0)
                fprintf(out, ".%s = ", dg->name);
            else {
                fputs("[", out);
                emit_c_expr(out, dg->a);
                fputs("] = ", out);
            }
        }
        if (n->a >= 0)
            emit_c_init(out, n->a);
        else
            fputs("0", out);
        return;
    }
    emit_c_expr(out, nid);
}

static void emit_c_indent(FILE *out, int depth) {
    int i;
    for (i = 0; i < depth; i++)
        fputs("    ", out);
}

static const char *nd_store_prefix(int storage) {
    if (storage & SC_STATIC)
        return "static ";
    if (storage & SC_EXTERN)
        return "extern ";
    if (storage & SC_INLINE)
        return "inline ";
    if (storage & SC_REGISTER)
        return "register ";
    if (storage & SC_AUTO)
        return "auto ";
    return "";
}

/* Print a declaration line: "<type> <name>" using the C declarator syntax. */
static void type_decl_string(int ty, const char *name, StrBuf *sb) {
    g_types.name_decl(ty, name == (const char *)0 ? "" : name, sb);
}

static void emit_c_func_signature(FILE *out, Node *fn, int with_names) {
    CType *ft = g_types.get(fn->type_id);
    StrBuf sb;
    int i;
    sb.init();
    if (ft != (CType *)0) {
        g_types.name_decl(ft->base, "", &sb);
    } else {
        sb.append("int");
    }
    fputs(nd_store_prefix(fn->n1), out);
    fprintf(out, "%s %s(", sb.cstr(), fn->name);
    sb.free_all();
    if (ft != (CType *)0 && fn->n3) {
        for (i = 0; i < fn->nlist; i++) {
            Node *pn = g_nodes.get(fn->list[i]);
            if (i > 0)
                fputs(", ", out);
            if (pn == (Node *)0)
                continue;
            sb.init();
            g_types.name_decl(pn->type_id, with_names && pn->name != (char *)0 ? pn->name : "", &sb);
            fputs(sb.cstr(), out);
            sb.free_all();
        }
        if (ft->variadic) {
            if (fn->nlist > 0)
                fputs(", ", out);
            fputs("...", out);
        }
    } else if (ft != (CType *)0) {
        if (ft->nparams == 0 && !ft->has_proto) {
            /* unprototyped */
        } else {
            for (i = 0; i < ft->nparams; i++) {
                if (i > 0)
                    fputs(", ", out);
                sb.init();
                g_types.name_decl(ft->params[i], "", &sb);
                fputs(sb.cstr(), out);
                sb.free_all();
            }
            if (ft->variadic) {
                if (ft->nparams > 0)
                    fputs(", ", out);
                fputs("...", out);
            }
        }
    }
    fputs(")", out);
}

static void emit_c_stmt(FILE *out, int nid, int depth) {
    Node *n = g_nodes.get(nid);
    int i;
    if (n == (Node *)0)
        return;
    switch (n->kind) {
    case ND_COMPOUND:
        fputs("{\n", out);
        for (i = 0; i < n->nlist; i++) {
            Node *st = g_nodes.get(n->list[i]);
            if (st == (Node *)0)
                continue;
            if (st->kind == ND_VAR || st->kind == ND_TYPEDEF || st->kind == ND_STRUCT || st->kind == ND_ENUM ||
                st->kind == ND_STATIC_ASSERT) {
                emit_c_indent(out, depth + 1);
                emit_c_decl(out, n->list[i]);
            } else {
                emit_c_indent(out, depth + 1);
                emit_c_stmt(out, n->list[i], depth + 1);
            }
        }
        emit_c_indent(out, depth);
        fputs("}\n", out);
        return;
    case ND_EXPR_STMT:
        emit_c_expr(out, n->a);
        fputs(";\n", out);
        return;
    case ND_IF:
        fputs("if (", out);
        emit_c_expr(out, n->a);
        fputs(")\n", out);
        emit_c_indent(out, depth);
        emit_c_stmt(out, n->b, depth);
        if (n->c >= 0) {
            emit_c_indent(out, depth);
            fputs("else\n", out);
            emit_c_indent(out, depth);
            emit_c_stmt(out, n->c, depth);
        }
        return;
    case ND_WHILE:
        fputs("while (", out);
        emit_c_expr(out, n->a);
        fputs(")\n", out);
        emit_c_indent(out, depth);
        emit_c_stmt(out, n->b, depth);
        return;
    case ND_DO:
        fputs("do\n", out);
        emit_c_indent(out, depth);
        emit_c_stmt(out, n->a, depth);
        emit_c_indent(out, depth);
        fputs("while (", out);
        emit_c_expr(out, n->b);
        fputs(");\n", out);
        return;
    case ND_FOR: {
        fputs("for (", out);
        if (n->a >= 0) {
            Node *init = g_nodes.get(n->a);
            if (init != (Node *)0 && init->kind == ND_COMPOUND) {
                if (init->nlist > 0 && g_nodes.get(init->list[0]) != (Node *)0 && g_nodes.get(init->list[0])->kind == ND_VAR) {
                    Node *vn = g_nodes.get(init->list[0]);
                    StrBuf sb;
                    sb.init();
                    g_types.name_decl(vn->type_id, vn->name, &sb);
                    fputs(sb.cstr(), out);
                    sb.free_all();
                    if (vn->a >= 0) {
                        fputs(" = ", out);
                        emit_c_init(out, vn->a);
                    }
                } else {
                    emit_c_expr(out, n->a);
                }
            } else {
                emit_c_expr(out, n->a);
            }
        }
        fputs("; ", out);
        if (n->b >= 0)
            emit_c_expr(out, n->b);
        fputs("; ", out);
        if (n->c >= 0)
            emit_c_expr(out, n->c);
        fputs(")\n", out);
        emit_c_indent(out, depth);
        emit_c_stmt(out, n->d, depth);
        return;
    }
    case ND_SWITCH:
        fputs("switch (", out);
        emit_c_expr(out, n->a);
        fputs(")\n", out);
        emit_c_indent(out, depth);
        emit_c_stmt(out, n->b, depth);
        return;
    case ND_CASE:
        fputs("case ", out);
        emit_c_expr(out, n->a);
        fputs(":\n", out);
        if (n->b >= 0) {
            emit_c_indent(out, depth);
            emit_c_stmt(out, n->b, depth);
        }
        return;
    case ND_DEFAULT:
        fputs("default:\n", out);
        if (n->a >= 0) {
            emit_c_indent(out, depth);
            emit_c_stmt(out, n->a, depth);
        }
        return;
    case ND_RETURN:
        if (n->a >= 0) {
            fputs("return ", out);
            emit_c_expr(out, n->a);
            fputs(";\n", out);
        } else {
            fputs("return;\n", out);
        }
        return;
    case ND_BREAK:
        fputs("break;\n", out);
        return;
    case ND_CONTINUE:
        fputs("continue;\n", out);
        return;
    case ND_GOTO:
        fprintf(out, "goto %s;\n", n->name);
        return;
    case ND_LABEL:
        fprintf(out, "%s:\n", n->name);
        if (n->a >= 0)
            emit_c_stmt(out, n->a, depth);
        return;
    case ND_EMPTY:
        fputs(";\n", out);
        return;
    default:
        emit_c_expr(out, nid);
        fputs(";\n", out);
        return;
    }
}

/* record ids that are emitted inline through an anonymous typedef */
static int g_claimed_records[512];
static int g_claimed_count = 0;

static void scan_claimed(Node *unit) {
    int i;
    g_claimed_count = 0;
    for (i = 0; i < unit->nlist; i++) {
        Node *n = g_nodes.get(unit->list[i]);
        if (n != (Node *)0 && n->kind == ND_TYPEDEF) {
            CType *t = g_types.get(n->type_id);
            if (t != (CType *)0 && (t->kind == TY_STRUCT || t->kind == TY_UNION || t->kind == TY_ENUM)) {
                Record *r = g_recs.get(t->record);
                if (r != (Record *)0 && r->tag == (char *)0 && g_claimed_count < 512)
                    g_claimed_records[g_claimed_count++] = t->record;
            }
        }
    }
}

static int record_claimed(int rid) {
    int i;
    for (i = 0; i < g_claimed_count; i++) {
        if (g_claimed_records[i] == rid)
            return 1;
    }
    return 0;
}

static void emit_c_fields(FILE *out, int rid, int depth);

/* Print one field declaration; anonymous aggregate field types are expanded
 * inline so the regenerated C stays self-contained. */
static void emit_c_field(FILE *out, int type_id, const char *name, int bitwidth, int depth) {
    CType *t = g_types.get(type_id);
    StrBuf sb;
    if (t != (CType *)0 && (t->kind == TY_STRUCT || t->kind == TY_UNION)) {
        Record *r = g_recs.get(t->record);
        if (r != (Record *)0 && r->tag == (char *)0 && r->complete) {
            fputs(t->kind == TY_UNION ? "union {\n" : "struct {\n", out);
            emit_c_fields(out, t->record, depth + 1);
            emit_c_indent(out, depth);
            fputs("}", out);
            if (name != (const char *)0) {
                fputs(" ", out);
                fputs(name, out);
            }
            fputs(";\n", out);
            return;
        }
    }
    emit_c_indent(out, depth);
    sb.init();
    g_types.name_decl(type_id, name == (const char *)0 ? "" : name, &sb);
    fputs(sb.cstr(), out);
    sb.free_all();
    if (bitwidth >= 0)
        fprintf(out, " : %d", bitwidth);
    fputs(";\n", out);
}

static void emit_c_fields(FILE *out, int rid, int depth) {
    Record *r = g_recs.get(rid);
    int i;
    if (r == (Record *)0)
        return;
    for (i = 0; i < r->nfields; i++)
        emit_c_field(out, r->fields[i].type_id, r->fields[i].name, r->fields[i].bitwidth, depth);
}

static void emit_c_record_body(FILE *out, Node *n, int depth) {
    int i;
    int rid = n->n3;
    Record *r = g_recs.get(rid);
    fputs(n->n1 ? "union " : "struct ", out);
    if (r != (Record *)0 && r->tag != (char *)0)
        fputs(r->tag, out);
    fputs(" {\n", out);
    for (i = 0; i < n->nlist; i++) {
        Node *f = g_nodes.get(n->list[i]);
        if (f == (Node *)0 || f->kind != ND_FIELD)
            continue;
        emit_c_field(out, f->type_id, f->name, f->n1, depth + 1);
    }
    emit_c_indent(out, depth);
    fputs("};\n", out);
}

static void emit_c_decl(FILE *out, int nid) {
    Node *n = g_nodes.get(nid);
    if (n == (Node *)0)
        return;
    switch (n->kind) {
    case ND_STRUCT: {
        if (record_claimed(n->n3))
            return;
        emit_c_record_body(out, n, 0);
        return;
    }
    case ND_ENUM: {
        int i;
        fputs("enum ", out);
        if (n->name != (char *)0)
            fputs(n->name, out);
        fputs(" { ", out);
        for (i = 0; i < n->nlist; i++) {
            Node *e = g_nodes.get(n->list[i]);
            if (i > 0)
                fputs(", ", out);
            if (e != (Node *)0)
                fprintf(out, "%s = %lld", e->name, e->ival);
        }
        fputs(" };\n", out);
        return;
    }
    case ND_TYPEDEF: {
        CType *t = g_types.get(n->type_id);
        StrBuf sb;
        if (t != (CType *)0 && (t->kind == TY_STRUCT || t->kind == TY_UNION) && !record_claimed(t->record) &&
            g_recs.get(t->record) != (Record *)0 && g_recs.get(t->record)->tag == (char *)0 &&
            g_recs.get(t->record)->complete) {
            /* anonymous aggregate typedef: print the body inline */
            int i;
            Record *r = g_recs.get(t->record);
            fputs("typedef ", out);
            fputs(t->kind == TY_UNION ? "union {\n" : "struct {\n", out);
            if (r != (Record *)0)
                emit_c_fields(out, t->record, 1);
            (void)i;
            fprintf(out, "} %s;\n", n->name);
            return;
        }
        sb.init();
        g_types.name_decl(n->type_id, n->name, &sb);
        fprintf(out, "typedef %s;\n", sb.cstr());
        sb.free_all();
        return;
    }
    case ND_VAR: {
        StrBuf sb;
        sb.init();
        g_types.name_decl(n->type_id, n->name, &sb);
        fprintf(out, "%s%s", nd_store_prefix(n->n1), sb.cstr());
        sb.free_all();
        if (n->a >= 0) {
            fputs(" = ", out);
            emit_c_init(out, n->a);
        }
        fputs(";\n", out);
        return;
    }
    case ND_FUNC:
        emit_c_func_signature(out, n, 1);
        if (n->n3) {
            fputs("\n", out);
            emit_c_stmt(out, n->a, 0);
            fputs("\n", out);
        } else {
            fputs(";\n", out);
        }
        return;
    case ND_STATIC_ASSERT:
        fputs("_Static_assert(", out);
        if (n->a >= 0)
            emit_c_expr(out, n->a);
        fputs(", \"", out);
        fputs(n->name != (char *)0 ? n->name : "assertion", out);
        fputs("\");\n", out);
        return;
    default:
        return;
    }
}

static void emit_c(FILE *out, int unit_id) {
    Node *unit = g_nodes.get(unit_id);
    int i;
    if (unit == (Node *)0)
        return;
    scan_claimed(unit);
    fputs("/* generated by ccplus --emit-c */\n", out);
    for (i = 0; i < unit->nlist; i++)
        emit_c_decl(out, unit->list[i]);
}

/* ------------------------------------------------------------------ */
/* Typed IR (S-expression tree)                                        */
/* ------------------------------------------------------------------ */

static void ir_expr(FILE *out, int nid);
static void ir_stmt(FILE *out, int nid, int depth);

static void ir_indent(FILE *out, int depth) {
    int i;
    for (i = 0; i < depth; i++)
        fputs("  ", out);
}

static void ir_expr(FILE *out, int nid) {
    Node *n = g_nodes.get(nid);
    int i;
    if (n == (Node *)0) {
        fputs("nil", out);
        return;
    }
    switch (n->kind) {
    case ND_IDENT:
        fprintf(out, "%s:%s", n->name, g_types.name(n->type_id));
        return;
    case ND_INT:
    case ND_CHAR:
        fprintf(out, "%lld:%s", n->ival, g_types.name(n->type_id));
        return;
    case ND_FLOAT:
        fprintf(out, "%.17g:%s", n->fval, g_types.name(n->type_id));
        return;
    case ND_STRING:
        fputs("\"", out);
        fputs(n->name, out);
        fprintf(out, "\":%s", g_types.name(n->type_id));
        return;
    case ND_BINARY:
        fprintf(out, "(%s:%s ", n->name, g_types.name(n->type_id));
        ir_expr(out, n->a);
        fputs(" ", out);
        ir_expr(out, n->b);
        fputs(")", out);
        return;
    case ND_ASSIGN:
        fprintf(out, "(%s:%s ", n->name, g_types.name(n->type_id));
        ir_expr(out, n->a);
        fputs(" ", out);
        ir_expr(out, n->b);
        fputs(")", out);
        return;
    case ND_COMMA:
        fputs("(comma ", out);
        ir_expr(out, n->a);
        fputs(" ", out);
        ir_expr(out, n->b);
        fputs(")", out);
        return;
    case ND_COND:
        fputs("(cond ", out);
        ir_expr(out, n->a);
        fputs(" ", out);
        ir_expr(out, n->b);
        fputs(" ", out);
        ir_expr(out, n->c);
        fputs(")", out);
        return;
    case ND_UNARY:
        fprintf(out, "(%s:%s ", n->name, g_types.name(n->type_id));
        ir_expr(out, n->a);
        fputs(")", out);
        return;
    case ND_CALL:
        fprintf(out, "(call:%s ", g_types.name(n->type_id));
        ir_expr(out, n->a);
        for (i = 0; i < n->nlist; i++) {
            fputs(" ", out);
            ir_expr(out, n->list[i]);
        }
        fputs(")", out);
        return;
    case ND_INDEX:
        fprintf(out, "(index:%s ", g_types.name(n->type_id));
        ir_expr(out, n->a);
        fputs(" ", out);
        ir_expr(out, n->b);
        fputs(")", out);
        return;
    case ND_MEMBER:
        fprintf(out, "(%s:%s ", n->n1 ? "arrow" : "dot", g_types.name(n->type_id));
        ir_expr(out, n->a);
        fprintf(out, " %s)", n->name);
        return;
    case ND_CAST:
        fprintf(out, "(cast:%s ", g_types.name(n->type_id));
        ir_expr(out, n->a);
        fputs(")", out);
        return;
    case ND_SIZEOF_TYPE:
        fprintf(out, "(sizeof:%s = %lld)", g_types.name(n->type_id), n->ival);
        return;
    case ND_SIZEOF_EXPR:
        fprintf(out, "(sizeof:%s = %lld ", g_types.name(n->type_id), n->ival);
        ir_expr(out, n->a);
        fputs(")", out);
        return;
    case ND_ALIGNOF:
        fprintf(out, "(alignof:%s = %lld)", g_types.name(n->type_id), n->ival);
        return;
    case ND_INIT_LIST:
        fputs("(init-list", out);
        for (i = 0; i < n->nlist; i++) {
            fputs(" ", out);
            ir_expr(out, n->list[i]);
        }
        fputs(")", out);
        return;
    case ND_INIT_ITEM:
        fputs("(init-item ", out);
        if (n->a >= 0)
            ir_expr(out, n->a);
        else
            fputs("nil", out);
        fputs(")", out);
        return;
    case ND_COMPOUND_LIT:
        fprintf(out, "(compound-lit:%s ", g_types.name(n->type_id));
        ir_expr(out, n->a);
        fputs(")", out);
        return;
    case ND_NOP:
        fputs("nop", out);
        return;
    default:
        fprintf(out, "(node-%d)", n->kind);
        return;
    }
}

static void ir_decl(FILE *out, int nid, int depth);

static void ir_stmt(FILE *out, int nid, int depth) {
    Node *n = g_nodes.get(nid);
    int i;
    if (n == (Node *)0)
        return;
    switch (n->kind) {
    case ND_COMPOUND:
        fputs("(block\n", out);
        for (i = 0; i < n->nlist; i++) {
            ir_indent(out, depth + 1);
            ir_stmt(out, n->list[i], depth + 1);
            fputs("\n", out);
        }
        ir_indent(out, depth);
        fputs(")", out);
        return;
    case ND_EXPR_STMT:
        ir_expr(out, n->a);
        return;
    case ND_IF:
        fputs("(if ", out);
        ir_expr(out, n->a);
        fputs("\n", out);
        ir_indent(out, depth + 1);
        ir_stmt(out, n->b, depth + 1);
        if (n->c >= 0) {
            fputs("\n", out);
            ir_indent(out, depth + 1);
            fputs("(else ", out);
            ir_stmt(out, n->c, depth + 1);
            fputs(")", out);
        }
        fputs(")", out);
        return;
    case ND_WHILE:
        fputs("(while ", out);
        ir_expr(out, n->a);
        fputs("\n", out);
        ir_indent(out, depth + 1);
        ir_stmt(out, n->b, depth + 1);
        fputs(")", out);
        return;
    case ND_DO:
        fputs("(do-while ", out);
        ir_stmt(out, n->a, depth + 1);
        fputs("\n", out);
        ir_indent(out, depth + 1);
        ir_expr(out, n->b);
        fputs(")", out);
        return;
    case ND_FOR:
        fputs("(for ", out);
        if (n->a >= 0)
            ir_stmt(out, n->a, depth + 1);
        else
            fputs("nil", out);
        fputs("\n", out);
        ir_indent(out, depth + 1);
        if (n->b >= 0)
            ir_expr(out, n->b);
        else
            fputs("nil", out);
        fputs("\n", out);
        ir_indent(out, depth + 1);
        if (n->c >= 0)
            ir_expr(out, n->c);
        else
            fputs("nil", out);
        fputs("\n", out);
        ir_indent(out, depth + 1);
        ir_stmt(out, n->d, depth + 1);
        fputs(")", out);
        return;
    case ND_SWITCH:
        fputs("(switch ", out);
        ir_expr(out, n->a);
        fputs("\n", out);
        ir_indent(out, depth + 1);
        ir_stmt(out, n->b, depth + 1);
        fputs(")", out);
        return;
    case ND_CASE:
        fputs("(case ", out);
        ir_expr(out, n->a);
        if (n->b >= 0) {
            fputs("\n", out);
            ir_indent(out, depth + 1);
            ir_stmt(out, n->b, depth + 1);
        }
        fputs(")", out);
        return;
    case ND_DEFAULT:
        fputs("(default", out);
        if (n->a >= 0) {
            fputs("\n", out);
            ir_indent(out, depth + 1);
            ir_stmt(out, n->a, depth + 1);
        }
        fputs(")", out);
        return;
    case ND_RETURN:
        fputs("(return", out);
        if (n->a >= 0) {
            fputs(" ", out);
            ir_expr(out, n->a);
        }
        fputs(")", out);
        return;
    case ND_BREAK:
        fputs("(break)", out);
        return;
    case ND_CONTINUE:
        fputs("(continue)", out);
        return;
    case ND_GOTO:
        fprintf(out, "(goto %s)", n->name);
        return;
    case ND_LABEL:
        fprintf(out, "(label %s ", n->name);
        if (n->a >= 0)
            ir_stmt(out, n->a, depth + 1);
        fputs(")", out);
        return;
    case ND_EMPTY:
        fputs("(empty)", out);
        return;
    case ND_VAR:
    case ND_TYPEDEF:
    case ND_STRUCT:
    case ND_ENUM:
    case ND_STATIC_ASSERT:
        ir_decl(out, nid, depth);
        return;
    default:
        ir_expr(out, nid);
        return;
    }
}

static void ir_decl(FILE *out, int nid, int depth) {
    Node *n = g_nodes.get(nid);
    if (n == (Node *)0)
        return;
    switch (n->kind) {
    case ND_VAR:
        fprintf(out, "(var %s:%s", n->name, g_types.name(n->type_id));
        if (n->n1)
            fprintf(out, " storage=%s", storage_name(n->n1));
        if (n->a >= 0) {
            fputs(" = ", out);
            ir_expr(out, n->a);
        }
        fputs(")", out);
        return;
    case ND_TYPEDEF:
        fprintf(out, "(typedef %s = %s)", n->name, g_types.name(n->type_id));
        return;
    case ND_STRUCT:
        fprintf(out, "(%s %s", n->n1 ? "union" : "struct", n->name != (char *)0 ? n->name : "<anonymous>");
        {
            int i;
            for (i = 0; i < n->nlist; i++) {
                Node *f = g_nodes.get(n->list[i]);
                if (f == (Node *)0)
                    continue;
                fprintf(out, " (%s:%s)", f->name != (char *)0 ? f->name : "<anon>", g_types.name(f->type_id));
            }
        }
        fputs(")", out);
        return;
    case ND_ENUM: {
        int i;
        fprintf(out, "(enum %s", n->name != (char *)0 ? n->name : "<anonymous>");
        for (i = 0; i < n->nlist; i++) {
            Node *e = g_nodes.get(n->list[i]);
            if (e != (Node *)0)
                fprintf(out, " (%s = %lld)", e->name, e->ival);
        }
        fputs(")", out);
        return;
    }
    case ND_STATIC_ASSERT:
        fputs("(static-assert ", out);
        if (n->a >= 0)
            ir_expr(out, n->a);
        fputs(")", out);
        return;
    default:
        return;
    }
}

static void emit_ir(FILE *out, const char *path, int unit_id) {
    Node *unit = g_nodes.get(unit_id);
    int i;
    if (unit == (Node *)0)
        return;
    fprintf(out, "; ccplus typed IR for %s\n", path);
    fputs("(module\n", out);
    for (i = 0; i < unit->nlist; i++) {
        Node *n = g_nodes.get(unit->list[i]);
        if (n == (Node *)0)
            continue;
        if (n->kind == ND_FUNC) {
            CType *ft = g_types.get(n->type_id);
            int k;
            if (n->n3) {
                fprintf(out, "  (func %s -> %s (params", n->name,
                        ft != (CType *)0 ? g_types.name(ft->base) : "int");
                for (k = 0; k < n->nlist; k++) {
                    Node *pn = g_nodes.get(n->list[k]);
                    if (pn != (Node *)0)
                        fprintf(out, " (%s:%s)", pn->name != (char *)0 ? pn->name : "<unnamed>",
                                g_types.name(pn->type_id));
                }
                fputs(")\n", out);
                if (n->a >= 0) {
                    fputs("    ", out);
                    ir_stmt(out, n->a, 2);
                    fputs(")\n", out);
                }
            } else {
                fprintf(out, "  (func-decl %s : %s)\n", n->name, g_types.name(n->type_id));
            }
        } else {
            fputs("  ", out);
            ir_decl(out, unit->list[i], 1);
            fputs("\n", out);
        }
    }
    fputs(")\n", out);
}

/* ------------------------------------------------------------------ */
/* Symbol table dump                                                   */
/* ------------------------------------------------------------------ */

static const char *sym_kind_name(int kind) {
    if (kind == SYM_VAR)
        return "var";
    if (kind == SYM_FUNC)
        return "func";
    if (kind == SYM_TYPEDEF)
        return "typedef";
    if (kind == SYM_ENUM_CONST)
        return "enum-const";
    if (kind == SYM_PARAM)
        return "param";
    return "?";
}

static void emit_symbols(FILE *out) {
    int i;
    int last_depth = -1;
    for (i = 0; i < g_syms.log_count(); i++) {
        Sym *s = g_syms.log_ptr(i);
        if (s->scope_depth != last_depth) {
            fprintf(out, "scope %d:\n", s->scope_depth);
            last_depth = s->scope_depth;
        }
        if (s->kind == SYM_ENUM_CONST)
            fprintf(out, "  %-9s %-24s %s = %lld\n", sym_kind_name(s->kind), s->name, g_types.name(s->type_id), s->val);
        else
            fprintf(out, "  %-9s %-24s %s\n", sym_kind_name(s->kind), s->name, g_types.name(s->type_id));
    }
}

/* ccplus — a C11/C17 compiler frontend written in Modern C+.
 *
 * Pipeline: preprocess -> lex -> parse -> semantic analysis / type check ->
 * diagnostics and structured output (AST dump, typed JSON, normalized C,
 * typed IR, symbol table, statistics).
 */

/* ------------------------------------------------------------------ */
/* Options                                                             */
/* ------------------------------------------------------------------ */

class Options {
    int opt_preprocess;
    int opt_tokens;
    int opt_dump_ast;
    int opt_json;
    int opt_ir;
    int opt_c;
    int opt_symbols;
    int opt_stats;
    int opt_verbose;
    int opt_diag_jsonl;
    int color; /* 0 auto, 1 always, 2 never */
    const char *out_path;
    int n_files;
    char **files;
    int n_macro_ops;
    const char *macro_ops[256];
};

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static void print_version(FILE *out) {
    fprintf(out, "ccplus %s\n", CC_VERSION);
    fprintf(out, "C11/C17 compiler frontend written in Modern C+ (C+ %s build)\n", "0.3.3-alpha");
    fprintf(out, "features: preprocessor, lexer, parser, type checker, diagnostics, JSON/IR/C emitters\n");
}

static void print_help(FILE *out) {
    fputs("ccplus " CC_VERSION " — C11/C17 compiler frontend in C+\n"
          "\n"
          "Usage: ccplus [OPTIONS] FILE...\n"
          "\n"
          "Input:\n"
          "  FILE                  C source file to check ('-' reads standard input)\n"
          "  -I DIR                add a directory to the #include search path\n"
          "  -D NAME[=VALUE]       define a preprocessor macro\n"
          "  -U NAME               undefine a preprocessor macro\n"
          "\n"
          "Analysis:\n"
          "  (default)             preprocess, parse and type-check; report diagnostics\n"
          "  -E, --preprocess      print the preprocessed translation unit and stop\n"
          "  --tokens              dump the preprocessed token stream and stop\n"
          "  --dump-ast            print the type-annotated AST as an indented tree\n"
          "  --emit-json           print the typed AST as JSON\n"
          "  --emit-ir             print a typed S-expression IR\n"
          "  --emit-c              regenerate normalized C from the AST\n"
          "  --symbols             print the symbol table\n"
          "  --stats               print source, token, AST and timing statistics\n"
          "  -o FILE               write the primary output to FILE instead of stdout\n"
          "\n"
          "Diagnostics:\n"
          "  -Werror, --werror     treat warnings as errors\n"
          "  -w, --no-warnings     suppress warnings\n"
          "  --max-errors=N        report at most N errors (default 20)\n"
          "  --diagnostics-json    print diagnostics as JSON lines\n"
          "  --color=WHEN          colorize output: auto, always, never\n"
          "  --verbose             print a summary line per file even when clean\n"
          "\n"
          "Headers:\n"
          "  --no-builtin-headers  do not use the built-in libc declaration headers\n"
          "\n"
          "Other:\n"
          "  --version             print version information\n"
          "  --help                print this help\n"
          "  --selftest            run the built-in self tests\n"
          "\n"
          "Exit status: 0 clean, 1 diagnostics reported errors, 2 usage or I/O error.\n",
          out);
}

/* ------------------------------------------------------------------ */
/* State reset (used between self-test cases)                          */
/* ------------------------------------------------------------------ */

static void reset_analysis_state(void) {
    g_diags.reset();
    g_nodes.reset();
    g_recs.reset();
    g_types.reset();
    g_macro_count = 0;
    g_hset_count = 0;
    g_include_count = 0;
    g_macro_expansions = 0;
    g_pp_depth = 0;
    g_once_count = 0;
    g_sources.reset();
    g_syms.reset();
    g_syms.reset_log();
    g_ck.reset_counters();
    g_claimed_count = 0;
    g_ck.cur_ret = TY_VOID;
    g_ck.loop_depth = 0;
    g_ck.switch_depth = 0;
}

/* ------------------------------------------------------------------ */
/* Output capture via a temporary stream                               */
/* ------------------------------------------------------------------ */

class Capture {
    FILE *fp;
};

static FILE *capture_begin(void) {
    return tmpfile();
}

static char *capture_end(FILE *fp) {
    long size;
    char *buf;
    size_t got;
    fflush(fp);
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return cc_strdup("");
    }
    size = ftell(fp);
    if (size < 0)
        size = 0;
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return cc_strdup("");
    }
    buf = (char *)cc_alloc((size_t)size + 1);
    got = fread(buf, 1, (size_t)size, fp);
    buf[got] = '\0';
    fclose(fp);
    return buf;
}

/* ------------------------------------------------------------------ */
/* Self tests                                                          */
/* ------------------------------------------------------------------ */

class SelfCase {
    const char *name;
    const char *src;
    int want_errors;
    const char *want_err;
    const char *want_pp;
    const char *want_ast;
};

static const SelfCase g_self_cases[] = {
    {"arithmetic_precedence", "int main(void) { return 2 + 3 * 4 - (1 << 2); }\n", 0, (const char *)0,
     (const char *)0, "binary -"},
    {"macro_function", "#define SQ(x) ((x) * (x))\nint f(int y) { return SQ(y + 1); }\n", 0, (const char *)0,
     "((y+1)*(y+1))", "function f"},
    {"macro_stringize_paste",
     "#define S(x) #x\n#define CAT(a, b) a ## b\nint CAT(foo, bar) = 1;\nconst char *n = S(hello);\n", 0,
     (const char *)0, "foobar", "variable foobar"},
    {"conditional_if", "#if 2 > 3\n#error wrong branch\n#elif 1 + 1 == 2\nint ok;\n#else\nint bad;\n#endif\n", 0,
     (const char *)0, "int ok", (const char *)0},
    {"undeclared_identifier", "int main(void) { return missing_var; }\n", 1, "undeclared identifier",
     (const char *)0, (const char *)0},
    {"assignment_type_mismatch", "int main(void) { char *p = 0; int x = p; return x; }\n", 1, "incompatible",
     (const char *)0, (const char *)0},
    {"call_too_few_arguments", "int g(int a, int b);\nint main(void) { return g(1); }\n", 1, "too few arguments",
     (const char *)0, (const char *)0},
    {"break_outside_loop", "int main(void) { break; return 0; }\n", 1, "not in loop", (const char *)0,
     (const char *)0},
    {"duplicate_case_value",
     "int f(int x) { switch (x) { case 1: return 1; case 1: return 2; } return 0; }\n", 1, "duplicate case value",
     (const char *)0, (const char *)0},
    {"assign_to_const", "int main(void) { const int x = 1; x = 2; return x; }\n", 1, "const", (const char *)0,
     (const char *)0},
    {"unknown_struct_member", "struct Pt { int x; };\nint f(struct Pt p) { return p.y; }\n", 1, "no member named",
     (const char *)0, (const char *)0},
    {"struct_and_pointer_members",
     "struct Node { int value; struct Node *next; };\nint f(struct Node *n) { return n->next->value; }\n", 0,
     (const char *)0, (const char *)0, "member ->next"},
    {"sizeof_array_element", "int a[4];\nint main(void) { return (int)(sizeof(a) / sizeof(a[0])); }\n", 0,
     (const char *)0, (const char *)0, "sizeof_expr"},
    {"typedef_function_pointer",
     "typedef int (*Cmp)(const void *, const void *);\nint cmp(const void *a, const void *b) { return 0; }\n"
     "int f(void) { Cmp c = cmp; return c(0, 0); }\n",
     0, (const char *)0, (const char *)0, "typedef Cmp"},
    {"enum_constants", "enum Color { RED, GREEN = 5, BLUE };\nint main(void) { return BLUE; }\n", 0,
     (const char *)0, (const char *)0, (const char *)0},
    {"static_assert_failure", "_Static_assert(1 + 1 == 3, \"math is broken\");\nint x;\n", 1,
     "static assertion failed", (const char *)0, (const char *)0},
    {"unterminated_string", "const char *s = \"abc;\n", 2, "unterminated string literal", (const char *)0,
     (const char *)0},
    {"missing_include", "#include \"no_such_header_xyz.h\"\nint x;\n", 1, "cannot open include file",
     (const char *)0, (const char *)0},
    {"macro_wrong_arity", "#define ADD(a, b) ((a) + (b))\nint x = ADD(1, 2, 3);\n", 1, "requires 2 argument",
     (const char *)0, (const char *)0},
    {"goto_undefined_label", "int main(void) { goto nowhere; return 0; }\n", 1, "undeclared label",
     (const char *)0, (const char *)0},
    {"variadic_macro", "#define LOG(fmt, ...) log(fmt, __VA_ARGS__)\nvoid log(const char *f, ...);\n"
                       "int main(void) { LOG(\"%d\", 3); return 0; }\n",
     0, (const char *)0, "log(\"%d\",3)", (const char *)0},
};

static int self_case_run(SelfCase *c, int index) {
    char vpath[128];
    TokVec toks = TokVec();
    int unit;
    int fails = 0;
    StrBuf why;
    int i;
    double t0;
    double t1;

    reset_analysis_state();
    snprintf(vpath, sizeof(vpath), "<selftest>/%s.c", c->name);
    toks.init();
    t0 = now_ms();
    pp_preprocess_file(vpath, c->src, (int)strlen(c->src), &toks);
    unit = parse_tokens(&toks);
    g_ck.ck_unit(unit);
    t1 = now_ms();
    why.init();

    if (g_diags.error_total() != c->want_errors) {
        why.append(cc_fmt("errors=%d (want %d) ", g_diags.error_total(), c->want_errors));
        fails++;
    }
    if (c->want_err != (const char *)0) {
        int found = 0;
        for (i = 0; i < g_diags.count(); i++) {
            if (strstr(g_diags.at(i)->msg, c->want_err) != (char *)0)
                found = 1;
        }
        if (!found) {
            why.append(cc_fmt("missing diagnostic '%s' ", c->want_err));
            fails++;
        }
    }
    if (c->want_pp != (const char *)0) {
        StrBuf sb;
        sb.init();
        pp_emit_text(&toks, &sb);
        if (strstr(sb.cstr(), c->want_pp) == (char *)0) {
            why.append(cc_fmt("preprocessed text lacks '%s' ", c->want_pp));
            fails++;
        }
        sb.free_all();
    }
    if (c->want_ast != (const char *)0) {
        FILE *fp = capture_begin();
        char *txt;
        dump_node(fp, unit, 0);
        txt = capture_end(fp);
        if (strstr(txt, c->want_ast) == (char *)0) {
            why.append(cc_fmt("ast lacks '%s' ", c->want_ast));
            fails++;
        }
    }
    if (c->want_errors == 0 && g_diags.warn_total() > 0 && fails == 0) {
        why.append(cc_fmt("unexpected warnings=%d ", g_diags.warn_total()));
        fails++;
    }
    printf("%s %-30s (%5.2f ms)%s%s\n", fails == 0 ? "PASS" : "FAIL", c->name, t1 - t0,
           fails == 0 ? "" : " — ", fails == 0 ? "" : why.cstr());
    why.free_all();
    (void)index;
    return fails;
}

static void cc_init_globals(void) {
    g_diags.items = (DiagEntry *)0;
    g_diags.n = 0;
    g_diags.cap = 0;
    g_diags.error_count = 0;
    g_diags.warn_count = 0;
    g_diags.max_errors = 20;
    g_diags.werror = 0;
    g_diags.warnings_on = 1;
    g_diags.suppressed = 0;
    g_nodes.items = (Node **)0;
    g_nodes.n = 0;
    g_nodes.cap = 0;
    g_recs.items = (Record **)0;
    g_recs.n = 0;
    g_recs.cap = 0;
    g_types.items = (CType **)0;
    g_types.n = 0;
    g_types.cap = 0;
    g_syms.items = (Sym *)0;
    g_syms.n = 0;
    g_syms.cap = 0;
    g_syms.log = (Sym *)0;
    g_syms.log_n = 0;
    g_syms.log_cap = 0;
    g_syms.scope_depth = 0;
    g_syms.scope_start[0] = 0;
    g_sources.items = (SourceRec *)0;
    g_sources.n = 0;
    g_sources.cap = 0;
    g_ck.var_count = 0;
    g_ck.func_count = 0;
    g_ck.typedef_count = 0;
    g_ck.label_count = 0;
    g_ck.loop_depth = 0;
    g_ck.switch_depth = 0;
}

static int run_selftest(void) {
    cc_init_globals();
    int n = (int)(sizeof(g_self_cases) / sizeof(g_self_cases[0]));
    int passed = 0;
    int failed = 0;
    int i;
    printf("ccplus %s selftest (%d cases)\n", CC_VERSION, n);
    for (i = 0; i < n; i++) {
        int f = self_case_run((SelfCase *)&g_self_cases[i], i);
        if (f == 0)
            passed++;
        else
            failed++;
    }
    printf("%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* Per-file pipeline                                                   */
/* ------------------------------------------------------------------ */

class FileStats {
    int lines;
    int tokens;
    int nodes;
    int types;
    int records;
    double ms;
};

static void print_tokens(FILE *out, TokVec *toks) {
    int i;
    const char *kinds[] = {"eof", "ident", "number", "string", "char", "punct", "newline", "other"};
    for (i = 0; i < toks->n; i++) {
        Tok *t = &toks->items[i];
        if (t->kind == TK_EOF || t->kind == TK_NEWLINE)
            continue;
        fprintf(out, "%4d:%-3d %-6s %s\n", t->line, t->col, kinds[t->kind], t->text);
    }
}

static void print_stats(FILE *out, const char *path, FileStats *st, TokVec *toks) {
    double ms = st->ms < 0.001 ? 0.001 : st->ms;
    fprintf(out, "ccplus statistics\n");
    fprintf(out, "  input               %s\n", path);
    fprintf(out, "  source lines        %d\n", st->lines);
    fprintf(out, "  preprocessed tokens %d\n", st->tokens);
    fprintf(out, "  macro expansions    %lld\n", g_macro_expansions);
    fprintf(out, "  include files       %lld\n", g_include_count);
    fprintf(out, "  ast nodes           %d\n", g_nodes.count());
    fprintf(out, "  types created       %d\n", g_types.count());
    fprintf(out, "  records             %d\n", g_recs.count());
    fprintf(out, "  functions           %d\n", g_ck.func_count);
    fprintf(out, "  variables           %d\n", g_ck.var_count);
    fprintf(out, "  typedefs            %d\n", g_ck.typedef_count);
    fprintf(out, "  diagnostics         %d (%d errors, %d warnings)\n", g_diags.count() + g_diags.suppressed_count(), g_diags.error_total(),
            g_diags.warn_total());
    fprintf(out, "  elapsed             %.3f ms\n", st->ms);
    fprintf(out, "  throughput          %.0f lines/s, %.0f tokens/s\n", (double)st->lines * 1000.0 / ms,
            (double)st->tokens * 1000.0 / ms);
    (void)toks;
}

static int color_enabled(Options *o) {
    if (o->color == 1)
        return 1;
    if (o->color == 2)
        return 0;
    return isatty(fileno(stderr)) ? 1 : 0;
}

static int process_file(const char *path, Options *o) {
    char *src;
    int len = 0;
    int status = 0;
    TokVec toks = TokVec();
    int unit = -1;
    FILE *out = stdout;
    FileStats st;
    double t0, t1;
    int i;

    g_diags.reset();
    g_include_count = 0;
    g_macro_expansions = 0;
    g_pp_depth = 0;

    for (i = 0; i < o->n_macro_ops; i++) {
        const char *op = o->macro_ops[i];
        if (op[0] == 'U') {
            macro_undef(op + 2);
        } else {
            char *eq;
            char *name = cc_strdup(op + 2);
            eq = strchr(name, '=');
            if (eq != (char *)0) {
                *eq = '\0';
                macro_define_simple(name, eq + 1, "<command line>");
            } else {
                macro_define_simple(name, "1", "<command line>");
            }
        }
    }

    if (strcmp(path, "-") == 0) {
        StrBuf sb;
        char buf[4096];
        size_t got;
        sb.init();
        while ((got = fread(buf, 1, sizeof(buf), stdin)) > 0)
            sb.append_n(buf, (int)got);
        src = cc_strdup(sb.cstr());
        len = sb.size();
        path = "<stdin>";
        sb.free_all();
    } else {
        src = pp_read_file(path, &len);
    }
    if (src == (char *)0) {
        fprintf(stderr, "ccplus: error: cannot open '%s'\n", path);
        return 2;
    }
    g_sources.register_source(path, src, len);

    if (o->out_path != (const char *)0) {
        out = fopen(o->out_path, "wb");
        if (out == (FILE *)0) {
            fprintf(stderr, "ccplus: error: cannot write '%s'\n", o->out_path);
            return 2;
        }
    }

    t0 = now_ms();
    toks.init();
    pp_preprocess_file(path, src, len, &toks);

    st.lines = 1;
    for (i = 0; i < len; i++) {
        if (src[i] == '\n')
            st.lines++;
    }

    if (o->opt_preprocess) {
        StrBuf sb;
        sb.init();
        pp_emit_text(&toks, &sb);
        fputs(sb.cstr(), out);
        sb.free_all();
        t1 = now_ms();
    } else if (o->opt_tokens) {
        print_tokens(out, &toks);
        t1 = now_ms();
    } else {
        unit = parse_tokens(&toks);
        if (!diag_limit_hit())
            g_ck.ck_unit(unit);
        t1 = now_ms();
        if (o->opt_dump_ast)
            dump_node(out, unit, 0);
        if (o->opt_json)
            emit_json(out, path, unit);
        if (o->opt_ir)
            emit_ir(out, path, unit);
        if (o->opt_c)
            emit_c(out, unit);
        if (o->opt_symbols)
            emit_symbols(out);
    }

    st.tokens = toks.n;
    st.nodes = g_nodes.count();
    st.types = g_types.count();
    st.records = g_recs.count();
    st.ms = t1 - t0;

    if (o->opt_stats && !o->opt_json)
        print_stats(out, path, &st, &toks);

    if (o->opt_diag_jsonl) {
        g_diags.print_jsonl(stdout);
    } else if (o->opt_json) {
        /* diagnostics are embedded in the JSON document */
    } else {
        g_diags.print_all(stderr, color_enabled(o));
        if (o->opt_verbose || g_diags.error_total() > 0) {
            if (g_diags.error_total() > 0)
                g_diags.summary(stderr);
        }
        if (o->opt_verbose && g_diags.error_total() == 0)
            fprintf(stdout, "ccplus: %s: %d functions, %d variables, %d typedefs, 0 errors, %d warnings\n", path,
                    g_ck.func_count, g_ck.var_count, g_ck.typedef_count, g_diags.warn_total());
    }

    status = g_diags.error_total() > 0 ? 1 : 0;
    if (out != stdout)
        fclose(out);
    return status;
}

/* ------------------------------------------------------------------ */
/* Argument parsing                                                    */
/* ------------------------------------------------------------------ */

static int parse_args(int argc, char **argv, Options *o) {
    int i;
    int show_help = 0;
    int show_version = 0;
    int show_selftest = 0;
    int max_errors = 20;
    o->opt_preprocess = 0;
    o->opt_tokens = 0;
    o->opt_dump_ast = 0;
    o->opt_json = 0;
    o->opt_ir = 0;
    o->opt_c = 0;
    o->opt_symbols = 0;
    o->opt_stats = 0;
    o->opt_verbose = 0;
    o->opt_diag_jsonl = 0;
    o->color = 0;
    o->out_path = (const char *)0;
    o->n_files = 0;
    o->n_macro_ops = 0;
    o->files = (char **)cc_alloc((size_t)(argc + 1) * sizeof(char *));

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (cc_streq(a, "--help") || cc_streq(a, "-h")) {
            show_help = 1;
        } else if (cc_streq(a, "--version") || cc_streq(a, "-V")) {
            show_version = 1;
        } else if (cc_streq(a, "--selftest")) {
            show_selftest = 1;
        } else if (cc_streq(a, "-E") || cc_streq(a, "--preprocess")) {
            o->opt_preprocess = 1;
        } else if (cc_streq(a, "--tokens")) {
            o->opt_tokens = 1;
        } else if (cc_streq(a, "--dump-ast")) {
            o->opt_dump_ast = 1;
        } else if (cc_streq(a, "--emit-json") || cc_streq(a, "--ast-json")) {
            o->opt_json = 1;
        } else if (cc_streq(a, "--emit-ir")) {
            o->opt_ir = 1;
        } else if (cc_streq(a, "--emit-c")) {
            o->opt_c = 1;
        } else if (cc_streq(a, "--symbols")) {
            o->opt_symbols = 1;
        } else if (cc_streq(a, "--stats")) {
            o->opt_stats = 1;
        } else if (cc_streq(a, "--verbose") || cc_streq(a, "-v")) {
            o->opt_verbose = 1;
        } else if (cc_streq(a, "--diagnostics-json")) {
            o->opt_diag_jsonl = 1;
        } else if (cc_streq(a, "-Werror") || cc_streq(a, "--werror")) {
            g_diags.set_werror(1);
        } else if (cc_streq(a, "-w") || cc_streq(a, "--no-warnings")) {
            g_diags.set_warnings_on(0);
        } else if (cc_streq(a, "-Wall")) {
            g_diags.set_warnings_on(1);
        } else if (cc_streq(a, "--no-builtin-headers") || cc_streq(a, "-nostdinc")) {
            g_use_builtin_headers = 0;
        } else if (strncmp(a, "--max-errors=", 13) == 0) {
            max_errors = atoi(a + 13);
            if (max_errors <= 0)
                max_errors = 1;
            g_diags.set_max_errors(max_errors);
        } else if (strncmp(a, "--color=", 8) == 0) {
            if (cc_streq(a + 8, "always"))
                o->color = 1;
            else if (cc_streq(a + 8, "never"))
                o->color = 2;
            else
                o->color = 0;
        } else if (cc_streq(a, "-o")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ccplus: error: option '-o' requires an argument\n");
                return 2;
            }
            o->out_path = argv[++i];
        } else if (strncmp(a, "-o", 2) == 0 && a[2] != '\0') {
            o->out_path = a + 2;
        } else if (cc_streq(a, "-I")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ccplus: error: option '-I' requires an argument\n");
                return 2;
            }
            pp_add_include_dir(argv[++i]);
        } else if (strncmp(a, "-I", 2) == 0 && a[2] != '\0') {
            pp_add_include_dir(a + 2);
        } else if (cc_streq(a, "-D")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ccplus: error: option '-D' requires an argument\n");
                return 2;
            }
            if (o->n_macro_ops < 256)
                o->macro_ops[o->n_macro_ops++] = cc_fmt("D %s", argv[++i]);
        } else if (strncmp(a, "-D", 2) == 0 && a[2] != '\0') {
            if (o->n_macro_ops < 256)
                o->macro_ops[o->n_macro_ops++] = cc_fmt("D %s", a + 2);
        } else if (cc_streq(a, "-U")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ccplus: error: option '-U' requires an argument\n");
                return 2;
            }
            if (o->n_macro_ops < 256)
                o->macro_ops[o->n_macro_ops++] = cc_fmt("U %s", argv[++i]);
        } else if (strncmp(a, "-U", 2) == 0 && a[2] != '\0') {
            if (o->n_macro_ops < 256)
                o->macro_ops[o->n_macro_ops++] = cc_fmt("U %s", a + 2);
        } else if (cc_streq(a, "--")) {
            i++;
            for (; i < argc; i++)
                o->files[o->n_files++] = argv[i];
            break;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "ccplus: error: unknown option '%s' (try --help)\n", a);
            return 2;
        } else {
            o->files[o->n_files++] = argv[i];
        }
    }

    if (show_help) {
        print_help(stdout);
        return 3;
    }
    if (show_version) {
        print_version(stdout);
        return 3;
    }
    if (show_selftest) {
        return 3 + run_selftest(); /* 3 = handled */
    }
    return 0;
}

static void builtin_macros_init(void) {
    macro_define_simple("__CCPLUS__", "1", "<builtin>");
    macro_define_simple("__STDC__", "1", "<builtin>");
    macro_define_simple("__STDC_VERSION__", "201710L", "<builtin>");
    macro_define_simple("__STDC_HOSTED__", "1", "<builtin>");
    macro_define_simple("__x86_64__", "1", "<builtin>");
    macro_define_simple("__LP64__", "1", "<builtin>");
    macro_define_simple("__unix__", "1", "<builtin>");
}


int main(int argc, char **argv) {
    cc_init_globals();
    Options o;
    int rc;
    int i;
    int status = 0;

    g_types.init();
    builtin_macros_init();
    rc = parse_args(argc, argv, &o);
    if (rc == 3)
        return 0;
    if (rc >= 4)
        return rc - 3;
    if (rc != 0)
        return rc;
    if (o.n_files == 0) {
        fprintf(stderr, "ccplus: error: no input files (try --help)\n");
        return 2;
    }
    for (i = 0; i < o.n_files; i++) {
        int r = process_file(o.files[i], &o);
        if (r == 2)
            return 2;
        if (r != 0)
            status = 1;
    }
    return status;
}

