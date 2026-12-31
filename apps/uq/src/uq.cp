/* uq — zero-dependency streaming parser/converter for JSON, YAML, TOML and XML.
 *
 * One internal node tree (Node) is produced by all four parsers and can be
 * written back out in any of the four formats, plus queried by dotted path.
 *
 *   uq convert --from json --to yaml file.json
 *   uq get a.b[0] file.json
 *
 * Subsets:
 *   JSON  full RFC 8259 value grammar (numbers, strings with \u escapes,
 *         arrays, objects, true/false/null)
 *   YAML  block maps and lists, nested indentation, plain/quoted scalars,
 *         flow sequences and maps of scalars, '#' comments, --- / ... markers
 *   TOML  [tables], [[array.of.tables]], dotted keys, scalars, arrays
 *         (including multi-line), inline tables, comments
 *   XML   elements, attributes, text, CDATA, comments, prolog, entities,
 *         self-closing tags
 */
/* Forward declarations of std::vector element types: the compiler emits each
 * vector<...> specialisation right after the include above. */
struct Node;
typedef struct { char *name; struct Node *node; } YAnchor;

#include <cplus/vector.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <regex.h>
#include <sys/stat.h>
#include "cplus/cplus.h"
#include "stdlib/arena.hp"
/* Vector element type declared before the CTL include: the compiler emits the
 * vector<...> specialisation right after it. */
typedef struct {
    int indent;
    int line_no;
    char *text; /* trimmed content, no comment */
    long long line_start;
    long long line_next;
    long long content_start;
    long long content_end;
    char *comment; /* inline comment including '#', or NULL */
    char *head;    /* raw comment/blank lines before this line, or NULL */
} YLine;

#include "stdlib/ctl/vector.hp"

#define UQ_VERSION "0.2.0"

/* ------------------------------------------------------------------ */
/* Error state                                                         */
/* ------------------------------------------------------------------ */

static char g_err[512];
static int g_jsonc = 0; /* allow JSON comments and trailing commas */
static int g_yaml_compact_seq = 0;

static void set_err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof(g_err), fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* Growable byte buffer                                                */
/* ------------------------------------------------------------------ */

/* Growable byte buffer backed by the C+ arena allocator (stdlib_datastack):
 * no malloc/free, growth is a bump, drop() unmaps the region. */
class Buf {
    stdlib_datastack stack;
    char *data;
    size_t len;
    size_t cap;
    int active;

    Buf() {
        error e = error();
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
        this->active = 0;
        if (stdlib_datastack_init_vm(&this->stack, 64u * 1024u * 1024u, &e) == STDLIB_OK)
            this->active = 1;
    }

    void drop(void) {
        error e = error();
        if (this->active) stdlib_datastack_destroy(&this->stack, &e);
        this->active = 0;
        this->data = (char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void reset(void) {
        this->len = 0;
        if (this->data != (char *)0) this->data[0] = 0;
    }

    int reserve(size_t extra) {
        size_t need = this->len + extra + 1u;
        if (need <= this->cap) return 0;
        size_t ncap = this->cap == 0u ? 512u : this->cap;
        while (ncap < need) ncap *= 2u;
        error e = error();
        size_t old_bytes = this->data == (char *)0 ? 0u : this->cap + 1u;
        void *next = stdlib_datastack_realloc(&this->stack, this->data, old_bytes, ncap + 1u, 16u, &e);
        if (next == (void *)0) return -1;
        this->data = (char *)next;
        this->cap = ncap;
        this->data[this->len] = 0;
        return 0;
    }

    void append_n(const char *p, size_t n) {
        if (this->reserve(n) != 0) abort();
        if (n > 0u) memcpy(this->data + this->len, p, n);
        this->len += n;
        this->data[this->len] = 0;
    }

    void append(const char *s) {
        this->append_n(s, strlen(s));
    }

    void append_ch(char c) {
        this->append_n(&c, 1u);
    }

    void repeat(char c, int n) {
        for (int i = 0; i < n; i++) this->append_ch(c);
    }

    void printf(const char *fmt, ...) {
        char pbuf_fmt_out[1024];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(pbuf_fmt_out, sizeof(pbuf_fmt_out), fmt, ap);
        va_end(ap);
        if (n < 0) return;
        this->append(pbuf_fmt_out);
    }

    const char *cstr(void) {
        return this->data == (char *)0 ? "" : this->data;
    }

    size_t size(void) {
        return this->len;
    }
};

/* Document arena: every node, member key, string value and child array of the
 * parse tree is bump-allocated from one VM-backed store (arena.hp datastack)
 * and released together when the CLI exits. */
class Doc {
    stdlib_datastack store;
    int active;

    Doc() {
        this->init();
    }

    void init(void) {
        error e = error();
        this->active = 0;
        if (stdlib_datastack_init_vm(&this->store, 512u * 1024u * 1024u, &e) == STDLIB_OK)
            this->active = 1;
    }

    void drop(void) {
        error e = error();
        if (this->active) stdlib_datastack_destroy(&this->store, &e);
        this->active = 0;
    }

    void *alloc(size_t n) {
        error e = error();
        if (!this->active) abort();
        void *p = stdlib_datastack_alloc(&this->store, n, 16u, &e);
        if (p == (void *)0) abort();
        return p;
    }

    char *dup(const char *s, size_t n) {
        char *r = (char *)this->alloc(n + 2u);
        if (s != (const char *)0 && n > 0u) memcpy(r, s, n);
        r[n] = 0;
        return r;
    }

    char *dup_str(const char *s) {
        return this->dup(s, strlen(s));
    }
};

static Doc *g_doc = nullptr;
static Doc g_doc_storage;

static void *doc_alloc(size_t n) { return g_doc->alloc(n); }
static char *doc_dup(const char *s, size_t n) { return g_doc->dup(s, n); }
static char *doc_dup_str(const char *s) { return g_doc->dup_str(s); }

static char byte_from_uint(unsigned int v) {
    unsigned char u = (unsigned char)(v & 0xFFu);
    char c = 0;
    memcpy(&c, &u, 1);
    return c;
}

static void utf8_append(Buf *b, uint32_t cp) {
    if (cp < 0x80u) {
        b->append_ch(byte_from_uint(cp));
    } else if (cp < 0x800u) {
        b->append_ch(byte_from_uint(0xC0u | (cp >> 6)));
        b->append_ch(byte_from_uint(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        b->append_ch(byte_from_uint(0xE0u | (cp >> 12)));
        b->append_ch(byte_from_uint(0x80u | ((cp >> 6) & 0x3Fu)));
        b->append_ch(byte_from_uint(0x80u | (cp & 0x3Fu)));
    } else {
        b->append_ch(byte_from_uint(0xF0u | (cp >> 18)));
        b->append_ch(byte_from_uint(0x80u | ((cp >> 12) & 0x3Fu)));
        b->append_ch(byte_from_uint(0x80u | ((cp >> 6) & 0x3Fu)));
        b->append_ch(byte_from_uint(0x80u | (cp & 0x3Fu)));
    }
}

/* ------------------------------------------------------------------ */
/* Node tree                                                           */
/* ------------------------------------------------------------------ */

typedef enum { N_NULL, N_BOOL, N_INT, N_FLOAT, N_STR, N_ARR, N_OBJ, N_ALIAS } NType;

typedef struct Node {
    NType type;
    char *key;            /* member name when this node is an object value */
    int bval;
    long long ival;
    double fval;
    char *sval;
    struct Node **items;
    struct Node *inline_items[4];
    int count;
    int cap;

    /* YAML presentation: anchors, aliases, comments and style hints. */
    char *anchor;
    char *alias;
    char *line_comment;
    char *head_comment;
    struct Node *target;
    int is_key_node;
    int style;            /* 0 plain/default, 1 double-quoted, 2 single-quoted, 3 flow */

    /* Source spans in bytes, filled by the parsers for exact in-place edits. */
    long long v_start;    /* start of the value token */
    long long v_end;      /* end of the value token */
    long long m_start;    /* start of the member (key or sequence dash) */
    long long m_end;      /* end of the member value */
    long long block_end;  /* for containers: offset just past the last line */
    int indent;           /* member indentation in spaces */
} Node;

/* Nodes, strings and child arrays all live in the Doc arena. */
static Node *node_new(NType t) {
    Node *n = (Node *)doc_alloc(sizeof(Node));
    memset(n, 0, sizeof(Node));
    n->type = t;
    return n;
}

static Node *node_null(void) { return node_new(N_NULL); }

static Node *node_bool(int v) {
    Node *n = node_new(N_BOOL);
    n->bval = v ? 1 : 0;
    return n;
}

static Node *node_int(long long v) {
    Node *n = node_new(N_INT);
    n->ival = v;
    return n;
}

static Node *node_float(double v) {
    Node *n = node_new(N_FLOAT);
    n->fval = v;
    return n;
}

static Node *node_str(const char *s) {
    Node *n = node_new(N_STR);
    n->sval = doc_dup_str(s);
    return n;
}

static Node *node_strn(const char *s, size_t len) {
    Node *n = node_new(N_STR);
    n->sval = doc_dup(s, len);
    return n;
}

static Node *node_typed_str(const char *s) {
    /* YAML/TOML/XML scalar text -> typed node (int / float / bool / null / string) */
    if (strcmp(s, "null") == 0 || strcmp(s, "~") == 0 || strcmp(s, "Null") == 0 || strcmp(s, "NULL") == 0)
        return node_null();
    if (strcmp(s, "true") == 0 || strcmp(s, "True") == 0 || strcmp(s, "TRUE") == 0)
        return node_bool(1);
    if (strcmp(s, "false") == 0 || strcmp(s, "False") == 0 || strcmp(s, "FALSE") == 0)
        return node_bool(0);
    if (s[0] != 0) {
        char *end = nullptr;
        errno = 0;
        long long iv = strtoll(s, &end, 10);
        if (end != s && *end == 0 && errno == 0 && !(s[0] == '0' && s[1] >= '0' && s[1] <= '9') &&
            !(s[0] == '-' && s[1] == '0' && s[2] >= '0' && s[2] <= '9')) {
            return node_int(iv);
        }
        errno = 0;
        double dv = strtod(s, &end);
        if (end != s && *end == 0 && errno == 0) {
            /* require a digit, dot or exponent to avoid turning words into numbers */
            int has_num = 0;
            for (const char *q = s; *q != 0; q++) {
                if (*q >= '0' && *q <= '9') { has_num = 1; break; }
            }
            if (has_num) return node_float(dv);
        }
    }
    return node_str(s);
}

static void node_store(Node *parent, int idx, Node *child) {
    parent->items[idx] = child;
}

static void node_add(Node *parent, Node *child) {
    if (parent->items == (Node **)0) {
        parent->items = parent->inline_items;
        parent->cap = 4;
    }
    if (parent->count == parent->cap) {
        int ncap = parent->cap * 2;
        Node **ni = (Node **)doc_alloc((size_t)ncap * sizeof(Node *));
        for (int i = 0; i < parent->count; i++) ni[i] = parent->items[i];
        parent->items = ni;
        parent->cap = ncap;
    }
    node_store(parent, parent->count, child);
    parent->count++;
}

static void node_set(Node *obj, const char *key, Node *val) {
    val->key = doc_dup_str(key);
    node_add(obj, val);
}

static CPLUS_NULLABLE Node *node_get(Node *obj, const char *key) {
    if (obj == (Node *)0 || obj->type != N_OBJ) return (Node *)0;
    for (int i = 0; i < obj->count; i++) {
        if (obj->items[i]->key != (char *)0 && strcmp(obj->items[i]->key, key) == 0)
            return obj->items[i];
    }
    return (Node *)0;
}

/* Return the existing member `key` or append a new one. */
static Node *node_ensure(Node *obj, const char *key) {
    Node *e = node_get(obj, key);
    if (e != (Node *)0) return e;
    Node *n = node_new(N_NULL);
    node_set(obj, key, n);
    return n;
}

static void node_remove_last(Node *obj) {
    if (obj->count > 0) obj->count--;
}

/* Append `val` under `key`; if the key already exists it becomes/extends an array. */
static void node_add_repeatable(Node *obj, const char *key, Node *val) {
    Node *ex = node_get(obj, key);
    if (ex == (Node *)0) {
        node_set(obj, key, val);
        return;
    }
    if (ex->type != N_ARR) {
        Node *arr = node_new(N_ARR);
        /* detach ex from obj and put it into the array */
        int idx = -1;
        for (int i = 0; i < obj->count; i++) if (obj->items[i] == ex) idx = i;
        if (idx >= 0) {
            arr->key = ex->key;
            ex->key = (char *)0;
            node_add(arr, ex);
            arr->count = 1;
            /* replace obj slot: arrays share the key with the first element */
            obj->items[idx] = arr;
        }
        ex = arr;
    }
    node_add(ex, val);
}

/* Follow YAML aliases to the node they stand for. */
static CPLUS_NULLABLE Node *node_deref(Node *n) {
    int guard = 0;
    while (n != (Node *)0 && n->type == N_ALIAS && n->target != (Node *)0 && guard < 64) {
        n = n->target;
        guard++;
    }
    return n;
}

static Node *node_clone(Node *n) {
    if (n == (Node *)0) return node_null();
    n = node_deref(n);
    if (n == (Node *)0) return node_null();
    Node *c;
    switch (n->type) {
    case N_NULL: c = node_null(); break;
    case N_BOOL: c = node_bool(n->bval); break;
    case N_INT: c = node_int(n->ival); break;
    case N_FLOAT: c = node_float(n->fval); break;
    case N_STR: c = node_strn(n->sval == (char *)0 ? "" : n->sval, n->sval == (char *)0 ? 0u : strlen(n->sval)); break;
    case N_ALIAS: c = node_null(); break;
    case N_ARR:
        c = node_new(N_ARR);
        for (int i = 0; i < n->count; i++) node_add(c, node_clone(n->items[i]));
        break;
    default:
        c = node_new(N_OBJ);
        for (int i = 0; i < n->count; i++) {
            Node *ch = node_clone(n->items[i]);
            node_set(c, n->items[i]->key == (char *)0 ? "" : n->items[i]->key, ch);
        }
        break;
    }
    c->style = n->style;
    c->key = n->key;
    c->anchor = n->anchor;
    c->alias = n->alias;
    c->line_comment = n->line_comment;
    c->head_comment = n->head_comment;
    c->v_start = n->v_start;
    c->v_end = n->v_end;
    c->m_start = n->m_start;
    c->m_end = n->m_end;
    c->block_end = n->block_end;
    c->indent = n->indent;
    return c;
}

static void node_clear_notes(Node *n) {
    if (n == (Node *)0) return;
    n->head_comment = (char *)0;
    n->line_comment = (char *)0;
    n->anchor = (char *)0;
    n->alias = (char *)0;
    for (int i = 0; i < n->count; i++) node_clear_notes(n->items[i]);
}

static Node *node_plain_clone(Node *n) {
    Node *c = node_clone(n);
    node_clear_notes(c);
    return c;
}

static int node_truthy(Node *n) {
    n = node_deref(n);
    if (n == (Node *)0) return 0;
    if (n->type == N_NULL) return 0;
    if (n->type == N_BOOL) return n->bval;
    return 1;
}

/* ------------------------------------------------------------------ */
/* JSON parser                                                         */
/* ------------------------------------------------------------------ */

class Src {
    const char *s;
    size_t len;
    size_t pos;
    int line;
    int col;

    Src() {
        this->s = (const char *)0;
        this->len = 0;
        this->pos = 0;
        this->line = 1;
        this->col = 1;
    }

    Src(const char *text, size_t n) {
        this->s = text;
        this->len = n;
        this->pos = 0;
        this->line = 1;
        this->col = 1;
    }

    void reset(const char *text, size_t n) {
        this->s = text;
        this->len = n;
        this->pos = 0;
        this->line = 1;
        this->col = 1;
    }

    int peek(void) {
    if (this->s == nullptr) return -1;
    return this->pos < this->len ? (unsigned char)this->s[this->pos] : -1;
}

    int at(size_t i) {
    if (this->s == nullptr || i >= this->len) return -1;
    return (unsigned char)this->s[i];
}

    int next(void) {
    if (this->s == nullptr || this->pos >= this->len) return -1;
    int c = (unsigned char)this->s[this->pos++];
    if (c == '\n') {
        this->line++;
        this->col = 1;
    } else {
        this->col++;
    }
    return c;
}

    void ws(void) {
    if (this->s == nullptr) return;
    for (;;) {
        while (this->pos < this->len) {
            int c = this->peek();
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') this->next();
            else break;
        }
        if (!g_jsonc || this->pos + 1 >= this->len) break;
        if (this->s[this->pos] == '/' && this->s[this->pos + 1] == '/') {
            while (this->pos < this->len && this->s[this->pos] != '\n') this->next();
            continue;
        }
        if (this->s[this->pos] == '/' && this->s[this->pos + 1] == '*') {
            this->next();
            this->next();
            while (this->pos + 1 < this->len && !(this->s[this->pos] == '*' && this->s[this->pos + 1] == '/')) this->next();
            if (this->pos + 1 < this->len) this->next();
            if (this->pos < this->len) this->next();
            continue;
        }
        break;
    }
}

    CPLUS_NULLABLE char *read_string(void) {
    if (this->peek() != '"') {
        set_err("json line %d, col %d: expected string", this->line, this->col);
        return (char *)0;
    }
    this->next();
    /* fast path: no escapes, single allocation */
    size_t start = this->pos;
    const char *base = this->s;
    const char *qc = base + start;
    const char *endc = base + this->len;
    while (qc < endc) {
        char c = *qc;
        if (c == '"' || c == '\\' || c == '\n') break;
        qc++;
    }
    size_t i = (size_t)(qc - base);
    if (i < this->len && this->s[i] == '"') {
        size_t n = i - start;
        this->col += (int)(n + 1);
        this->pos = i + 1;
        return doc_dup(this->s + start, n);
    }
    Buf b = Buf();
    b.append_n(this->s + start, i - start);
    this->pos = i;
    this->col += (int)(i - start);
    for (;;) {
        int c = this->next();
        if (c < 0) {
            set_err("json line %d, col %d: unterminated string", this->line, this->col);
            return (char *)0;
        }
        if (c == '"') break;
        if (c == '\n') {
            set_err("json line %d, col %d: newline inside string", this->line, this->col);
            return (char *)0;
        }
        if (c == '\\') {
            int e = this->next();
            if (e < 0) {
                set_err("json line %d, col %d: unterminated escape", this->line, this->col);
                return (char *)0;
            }
            if (e == '"') b.append_ch('"');
            else if (e == '\\') b.append_ch('\\');
            else if (e == '/') b.append_ch('/');
            else if (e == 'b') b.append_ch('\b');
            else if (e == 'f') b.append_ch('\f');
            else if (e == 'n') b.append_ch('\n');
            else if (e == 'r') b.append_ch('\r');
            else if (e == 't') b.append_ch('\t');
            else if (e == 'u') {
                uint32_t cp = 0;
                for (int k = 0; k < 4; k++) {
                    int h = this->next();
                    int d = -1;
                    if (h >= '0' && h <= '9') d = h - '0';
                    else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                    if (d < 0) {
                        set_err("json line %d, col %d: bad unicode escape", this->line, this->col);
                        return (char *)0;
                    }
                    cp = (cp << 4) | (uint32_t)d;
                }
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    if (this->peek() == '\\' && this->pos + 1 < this->len && this->s[this->pos + 1] == 'u') {
                        this->next();
                        this->next();
                        uint32_t lo = 0;
                        for (int k = 0; k < 4; k++) {
                            int h = this->next();
                            int d = (h >= '0' && h <= '9') ? h - '0' :
                                    (h >= 'a' && h <= 'f') ? h - 'a' + 10 :
                                    (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                            if (d < 0) break;
                            lo = (lo << 4) | (uint32_t)d;
                        }
                        if (lo >= 0xDC00u && lo <= 0xDFFFu)
                            cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                    }
                }
                utf8_append(&b, cp);
            } else {
                set_err("json line %d, col %d: invalid escape '\\%c'", this->line, this->col, e);
                return (char *)0;
            }
        } else {
            b.append_ch((char)c);
        }
    }
    return doc_dup(b.cstr(), b.size());
}

    CPLUS_NULLABLE Node *value_inner(int depth) {
    if (depth > 256) {
        set_err("json: nesting too deep");
        return (Node *)0;
    }
    this->ws();
    int c = this->peek();
    if (c < 0) {
        set_err("json line %d, col %d: unexpected end of input", this->line, this->col);
        return (Node *)0;
    }
    if (c == '{') {
        this->next();
        Node *obj = node_new(N_OBJ);
        obj->v_start = (long long)this->pos - 1;
        this->ws();
        if (this->peek() == '}') {
            this->next();
            obj->block_end = (long long)this->pos;
            return obj;
        }
        for (;;) {
            this->ws();
            long long kstart = (long long)this->pos;
            char *key = this->read_string();
            if (key == (char *)0) return (Node *)0;
            this->ws();
            if (this->peek() != ':') {
                set_err("json line %d, col %d: expected ':' after key", this->line, this->col);
                return (Node *)0;
            }
            this->next();
            Node *val = this->value( depth + 1);
            if (val == (Node *)0) return (Node *)0;
            val->key = key;
            val->m_start = kstart;
            val->m_end = val->v_end;
            node_add(obj, val);
            this->ws();
            int d = this->peek();
            if (d == ',') {
                this->next();
                this->ws();
                if (this->peek() == '}') {
                    if (g_jsonc) {
                        this->next();
                        obj->block_end = (long long)this->pos;
                        return obj;
                    }
                    set_err("json line %d, col %d: trailing comma in object", this->line, this->col);
                    return (Node *)0;
                }
                continue;
            }
            if (d == '}') {
                this->next();
                obj->block_end = (long long)this->pos;
                return obj;
            }
            set_err("json line %d, col %d: expected ',' or '}' in object", this->line, this->col);
            return (Node *)0;
        }
    }
    if (c == '[') {
        this->next();
        Node *arr = node_new(N_ARR);
        arr->v_start = (long long)this->pos - 1;
        this->ws();
        if (this->peek() == ']') {
            this->next();
            arr->block_end = (long long)this->pos;
            return arr;
        }
        for (;;) {
            Node *val = this->value( depth + 1);
            if (val == (Node *)0) return (Node *)0;
            val->m_start = val->v_start;
            val->m_end = val->v_end;
            node_add(arr, val);
            this->ws();
            int d = this->peek();
            if (d == ',') {
                this->next();
                this->ws();
                if (this->peek() == ']') {
                    if (g_jsonc) {
                        this->next();
                        arr->block_end = (long long)this->pos;
                        return arr;
                    }
                    set_err("json line %d, col %d: trailing comma in array", this->line, this->col);
                    return (Node *)0;
                }
                continue;
            }
            if (d == ']') {
                this->next();
                arr->block_end = (long long)this->pos;
                return arr;
            }
            set_err("json line %d, col %d: expected ',' or ']' in array", this->line, this->col);
            return (Node *)0;
        }
    }
    if (c == '"') {
        char *s = this->read_string();
        if (s == (char *)0) return (Node *)0;
        Node *n = node_new(N_STR);
        n->sval = s;
        return n;
    }
    if (c == 't') {
        if (this->pos + 4 <= this->len && strncmp(this->s + this->pos, "true", 4) == 0) {
            for (int i = 0; i < 4; i++) this->next();
            return node_bool(1);
        }
        set_err("json line %d, col %d: invalid literal", this->line, this->col);
        return (Node *)0;
    }
    if (c == 'f') {
        if (this->pos + 5 <= this->len && strncmp(this->s + this->pos, "false", 5) == 0) {
            for (int i = 0; i < 5; i++) this->next();
            return node_bool(0);
        }
        set_err("json line %d, col %d: invalid literal", this->line, this->col);
        return (Node *)0;
    }
    if (c == 'n') {
        if (this->pos + 4 <= this->len && strncmp(this->s + this->pos, "null", 4) == 0) {
            for (int i = 0; i < 4; i++) this->next();
            return node_null();
        }
        set_err("json line %d, col %d: invalid literal", this->line, this->col);
        return (Node *)0;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        size_t start = this->pos;
        if (c == '-') this->next();
        if (this->peek() < '0' || this->peek() > '9') {
            set_err("json line %d, col %d: invalid number", this->line, this->col);
            return (Node *)0;
        }
        while (this->peek() >= '0' && this->peek() <= '9') this->next();
        int is_float = 0;
        if (this->peek() == '.') {
            is_float = 1;
            this->next();
            if (this->peek() < '0' || this->peek() > '9') {
                set_err("json line %d, col %d: invalid number fraction", this->line, this->col);
                return (Node *)0;
            }
            while (this->peek() >= '0' && this->peek() <= '9') this->next();
        }
        if (this->peek() == 'e' || this->peek() == 'E') {
            is_float = 1;
            this->next();
            if (this->peek() == '+' || this->peek() == '-') this->next();
            if (this->peek() < '0' || this->peek() > '9') {
                set_err("json line %d, col %d: invalid number exponent", this->line, this->col);
                return (Node *)0;
            }
            while (this->peek() >= '0' && this->peek() <= '9') this->next();
        }
        size_t n = this->pos - start;
        char tmp[128];
        if (n >= sizeof(tmp)) {
            set_err("json: number literal too long");
            return (Node *)0;
        }
        memcpy(tmp, this->s + start, n);
        tmp[n] = 0;
        if (is_float) return node_float(strtod(tmp, (char **)0));
        errno = 0;
        long long iv = strtoll(tmp, (char **)0, 10);
        if (errno == ERANGE) set_err("json line %d: integer overflow in '%s'", this->line, tmp);
        return node_int(iv);
    }
    set_err("json line %d, col %d: unexpected character '%c'", this->line, this->col, c);
    return (Node *)0;
}

    CPLUS_NULLABLE Node *value(int depth) {
    this->ws();
    long long start = (long long)this->pos;
    Node *n = this->value_inner( depth);
    if (n != (Node *)0) {
        n->v_start = start;
        n->v_end = (long long)this->pos;
        if (n->type != N_OBJ && n->type != N_ARR) n->block_end = n->v_end;
    }
    return n;
}

    CPLUS_NULLABLE Node *parse_root(void) {
        Node *root = this->value(0);
        if (root == (Node *)0) return (Node *)0;
        this->ws();
        if (this->pos != this->len) {
            set_err("json line %d, col %d: trailing content after top-level value", this->line, this->col);
            return (Node *)0;
        }
        return root;
    }
};

static CPLUS_NULLABLE Node *json_parse(const char *src, size_t len) {
    Src p = Src(src, len);
    return p.parse_root();
}

/* ------------------------------------------------------------------ */
/* JSON writer                                                         */
/* ------------------------------------------------------------------ */

static void json_quote(Buf *b, const char *s) {
    b->append_ch('"');
    for (const char *p = s; *p != 0; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') b->append("\\\"");
        else if (c == '\\') b->append("\\\\");
        else if (c == '\n') b->append("\\n");
        else if (c == '\r') b->append("\\r");
        else if (c == '\t') b->append("\\t");
        else if (c == '\b') b->append("\\b");
        else if (c == '\f') b->append("\\f");
        else if (c < 0x20u) b->printf("\\u%04x", (unsigned)c);
        else b->append_ch((char)c);
    }
    b->append_ch('"');
}

static void json_num(Buf *b, Node *n) {
    if (n->type == N_INT) {
        b->printf("%lld", n->ival);
    } else {
        double d = n->fval;
        if (d == (double)(long long)d && d < 1e15 && d > -1e15) {
            b->printf("%.1f", d);
        } else {
            char tmp[64];
            snprintf(tmp, sizeof(tmp), "%.17g", d);
            b->append(tmp);
        }
    }
}

static void json_write(Node *n, Buf *b, int indent, int level, int compact) {
    if (n == (Node *)0) {
        b->append("null");
        return;
    }
    switch (n->type) {
    case N_NULL: b->append("null"); break;
    case N_BOOL: b->append(n->bval ? "true" : "false"); break;
    case N_INT:
    case N_FLOAT: json_num(b, n); break;
    case N_STR: json_quote(b, n->sval == (char *)0 ? "" : n->sval); break;
    case N_ARR:
        if (n->count == 0) {
            b->append("[]");
            break;
        }
        b->append_ch('[');
        for (int i = 0; i < n->count; i++) {
            if (i > 0) b->append_ch(',');
            if (!compact) {
                b->append_ch('\n');
                b->repeat(' ', indent * (level + 1));
            }
            json_write(n->items[i], b, indent, level + 1, compact);
        }
        if (!compact) {
            b->append_ch('\n');
            b->repeat(' ', indent * level);
        }
        b->append_ch(']');
        break;
    case N_ALIAS:
        json_write(node_deref(n), b, indent, level, compact);
        break;
    case N_OBJ:
        if (n->count == 0) {
            b->append("{}");
            break;
        }
        b->append_ch('{');
        for (int i = 0; i < n->count; i++) {
            if (i > 0) b->append_ch(',');
            if (!compact) {
                b->append_ch('\n');
                b->repeat(' ', indent * (level + 1));
            }
            json_quote(b, n->items[i]->key == (char *)0 ? "" : n->items[i]->key);
            b->append(compact ? ":" : ": ");
            json_write(n->items[i], b, indent, level + 1, compact);
        }
        if (!compact) {
            b->append_ch('\n');
            b->repeat(' ', indent * level);
        }
        b->append_ch('}');
        break;
    }
}

/* ------------------------------------------------------------------ */
/* YAML parser (block subset)                                          */
/* ------------------------------------------------------------------ */

/* The YAML line table is an arena-policy vector owned by this class; line
 * text lives in the Doc arena. */
class YDoc {
    vector<YLine, arena> lines;

    YDoc() {
    }

    void drop(void) {
        this->lines.drop();
    }

    int count(void) {
        return (int)this->lines.length();
    }

    YLine at(int i) {
        return this->lines.at((size_t)i);
    }

    void add(int indent, int line_no, const char *text, size_t len, long long line_start, long long line_next,
             long long content_start, long long content_end, const char *comment, const char *head) {
        YLine yl;
        yl.indent = indent;
        yl.line_no = line_no;
        yl.text = doc_dup(text, len);
        yl.line_start = line_start;
        yl.line_next = line_next;
        yl.content_start = content_start;
        yl.content_end = content_end;
        yl.comment = (comment == (const char *)0) ? (char *)0 : doc_dup_str(comment);
        yl.head = (head == (const char *)0) ? (char *)0 : doc_dup_str(head);
        this->lines.push(yl);
    }
};

/* strip a trailing "# comment" outside of quotes */
static size_t yaml_strip_comment(const char *s, size_t len) {
    int in_sq = 0, in_dq = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_dq) {
            if (c == '\\') i++;
            else if (c == '"') in_dq = 0;
        } else if (in_sq) {
            if (c == '\'') in_sq = 0;
        } else {
            if (c == '"') in_dq = 1;
            else if (c == '\'') in_sq = 1;
            else if (c == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) return i;
        }
    }
    return len;
}

static void yaml_unescape(const char *s, size_t len, Buf *out) {
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '\\' && i + 1 < len) {
            char e = s[++i];
            if (e == 'n') out->append_ch('\n');
            else if (e == 't') out->append_ch('\t');
            else if (e == 'r') out->append_ch('\r');
            else if (e == '\\') out->append_ch('\\');
            else if (e == '"') out->append_ch('"');
            else if (e == '/') out->append_ch('/');
            else if (e == '0') out->append_ch('\0');
            else { out->append_ch('\\'); out->append_ch(e); }
        } else {
            out->append_ch(c);
        }
    }
}

static Node *yaml_scalar(const char *s, size_t len);

/* Parse a simple one-line flow value: [a, b] or {a: 1, b: 2} or a scalar. */
static Node *yaml_flow(const char *s, size_t len) {
    while (len > 0 && (*s == ' ' || *s == '\t')) { s++; len--; }
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
    if (len == 0) return node_null();
    if (s[0] == '[' && s[len - 1] == ']') {
        Node *arr = node_new(N_ARR);
        size_t i = 1;
        while (i + 1 <= len - 1) {
            while (i < len - 1 && (s[i] == ' ' || s[i] == '\t' || s[i] == ',')) i++;
            if (i >= len - 1) break;
            size_t start = i;
            int in_sq = 0, in_dq = 0, depth = 0;
            while (i < len - 1) {
                char c = s[i];
                if (in_dq) { if (c == '\\') i++; else if (c == '"') in_dq = 0; }
                else if (in_sq) { if (c == '\'') in_sq = 0; }
                else if (c == '"') in_dq = 1;
                else if (c == '\'') in_sq = 1;
                else if (c == '[' || c == '{') depth++;
                else if (c == ']' || c == '}') depth--;
                else if (c == ',' && depth == 0) break;
                i++;
            }
            node_add(arr, yaml_flow(s + start, i - start));
        }
        return arr;
    }
    if (s[0] == '{' && s[len - 1] == '}') {
        Node *obj = node_new(N_OBJ);
        size_t i = 1;
        while (i + 1 <= len - 1) {
            while (i < len - 1 && (s[i] == ' ' || s[i] == '\t' || s[i] == ',')) i++;
            if (i >= len - 1) break;
            size_t ks = i;
            int in_sq = 0, in_dq = 0;
            while (i < len - 1) {
                char c = s[i];
                if (in_dq) { if (c == '\\') i++; else if (c == '"') in_dq = 0; }
                else if (in_sq) { if (c == '\'') in_sq = 0; }
                else if (c == '"') in_dq = 1;
                else if (c == '\'') in_sq = 1;
                else if (c == ':') break;
                i++;
            }
            if (i >= len - 1) break;
            size_t ke = i;
            while (ke > ks && (s[ke - 1] == ' ' || s[ke - 1] == '\t')) ke--;
            Buf kb = Buf();
            if (ke - ks >= 2 && ((s[ks] == '"' && s[ke - 1] == '"') || (s[ks] == '\'' && s[ke - 1] == '\''))) {
                yaml_unescape(s + ks + 1, ke - ks - 2, &kb);
            } else {
                kb.append_n(s + ks, ke - ks);
            }
            i++; /* skip ':' */
            size_t vs = i;
            int depth = 0;
            in_sq = 0; in_dq = 0;
            while (i < len - 1) {
                char c = s[i];
                if (in_dq) { if (c == '\\') i++; else if (c == '"') in_dq = 0; }
                else if (in_sq) { if (c == '\'') in_sq = 0; }
                else if (c == '"') in_dq = 1;
                else if (c == '\'') in_sq = 1;
                else if (c == '[' || c == '{') depth++;
                else if (c == ']' || c == '}') depth--;
                else if (c == ',' && depth == 0) break;
                i++;
            }
            node_set(obj, kb.cstr(), yaml_flow(s + vs, i - vs));
        }
        return obj;
    }
    if (len >= 2 && s[0] == '"' && s[len - 1] == '"') {
        Buf b = Buf();
        yaml_unescape(s + 1, len - 2, &b);
        Node *n = node_strn(b.cstr(), b.size());
        return n;
    }
    if (len >= 2 && s[0] == '\'' && s[len - 1] == '\'') {
        Buf b = Buf();
        for (size_t i = 1; i + 1 < len; i++) {
            if (s[i] == '\'' && i + 2 < len && s[i + 1] == '\'') { b.append_ch('\''); i++; }
            else b.append_ch(s[i]);
        }
        Node *n = node_strn(b.cstr(), b.size());
        return n;
    }
    char tmp[1024];
    size_t n = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    /* quoted marker for plain scalars that must stay strings is handled by node_typed_str */
    return node_typed_str(tmp);
}

static Node *yaml_scalar(const char *s, size_t len) {
    return yaml_flow(s, len);
}

/* Find the first top-level ':' (outside quotes and flow brackets) in a YAML line. */
static int yaml_find_colon(const char *s, size_t len) {
    int in_sq = 0, in_dq = 0, depth = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_dq) { if (c == '\\') i++; else if (c == '"') in_dq = 0; }
        else if (in_sq) { if (c == '\'') in_sq = 0; }
        else if (c == '"') in_dq = 1;
        else if (c == '\'') in_sq = 1;
        else if (c == '[' || c == '{') depth++;
        else if (c == ']' || c == '}') depth--;
        else if (c == ':' && depth == 0) {
            if (i + 1 == len || s[i + 1] == ' ' || s[i + 1] == '\t') return (int)i;
        }
    }
    return -1;
}

static void cstr_terminate(char *s, size_t len) {
    s[len] = 0;
}

static void yaml_key(char *dst, size_t cap, const char *s, size_t len) {
    while (len > 0 && (s[0] == ' ' || s[0] == '\t')) { s++; len--; }
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
    if (len >= 2 && ((s[0] == '"' && s[len - 1] == '"') || (s[0] == '\'' && s[len - 1] == '\''))) {
        s++;
        len -= 2;
    }
    if (len >= cap) len = cap - 1;
    memcpy(dst, s, len);
    cstr_terminate(dst, len);
}

static CPLUS_NULLABLE Node *yaml_parse_node(YDoc *d, int *idx, int indent);

/* YAML anchors declared in the current document, keyed by name. */
class AnchorTable {
    std::vector<YAnchor*> items;

    AnchorTable() {
    }

    void reset(void) {
        this->items.clear();
    }

    void put(const char *name, Node *n) {
        for (size_t i = 0; i < this->items.size(); i++) {
            YAnchor *e = this->items.at(i);
            if (strcmp(e->name, name) == 0) {
                e->node = n;
                return;
            }
        }
        YAnchor *e = (YAnchor *)doc_alloc(sizeof(YAnchor));
        e->name = doc_dup_str(name);
        e->node = n;
        this->items.push_back(e);
    }

    CPLUS_NULLABLE Node *get(const char *name) {
        for (size_t i = 0; i < this->items.size(); i++) {
            YAnchor *e = this->items.at(i);
            if (strcmp(e->name, name) == 0) return e->node;
        }
        return (Node *)0;
    }
};

static void yaml_collect_anchors(AnchorTable *anchors, Node *n) {
    if (n == (Node *)0) return;
    if (n->anchor != (char *)0) anchors->put(n->anchor, n);
    for (int i = 0; i < n->count; i++) yaml_collect_anchors(anchors, n->items[i]);
}

static int yaml_obj_has(Node *obj, const char *key) {
    return node_get(obj, key) != (Node *)0;
}

/* Resolve aliases and apply `<<: *anchor` merge keys (explicit keys win). */
static void yaml_resolve_aliases(AnchorTable *anchors, Node *n) {
    if (n == (Node *)0) return;
    if (n->type == N_ALIAS && n->alias != (char *)0) {
        n->target = anchors->get(n->alias);
        return;
    }
    if (n->type == N_OBJ) {
        for (int i = 0; i < n->count; i++) {
            Node *m = n->items[i];
            if (m->key != (char *)0 && strcmp(m->key, "<<") == 0) {
                Node *src = m;
                if (src->type == N_ALIAS && src->alias != (char *)0) src = anchors->get(src->alias);
                else if (src->type == N_ARR) {
                    /* list of merged maps: applied in order */
                    for (int k = 0; k < src->count; k++) {
                        Node *sm = src->items[k];
                        if (sm->type == N_ALIAS && sm->alias != (char *)0) sm = anchors->get(sm->alias);
                        if (sm != (Node *)0 && sm->type == N_OBJ) {
                            for (int j = 0; j < sm->count; j++) {
                                Node *c = sm->items[j];
                                if (c->key != (char *)0 && !yaml_obj_has(n, c->key)) {
                                    Node *cp = node_clone(c);
                                    node_set(n, c->key, cp);
                                }
                            }
                        }
                    }
                    /* remove the << member */
                    for (int a = i; a + 1 < n->count; a++) n->items[a] = n->items[a + 1];
                    n->count--;
                    i--;
                    continue;
                }
                if (src != (Node *)0 && src->type == N_OBJ) {
                    Node *copy = node_clone(src);
                    for (int j = 0; j < copy->count; j++) {
                        Node *c = copy->items[j];
                        if (c->key != (char *)0 && !yaml_obj_has(n, c->key)) {
                            char *savek = c->key;
                            Node *cp = node_clone(c);
                            cp->key = savek;
                            /* put merged members at the end; explicit keys were added after << in the file */
                            node_add(n, cp);
                        }
                    }
                }
                /* drop the << entry */
                for (int a = i; a + 1 < n->count; a++) n->items[a] = n->items[a + 1];
                n->count--;
                i--;
                continue;
            }
            yaml_resolve_aliases(anchors, m);
        }
        return;
    }
    for (int i = 0; i < n->count; i++) yaml_resolve_aliases(anchors, n->items[i]);
}

static size_t yaml_anchor_name(const char *s, size_t len, size_t pos, char **out) {
    size_t i = pos + 1;
    while (i < len && s[i] != ' ' && s[i] != '\t' && s[i] != ',') i++;
    *out = doc_dup(s + pos + 1, i - pos - 1);
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    return i;
}

/* Parse map entries at exactly `indent` into obj. */
static int yaml_parse_map_into(YDoc *d, int *idx, int indent, Node *obj) {
    const char *src = g_doc == (Doc *)0 ? "" : "";
    (void)src;
    int nlines = d->count();
    while (*idx < nlines) {
        YLine yl = d->at(*idx);
        if (yl.indent < indent) break;
        if (yl.indent > indent) {
            set_err("yaml line %d: unexpected indentation", yl.line_no);
            return -1;
        }
        if (yl.text[0] == '-' && (yl.text[1] == ' ' || yl.text[1] == 0)) break;
        int colon = yaml_find_colon(yl.text, strlen(yl.text));
        if (colon < 0) {
            set_err("yaml line %d: expected 'key: value'", yl.line_no);
            return -1;
        }
        char key[256];
        yaml_key(key, sizeof(key), yl.text, (size_t)colon);
        if (key[0] == 0) {
            set_err("yaml line %d: empty key", yl.line_no);
            return -1;
        }
        const char *rest = yl.text + colon + 1;
        while (*rest == ' ' || *rest == '\t') rest++;
        size_t rlen = strlen(rest);
        long long vstart = yl.content_start + colon + 1 + (long long)(rest - (yl.text + colon + 1));
        CPLUS_NULLABLE char *anch = nullptr;
        if (rlen > 0 && rest[0] == '&') {
            size_t after = yaml_anchor_name(rest, rlen, 0, &anch);
            rest += after;
            rlen -= after;
            vstart += (long long)after;
        }
        Node *val;
        (*idx)++;
        if (rlen > 0) {
            if (rest[0] == '*') {
                CPLUS_NULLABLE char *an = nullptr;
                yaml_anchor_name(rest, rlen, 0, &an);
                val = node_new(N_ALIAS);
                val->alias = an;
                val->v_start = vstart;
                val->v_end = yl.content_end;
            } else {
                if ((rest[0] == '[' && rest[rlen - 1] != ']') || (rest[0] == '{' && rest[rlen - 1] != '}')) {
                    set_err("yaml line %d: unterminated flow collection", yl.line_no);
                    return -1;
                }
                val = yaml_scalar(rest, rlen);
                val->v_start = vstart;
                val->v_end = yl.content_end;
                if (rest[0] == '[' || rest[0] == '{') val->style = 3;
            }
        } else if (*idx < nlines && (d->at(*idx).indent > indent ||
                   (d->at(*idx).indent == indent && d->at(*idx).text[0] == '-' && (d->at(*idx).text[1] == ' ' || d->at(*idx).text[1] == 0)))) {
            val = yaml_parse_node(d, idx, d->at(*idx).indent);
            if (val == (Node *)0) return -1;
            val->v_start = vstart;
            val->v_end = yl.content_end;
            val->block_end = d->at(*idx - 1).line_next;
        } else {
            val = node_null();
            val->v_start = vstart;
            val->v_end = yl.content_end;
        }
        val->key = doc_dup_str(key);
        if (anch != (char *)0) val->anchor = anch;
        val->m_start = yl.line_start;
        val->m_end = (val->block_end > 0 ? val->block_end : yl.content_end);
        val->indent = yl.indent;
        val->line_comment = yl.comment;
        val->head_comment = yl.head;
        if (val->type != N_ARR && val->type != N_OBJ) {
            /* keep the comment attached even for scalars */
        }
        node_add(obj, val);
    }
    return 0;
}

static CPLUS_NULLABLE Node *yaml_parse_node(YDoc *d, int *idx, int indent) {
    int nlines = d->count();
    if (*idx >= nlines) return node_null();
    YLine yl = d->at(*idx);
    if (yl.indent != indent) {
        set_err("yaml line %d: indentation error (expected %d spaces, got %d)",
                yl.line_no, indent, yl.indent);
        return (Node *)0;
    }
    /* sequence? */
    if (yl.text[0] == '-' && (yl.text[1] == ' ' || yl.text[1] == 0)) {
        Node *arr = node_new(N_ARR);
        arr->indent = yl.indent;
        while (*idx < nlines) {
            YLine cur = d->at(*idx);
            if (cur.indent < indent) break;
            if (cur.indent > indent) {
                set_err("yaml line %d: unexpected indentation in sequence", cur.line_no);
                return (Node *)0;
            }
            if (!(cur.text[0] == '-' && (cur.text[1] == ' ' || cur.text[1] == 0))) break;
            const char *rest = cur.text + 1;
            while (*rest == ' ' || *rest == '\t') rest++;
            size_t rlen = strlen(rest);
            int item_col = (int)(rest - cur.text);
            long long item_vstart = cur.content_start + item_col;
            CPLUS_NULLABLE char *anch = nullptr;
            if (rlen > 0 && rest[0] == '&') {
                size_t after = yaml_anchor_name(rest, rlen, 0, &anch);
                rest += after;
                rlen -= after;
                item_vstart += (long long)after;
            }
            int first_line = *idx;
            (*idx)++;
            Node *item;
            if (rlen == 0) {
                if (*idx < nlines && d->at(*idx).indent > indent) {
                    item = yaml_parse_node(d, idx, d->at(*idx).indent);
                    if (item == (Node *)0) return (Node *)0;
                } else {
                    item = node_null();
                }
                item->v_start = item_vstart;
                item->v_end = cur.content_end;
            } else {
                int colon = yaml_find_colon(rest, rlen);
                if (colon >= 0 && rest[0] != '[' && rest[0] != '{' && rest[0] != '"' && rest[0] != '\'') {
                    /* inline map item: "- key: value" (possibly followed by more entries) */
                    item = node_new(N_OBJ);
                    char key[256];
                    yaml_key(key, sizeof(key), rest, (size_t)colon);
                    const char *v = rest + colon + 1;
                    while (*v == ' ' || *v == '\t') v++;
                    size_t vlen = strlen(v);
                    long long vs = item_vstart + colon + 1 + (long long)(v - (rest + colon + 1));
                    Node *val;
                    if (vlen > 0) {
                        val = yaml_scalar(v, vlen);
                        val->v_start = vs;
                        val->v_end = cur.content_end;
                    } else if (*idx < nlines && d->at(*idx).indent > indent + 1) {
                        val = yaml_parse_node(d, idx, d->at(*idx).indent);
                        if (val == (Node *)0) return (Node *)0;
                        val->v_start = vs;
                        val->v_end = cur.content_end;
                        val->block_end = d->at(*idx - 1).line_next;
                    } else {
                        val = node_null();
                        val->v_start = vs;
                        val->v_end = cur.content_end;
                    }
                    val->key = doc_dup_str(key);
                    val->m_start = cur.line_start;
                    val->m_end = (val->block_end > 0 ? val->block_end : cur.content_end);
                    val->indent = (int)(v - cur.text);
                    if (val->type != N_ARR && val->type != N_OBJ) {
                        val->line_comment = cur.comment;
                        val->head_comment = cur.head;
                    }
                    node_add(item, val);
                    /* continuation lines of this map are indented to the key column */
                    if (*idx < nlines && d->at(*idx).indent > indent) {
                        int cont = d->at(*idx).indent;
                        if (cont >= indent + item_col && yaml_parse_map_into(d, idx, cont, item) != 0)
                            return (Node *)0;
                    }
                } else if (rest[0] == '*') {
                    CPLUS_NULLABLE char *an = nullptr;
                    yaml_anchor_name(rest, rlen, 0, &an);
                    item = node_new(N_ALIAS);
                    item->alias = an;
                    item->v_start = item_vstart;
                    item->v_end = cur.content_end;
                } else {
                    item = yaml_scalar(rest, rlen);
                    item->v_start = item_vstart;
                    item->v_end = cur.content_end;
                    if (rest[0] == '[' || rest[0] == '{') item->style = 3;
                }
            }
            if (anch != (char *)0) item->anchor = anch;
            item->m_start = cur.line_start;
            item->m_end = d->at(*idx - 1).line_next;
            (void)first_line;
            if (item->type == N_ARR || item->type == N_OBJ) {
                item->block_end = d->at(*idx - 1).line_next;
                item->m_end = item->block_end;
                if (item->type == N_OBJ) item->indent = cur.indent;
            }
            if (item->line_comment == (char *)0) item->line_comment = cur.comment;
            if (item->head_comment == (char *)0) item->head_comment = cur.head;
            node_add(arr, item);
        }
        if (*idx > 0) arr->block_end = d->at(*idx - 1).line_next;
        return arr;
    }
    /* map */
    Node *obj = node_new(N_OBJ);
    obj->indent = indent;
    if (yaml_parse_map_into(d, idx, indent, obj) != 0) return (Node *)0;
    if (*idx > 0) obj->block_end = d->at(*idx - 1).line_next;
    return obj;
}

static CPLUS_NULLABLE Node *yaml_parse_range(const char *src, size_t len, size_t from, size_t to) {
    YDoc d = YDoc();
    size_t pos = from;
    int line_no = 0;
    Buf head = Buf();
    while (pos < to) {
        size_t ls = pos;
        while (pos < to && src[pos] != '\n') pos++;
        size_t le = pos;
        if (pos < to) pos++;
        size_t line_next = pos;
        line_no++;
        size_t lce = le;
        if (lce > ls && src[lce - 1] == '\r') lce--;
        size_t cut = yaml_strip_comment(src + ls, lce - ls);
        size_t end = ls + cut;
        while (end > ls && (src[end - 1] == ' ' || src[end - 1] == '\t')) end--;
        int indent = 0;
        size_t i = ls;
        while (i < end && src[i] == ' ') { indent++; i++; }
        if (i < end && src[i] == '\t') {
            set_err("yaml line %d: tabs are not allowed for indentation", line_no);
            return (Node *)0;
        }
        if (i >= end) {
            /* blank or comment-only line: keep it as a head comment */
            head.append_n(src + ls, line_next - ls);
            continue;
        }
        size_t text_len = end - i;
        if (text_len == 3 && strncmp(src + i, "---", 3) == 0) continue;
        if (text_len == 3 && strncmp(src + i, "...", 3) == 0) continue;
        CPLUS_NULLABLE char *comment = nullptr;
        if (cut < lce - ls) {
            const char *cp = src + ls + cut;
            size_t cl = lce - (ls + cut);
            while (cl > 0 && (cp[0] == ' ' || cp[0] == '\t')) { cp++; cl--; }
            comment = doc_dup(cp, cl);
        }
        d.add(indent, line_no, src + i, text_len, (long long)ls, (long long)line_next,
              (long long)i, (long long)end, comment, head.size() > 0 ? head.cstr() : (char *)0);
        head.reset();
    }
    if (d.count() == 0) {
        d.drop();
        return (Node *)0;
    }
    int idx = 0;
    Node *root = yaml_parse_node(&d, &idx, d.at(0).indent);
    if (root == (Node *)0) { d.drop(); return (Node *)0; }
    if (idx != d.count()) {
        set_err("yaml line %d: trailing content", d.at(idx).line_no);
        d.drop();
        return (Node *)0;
    }
    if (root->block_end == 0) root->block_end = d.at(d.count() - 1).line_next;
    root->v_start = 0;
    root->v_end = d.at(0).content_start;
    d.drop();
    AnchorTable anchors = AnchorTable();
    yaml_collect_anchors(&anchors, root);
    yaml_resolve_aliases(&anchors, root);
    return root;
}

/* Split a YAML source into `---` separated documents and parse each. */
class YamlDocs {
    std::vector<Node*> docs;
    int bad;

    YamlDocs() {
        this->bad = 0;
    }

    void fail(void) {
        this->bad = 1;
    }

    int failed(void) {
        return this->bad;
    }

    int count(void) {
        return (int)this->docs.size();
    }

    Node *at(int i) {
        return this->docs.at(i);
    }

    CPLUS_NULLABLE Node **to_arena(void) {
        Node **arr = (Node **)doc_alloc((size_t)this->docs.size() * sizeof(Node *));
        for (int i = 0; i < this->count(); i++) arr[i] = this->docs.at(i);
        return arr;
    }

    int parse(const char *src, size_t len) {
        size_t doc_start = 0;
        size_t pos = 0;
        int have_any = 0;
        while (pos <= len) {
            size_t ls = pos;
            while (pos < len && src[pos] != '\n') pos++;
            size_t le = pos;
            size_t line_next = pos < len ? pos + 1 : pos;
            size_t lce = le;
            if (lce > ls && src[lce - 1] == '\r') lce--;
            int is_marker = 0;
            size_t t = ls;
            while (t < lce && (src[t] == ' ' || src[t] == '\t')) t++;
            if (lce - t >= 3 && strncmp(src + t, "---", 3) == 0 && (t == ls || t - ls == 0)) {
                size_t u = t + 3;
                while (u < lce && (src[u] == ' ' || src[u] == '\t')) u++;
                if (u == lce || src[u] == '#') is_marker = 1;
            }
            if (is_marker) {
                if (ls > doc_start || have_any) {
                    Node *r = yaml_parse_range(src, len, doc_start, ls);
                    if (r == (Node *)0 && g_err[0] != 0) { this->fail(); return -1; }
                    if (r != (Node *)0) this->docs.push_back(r);
                }
                doc_start = line_next;
                have_any = 1;
            }
            if (pos >= len) break;
            pos = line_next;
        }
        if (doc_start < len || this->count() == 0) {
            Node *r = yaml_parse_range(src, len, doc_start, len);
            if (r == (Node *)0 && g_err[0] != 0) { this->fail(); return -1; }
            if (r != (Node *)0) this->docs.push_back(r);
        }
        return 0;
    }
};

static CPLUS_NULLABLE Node *yaml_parse(const char *src, size_t len) {
    YamlDocs docs = YamlDocs();
    if (docs.parse(src, len) != 0) return (Node *)0;
    if (docs.count() == 0) {
        set_err("yaml: empty document");
        return (Node *)0;
    }
    return docs.at(0);
}

/* ------------------------------------------------------------------ */
/* YAML writer                                                         */
/* ------------------------------------------------------------------ */

static int yaml_plain_ok(const char *s) {
    if (s == (const char *)0 || s[0] == 0) return 0;
    if (strcmp(s, "true") == 0 || strcmp(s, "false") == 0 || strcmp(s, "null") == 0 ||
        strcmp(s, "True") == 0 || strcmp(s, "False") == 0 || strcmp(s, "Null") == 0 ||
        strcmp(s, "~") == 0) return 0;
    char *end = nullptr;
    errno = 0;
    (void)strtod(s, &end);
    if (end != s && *end == 0) return 0;
    if (s[0] == ' ' || s[0] == '\t') return 0;
    size_t n = strlen(s);
    if (s[n - 1] == ' ' || s[n - 1] == '\t') return 0;
    if (strchr("-?:,[]{}#&*!|>'\"%@`", s[0]) != (char *)0) {
        if (!(s[0] == '-' && s[1] != 0 && s[1] != ' ')) return 0;
    }
    for (const char *p = s; *p != 0; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20u || c == '\n' || c == '\t') return 0;
        if (c == ':' && (p[1] == ' ' || p[1] == 0)) return 0;
        if (c == '#' && p != s && (p[-1] == ' ')) return 0;
    }
    return 1;
}

static void yaml_quote(Buf *b, const char *s) {
    b->append_ch('"');
    for (const char *p = s; *p != 0; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') b->append("\\\"");
        else if (c == '\\') b->append("\\\\");
        else if (c == '\n') b->append("\\n");
        else if (c == '\r') b->append("\\r");
        else if (c == '\t') b->append("\\t");
        else b->append_ch((char)c);
    }
    b->append_ch('"');
}

static void yaml_scalar_out(Buf *b, Node *n) {
    switch (n->type) {
    case N_NULL: b->append("null"); break;
    case N_BOOL: b->append(n->bval ? "true" : "false"); break;
    case N_INT: b->printf("%lld", n->ival); break;
    case N_FLOAT: {
        double d = n->fval;
        if (d == (double)(long long)d && d < 1e15 && d > -1e15) b->printf("%.1f", d);
        else { char tmp[64]; snprintf(tmp, sizeof(tmp), "%.17g", d); b->append(tmp); }
        break;
    }
    case N_ALIAS:
        if (n->target != (Node *)0 && n->target->anchor != (char *)0) {
            b->append_ch('*');
            b->append(n->target->anchor);
        } else if (n->alias != (char *)0) {
            b->append_ch('*');
            b->append(n->alias);
        } else b->append("null");
        break;
    case N_STR:
        if (n->style == 1) yaml_quote(b, n->sval == (char *)0 ? "" : n->sval);
        else if (n->style == 2) {
            b->append_ch('\'');
            for (const char *p = n->sval == (char *)0 ? "" : n->sval; *p != 0; p++) {
                if (*p == '\'') b->append("''");
                else b->append_ch(*p);
            }
            b->append_ch('\'');
        }
        else if (yaml_plain_ok(n->sval)) b->append(n->sval);
        else yaml_quote(b, n->sval == (char *)0 ? "" : n->sval);
        break;
    default: b->append("null"); break;
    }
}

static void yaml_emit_head(Buf *b, Node *n) {
    if (n != (Node *)0 && n->head_comment != (char *)0) b->append(n->head_comment);
}

static void yaml_emit_line_comment(Buf *b, Node *n) {
    if (n != (Node *)0 && n->line_comment != (char *)0 && n->line_comment[0] != 0) {
        b->append_ch(' ');
        b->append(n->line_comment);
    }
}

static void yaml_emit_anchor(Buf *b, Node *n) {
    if (n != (Node *)0 && n->anchor != (char *)0) {
        b->append_ch(' ');
        b->append_ch('&');
        b->append(n->anchor);
    }
}

static void yaml_write(Node *n, Buf *b, int level);
static int yaml_is_container(Node *n) {
    return (n->type == N_ARR && n->count > 0) || (n->type == N_OBJ && n->count > 0);
}

static void yaml_write_map(Node *n, Buf *b, int level) {
    for (int i = 0; i < n->count; i++) {
        Node *v = n->items[i];
        yaml_emit_head(b, v);
        b->repeat(' ', level * 2);
        const char *k = v->key == (char *)0 ? "" : v->key;
        if (yaml_plain_ok(k)) b->append(k);
        else yaml_quote(b, k);
        b->append_ch(':');
        yaml_emit_anchor(b, v);
        if (yaml_is_container(v)) {
            yaml_emit_line_comment(b, v);
            b->append_ch('\n');
            if (g_yaml_compact_seq && v->type == N_ARR) yaml_write(v, b, level);
            else yaml_write(v, b, level + 1);
        } else if (v->type == N_ARR) {
            yaml_emit_line_comment(b, v);
            b->append(" []\n");
        } else if (v->type == N_OBJ) {
            yaml_emit_line_comment(b, v);
            b->append(" {}\n");
        } else {
            b->append_ch(' ');
            yaml_scalar_out(b, v);
            yaml_emit_line_comment(b, v);
            b->append_ch('\n');
        }
    }
}

static void yaml_write(Node *n, Buf *b, int level) {
    if (n->type == N_OBJ) {
        if (n->count == 0) {
            b->repeat(' ', level * 2);
            b->append("{}\n");
            return;
        }
        yaml_write_map(n, b, level);
        return;
    }
    if (n->type == N_ARR) {
        if (n->count == 0) {
            b->repeat(' ', level * 2);
            b->append("[]\n");
            return;
        }
        for (int i = 0; i < n->count; i++) {
            Node *v = n->items[i];
            yaml_emit_head(b, v);
            b->repeat(' ', level * 2);
            if (yaml_is_container(v)) {
                if (v->type == N_OBJ) {
                    /* "- key: value" on the first entry, remaining entries aligned */
                    b->append("- ");
                    yaml_emit_anchor(b, v);
                    for (int k = 0; k < v->count; k++) {
                        Node *m = v->items[k];
                        if (k > 0) {
                            yaml_emit_head(b, m);
                            b->repeat(' ', level * 2 + 2);
                        }
                        const char *key = m->key == (char *)0 ? "" : m->key;
                        if (yaml_plain_ok(key)) b->append(key);
                        else yaml_quote(b, key);
                        b->append_ch(':');
                        yaml_emit_anchor(b, m);
                        if (yaml_is_container(m)) {
                            yaml_emit_line_comment(b, m);
                            b->append_ch('\n');
                            yaml_write(m, b, level + 2);
                        } else if (m->type == N_ARR) {
                            yaml_emit_line_comment(b, m);
                            b->append(" []\n");
                        } else if (m->type == N_OBJ) {
                            yaml_emit_line_comment(b, m);
                            b->append(" {}\n");
                        } else {
                            b->append_ch(' ');
                            yaml_scalar_out(b, m);
                            yaml_emit_line_comment(b, m);
                            b->append_ch('\n');
                        }
                    }
                } else {
                    b->append_ch('-');
                    yaml_emit_anchor(b, v);
                    b->append_ch('\n');
                    yaml_write(v, b, level + 1);
                }
            } else if (v->type == N_ARR) {
                b->append("- []");
                yaml_emit_line_comment(b, v);
                b->append_ch('\n');
            } else if (v->type == N_OBJ) {
                b->append("- {}");
                yaml_emit_line_comment(b, v);
                b->append_ch('\n');
            } else {
                b->append("- ");
                yaml_scalar_out(b, v);
                yaml_emit_line_comment(b, v);
                b->append_ch('\n');
            }
        }
        return;
    }
    yaml_scalar_out(b, n);
    b->append_ch('\n');
}

/* ------------------------------------------------------------------ */
/* TOML parser                                                         */
/* ------------------------------------------------------------------ */

static int toml_bare_key_char(int c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

class TomlReader {
    Src p;

    TomlReader(const char *src, size_t len) {
        this->p.reset(src, len);
    }

    void ws(void) {
    for (;;) {
        int c = this->p.peek();
        if (c == ' ' || c == '\t' || c == '\r') this->p.next();
        else break;
    }
}

    void ws_nl(void) {
    for (;;) {
        int c = this->p.peek();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') this->p.next();
        else if (c == '#') {
            while (this->p.peek() >= 0 && this->p.peek() != '\n') this->p.next();
        } else break;
    }
}

    void skip_line(void) {
    while (this->p.peek() >= 0 && this->p.peek() != '\n') this->p.next();
    if (this->p.peek() == '\n') this->p.next();
}

/* Read a (possibly dotted, possibly quoted) key. Returns an arena-owned dotted string. */
    CPLUS_NULLABLE char *key(void) {
    Buf b = Buf();
    int first = 1;
    for (;;) {
        this->ws();
        int c = this->p.peek();
        if (!first) b.append_ch('.');
        first = 0;
        if (c == '"' || c == '\'') {
            int q = this->p.next();
            Buf kb = Buf();
            while (this->p.peek() >= 0 && this->p.peek() != q) {
                int ch = this->p.next();
                if (ch == '\\' && q == '"') {
                    int e = this->p.next();
                    if (e == 'n') kb.append_ch('\n');
                    else if (e == 't') kb.append_ch('\t');
                    else if (e == 'r') kb.append_ch('\r');
                    else kb.append_ch((char)e);
                } else kb.append_ch((char)ch);
            }
            if (this->p.peek() != q) {
                set_err("toml line %d: unterminated quoted key", this->p.line);
                return (char *)0;
            }
            this->p.next();
            b.append_n(kb.cstr(), kb.size());
        } else {
            size_t s0 = this->p.pos;
            while (toml_bare_key_char(this->p.peek())) this->p.next();
            if (this->p.pos == s0) {
                set_err("toml line %d, col %d: expected key", this->p.line, this->p.col);
                return (char *)0;
            }
            b.append_n(this->p.s + s0, this->p.pos - s0);
        }
        this->ws();
        if (this->p.peek() == '.') {
            this->p.next();
            continue;
        }
        break;
    }
    return doc_dup(b.cstr(), b.size());
}

    CPLUS_NULLABLE Node *array(int depth) {
    Node *arr = node_new(N_ARR);
    long long astart = (long long)this->p.pos;
    arr->v_start = astart;
    this->p.next(); /* [ */
    for (;;) {
        this->ws_nl();
        if (this->p.peek() == ']') {
            this->p.next();
            arr->v_end = (long long)this->p.pos;
            arr->block_end = (long long)this->p.pos;
            return arr;
        }
        if (this->p.peek() < 0) {
            set_err("toml line %d: unterminated array", this->p.line);
            return (Node *)0;
        }
        Node *v = this->value( depth + 1);
        if (v == (Node *)0) return (Node *)0;
        node_add(arr, v);
        this->ws_nl();
        int c = this->p.peek();
        if (c == ',') {
            this->p.next();
            continue;
        }
        if (c == ']') {
            this->p.next();
            arr->v_end = (long long)this->p.pos;
            arr->block_end = (long long)this->p.pos;
            return arr;
        }
        set_err("toml line %d, col %d: expected ',' or ']' in array", this->p.line, this->p.col);
        return (Node *)0;
    }
}

    CPLUS_NULLABLE Node *inline_table(int depth) {
    Node *obj = node_new(N_OBJ);
    this->p.next(); /* { */
    for (;;) {
        this->ws();
        if (this->p.peek() == '}') {
            this->p.next();
            return obj;
        }
        char *key = this->key();
        if (key == (char *)0) return (Node *)0;
        this->ws();
        if (this->p.peek() != '=') {
            set_err("toml line %d, col %d: expected '=' after key", this->p.line, this->p.col);
            return (Node *)0;
        }
        this->p.next();
        this->ws();
        Node *v = this->value( depth + 1);
        if (v == (Node *)0) return (Node *)0;
        node_set(obj, key, v);
        this->ws();
        int c = this->p.peek();
        if (c == ',') {
            this->p.next();
            continue;
        }
        if (c == '}') {
            this->p.next();
            return obj;
        }
        set_err("toml line %d, col %d: expected ',' or '}' in inline table", this->p.line, this->p.col);
        return (Node *)0;
    }
}

    CPLUS_NULLABLE Node *value_inner(int depth) {
    if (depth > 128) {
        set_err("toml: nesting too deep");
        return (Node *)0;
    }
    this->ws();
    int c = this->p.peek();
    if (c == '[') return this->array( depth);
    if (c == '{') return this->inline_table( depth);
    if (c == '"' || c == '\'') {
        int q = this->p.next();
        Buf b = Buf();
        if (q == '"' && this->p.peek() == '"' && this->p.pos + 1 < this->p.len && this->p.at( this->p.pos + 1) == '"') {
            /* multi-line basic string */
            this->p.next();
            this->p.next();
            if (this->p.peek() == '\n') this->p.next();
            for (;;) {
                int ch = this->p.next();
                if (ch < 0) {
                    set_err("toml line %d: unterminated multi-line string", this->p.line);
                    return (Node *)0;
                }
                if (ch == '"' && this->p.peek() == '"' && this->p.pos + 1 < this->p.len && this->p.at( this->p.pos + 1) == '"') {
                    this->p.next();
                    this->p.next();
                    break;
                }
                if (ch == '\\') {
                    int e = this->p.next();
                    if (e == 'n') b.append_ch('\n');
                    else if (e == 't') b.append_ch('\t');
                    else if (e == '\n') { while (this->p.peek() == ' ' || this->p.peek() == '\n' || this->p.peek() == '\t' || this->p.peek() == '\r') this->p.next(); }
                    else b.append_ch((char)e);
                } else b.append_ch((char)ch);
            }
        } else {
            while (this->p.peek() >= 0 && this->p.peek() != q) {
                int ch = this->p.next();
                if (ch == '\n') {
                    set_err("toml line %d: newline in string", this->p.line);
                    return (Node *)0;
                }
                if (ch == '\\' && q == '"') {
                    int e = this->p.next();
                    if (e == 'n') b.append_ch('\n');
                    else if (e == 't') b.append_ch('\t');
                    else if (e == 'r') b.append_ch('\r');
                    else if (e == '\\') b.append_ch('\\');
                    else if (e == '"') b.append_ch('"');
                    else b.append_ch((char)e);
                } else b.append_ch((char)ch);
            }
            if (this->p.peek() != q) {
                set_err("toml line %d: unterminated string", this->p.line);
                return (Node *)0;
            }
            this->p.next();
        }
        return node_strn(b.cstr(), b.size());
    }
    if (c == 't' && strncmp(this->p.s + this->p.pos, "true", 4) == 0) {
        for (int i = 0; i < 4; i++) this->p.next();
        return node_bool(1);
    }
    if (c == 'f' && strncmp(this->p.s + this->p.pos, "false", 5) == 0) {
        for (int i = 0; i < 5; i++) this->p.next();
        return node_bool(0);
    }
    if (c == '-' || c == '+' || (c >= '0' && c <= '9')) {
        size_t s0 = this->p.pos;
        while (this->p.peek() >= 0) {
            int d = this->p.peek();
            if ((d >= '0' && d <= '9') || d == '+' || d == '-' || d == '.' || d == 'e' || d == 'E' ||
                d == '_' || d == 'x' || d == 'o' || d == 'b' || (d >= 'a' && d <= 'f') || (d >= 'A' && d <= 'F'))
                this->p.next();
            else break;
        }
        size_t n = this->p.pos - s0;
        char tmp[128];
        if (n >= sizeof(tmp)) {
            set_err("toml line %d: number too long", this->p.line);
            return (Node *)0;
        }
        size_t k = 0;
        for (size_t i = 0; i < n; i++) {
            char ch = (char)this->p.at( s0 + i);
            if (ch != '_') tmp[k++] = ch;
        }
        tmp[k] = 0;
        if (k == 0) {
            set_err("toml line %d: invalid number", this->p.line);
            return (Node *)0;
        }
        if (tmp[0] == '0' && (tmp[1] == 'x' || tmp[1] == 'o' || tmp[1] == 'b')) {
            int base = tmp[1] == 'x' ? 16 : (tmp[1] == 'o' ? 8 : 2);
            char *end = nullptr;
            long long v = strtoll(tmp + 2, &end, base);
            if (end == tmp + 2 || *end != 0) {
                set_err("toml line %d: invalid integer '%s'", this->p.line, tmp);
                return (Node *)0;
            }
            return node_int(v);
        }
        int is_float = 0;
        for (size_t i = 0; i < k; i++) if (tmp[i] == '.' || tmp[i] == 'e' || tmp[i] == 'E') is_float = 1;
        if (is_float) {
            char *end = nullptr;
            double d = strtod(tmp, &end);
            if (end == tmp || *end != 0) {
                set_err("toml line %d: invalid float '%s'", this->p.line, tmp);
                return (Node *)0;
            }
            return node_float(d);
        }
        char *end = nullptr;
        long long v = strtoll(tmp, &end, 10);
        if (end == tmp || *end != 0) {
            set_err("toml line %d: invalid integer '%s'", this->p.line, tmp);
            return (Node *)0;
        }
        return node_int(v);
    }
    set_err("toml line %d, col %d: unexpected character in value", this->p.line, this->p.col);
    return (Node *)0;
}

    CPLUS_NULLABLE Node *value(int depth) {
    this->ws();
    long long start = (long long)this->p.pos;
    Node *n = this->value_inner( depth);
    if (n != (Node *)0) {
        n->v_start = start;
        n->v_end = (long long)this->p.pos;
        if (n->type != N_ARR && n->type != N_OBJ) n->block_end = n->v_end;
    }
    return n;
}
};

/* Navigate/create nested tables for a dotted key path. */
static CPLUS_NULLABLE Node *toml_table_for(Node *root, char *dotted) {
    Node *cur = root;
    char *p = dotted;
    for (;;) {
        char *dot = strchr(p, '.');
        if (dot != (char *)0) *dot = 0;
        Node *next = node_get(cur, p);
        if (next == (Node *)0) {
            next = node_new(N_OBJ);
            node_set(cur, p, next);
        } else if (next->type == N_ARR && next->count > 0) {
            /* navigate into the last element of an array of tables */
            if (next->items == (Node **)0) return (Node *)0;
            next = next->items[next->count - 1];
        } else if (next->type != N_OBJ) {
            set_err("toml: '%s' is not a table", p);
            return (Node *)0;
        }
        cur = next;
        if (dot == (char *)0) break;
        p = dot + 1;
    }
    return cur;
}

static CPLUS_NULLABLE Node *toml_parse(const char *src, size_t len) {
    TomlReader r = TomlReader(src, len);
    Node *root = node_new(N_OBJ);
    Node *cur = root;
    for (;;) {
        r.ws_nl();
        int c = r.p.peek();
        if (c < 0) break;
        if (c == '[') {
            r.p.next();
            int is_array = 0;
            if (r.p.peek() == '[') {
                is_array = 1;
                r.p.next();
            }
            char *key = r.key();
            if (key == (char *)0) return (Node *)0;
            r.ws();
            if (r.p.peek() != ']') {
                set_err("toml line %d, col %d: expected ']' in table header", r.p.line, r.p.col);
                return (Node *)0;
            }
            r.p.next();
            if (is_array) {
                if (r.p.peek() != ']') {
                    set_err("toml line %d: expected ']]' in array-of-tables header", r.p.line);
                    return (Node *)0;
                }
                r.p.next();
            }
            r.ws();
            if (r.p.peek() == '#') r.skip_line();
            if (r.p.peek() >= 0 && r.p.peek() != '\n') {
                set_err("toml line %d, col %d: trailing characters after table header", r.p.line, r.p.col);
                return (Node *)0;
            }
            if (is_array) {
                /* parent path */
                char *last = strrchr(key, '.');
                Node *parent = root;
                const char *leaf = key;
                if (last != (char *)0) {
                    *last = 0;
                    parent = toml_table_for(root, key);
                    if (parent == (Node *)0) return (Node *)0;
                    leaf = last + 1;
                }
                Node *arr = node_get(parent, leaf);
                if (arr == (Node *)0) {
                    arr = node_new(N_ARR);
                    node_set(parent, leaf, arr);
                } else if (arr->type != N_ARR) {
                    set_err("toml: '%s' is not an array of tables", leaf);
                    return (Node *)0;
                }
                Node *tbl = node_new(N_OBJ);
                node_add(arr, tbl);
                cur = tbl;
            } else {
                cur = toml_table_for(root, key);
                if (cur == (Node *)0) return (Node *)0;
            }
            continue;
        }
        /* key = value */
        size_t mline = r.p.pos;
        while (mline > 0 && src[mline - 1] != '\n') mline--;
        char *key = r.key();
        if (key == (char *)0) return (Node *)0;
        r.ws();
        if (r.p.peek() != '=') {
            set_err("toml line %d, col %d: expected '=' after key '%s'", r.p.line, r.p.col, key);
            return (Node *)0;
        }
        r.p.next();
        r.ws();
        long long vstart = (long long)r.p.pos;
        Node *val = r.value( 0);
        if (val == (Node *)0) return (Node *)0;
        long long vend = (long long)r.p.pos;
        val->v_start = vstart;
        val->v_end = vend;
        val->m_start = (long long)mline;
        r.ws();
        if (r.p.peek() == '#') r.skip_line();
        else if (r.p.peek() == '\n') r.p.next();
        else if (r.p.peek() >= 0) {
            set_err("toml line %d, col %d: unexpected trailing content", r.p.line, r.p.col);
            return (Node *)0;
        }
        val->m_end = (long long)r.p.pos;
        val->indent = 0;
        /* support dotted keys */
        char *dot = strrchr(key, '.');
        if (dot != (char *)0) {
            *dot = 0;
            Node *tbl = toml_table_for(cur, key);
            if (tbl == (Node *)0) return (Node *)0;
            if (node_get(tbl, dot + 1) != (Node *)0) {
                set_err("toml: duplicate key '%s'", dot + 1);
                return (Node *)0;
            }
            node_set(tbl, dot + 1, val);
        } else {
            if (node_get(cur, key) != (Node *)0) {
                set_err("toml line %d: duplicate key '%s'", r.p.line, key);
                return (Node *)0;
            }
            node_set(cur, key, val);
        }
    }
    return root;
}

/* ------------------------------------------------------------------ */
/* TOML writer                                                         */
/* ------------------------------------------------------------------ */

static int toml_bare_ok(const char *s) {
    if (s == (const char *)0 || s[0] == 0) return 0;
    for (const char *p = s; *p != 0; p++)
        if (!toml_bare_key_char((unsigned char)*p)) return 0;
    return 1;
}

static void toml_key_out(Buf *b, const char *k) {
    if (toml_bare_ok(k)) {
        b->append(k);
        return;
    }
    b->append_ch('"');
    for (const char *p = k; *p != 0; p++) {
        if (*p == '"') b->append("\\\"");
        else if (*p == '\\') b->append("\\\\");
        else if (*p == '\n') b->append("\\n");
        else b->append_ch(*p);
    }
    b->append_ch('"');
}

static void toml_string_out(Buf *b, const char *s) {
    b->append_ch('"');
    for (const char *p = s; *p != 0; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') b->append("\\\"");
        else if (c == '\\') b->append("\\\\");
        else if (c == '\n') b->append("\\n");
        else if (c == '\r') b->append("\\r");
        else if (c == '\t') b->append("\\t");
        else if (c < 0x20u) b->printf("\\u%04x", (unsigned)c);
        else b->append_ch((char)c);
    }
    b->append_ch('"');
}

static void toml_value_out(Buf *b, Node *n) {
    switch (n->type) {
    case N_NULL: b->append("\"\""); break;
    case N_BOOL: b->append(n->bval ? "true" : "false"); break;
    case N_INT: b->printf("%lld", n->ival); break;
    case N_FLOAT: {
        double d = n->fval;
        if (d == (double)(long long)d && d < 1e15 && d > -1e15) b->printf("%.1f", d);
        else { char tmp[64]; snprintf(tmp, sizeof(tmp), "%.17g", d); b->append(tmp); }
        break;
    }
    case N_STR: toml_string_out(b, n->sval == (char *)0 ? "" : n->sval); break;
    case N_ALIAS: toml_value_out(b, node_deref(n)); break;
    case N_ARR:
        b->append_ch('[');
        for (int i = 0; i < n->count; i++) {
            if (i > 0) b->append(", ");
            if (n->items[i]->type == N_OBJ) {
                /* array of tables inline form */
                b->append("{ ");
                for (int k = 0; k < n->items[i]->count; k++) {
                    Node *m = n->items[i]->items[k];
                    if (k > 0) b->append(", ");
                    toml_key_out(b, m->key == (char *)0 ? "" : m->key);
                    b->append(" = ");
                    toml_value_out(b, m);
                }
                b->append(" }");
            } else if (n->items[i]->type == N_ARR) {
                toml_value_out(b, n->items[i]);
            } else {
                toml_value_out(b, n->items[i]);
            }
        }
        b->append_ch(']');
        break;
    case N_OBJ:
        b->append("{ ");
        for (int k = 0; k < n->count; k++) {
            Node *m = n->items[k];
            if (k > 0) b->append(", ");
            toml_key_out(b, m->key == (char *)0 ? "" : m->key);
            b->append(" = ");
            toml_value_out(b, m);
        }
        b->append(" }");
        break;
    }
}

static int toml_is_aot(Node *n) {
    if (n->type != N_ARR || n->count == 0) return 0;
    for (int i = 0; i < n->count; i++)
        if (n->items[i]->type != N_OBJ) return 0;
    return 1;
}

static void toml_write_table(Node *tbl, Buf *b, const char *prefix, int print_header) {
    int has_direct = 0, has_child = 0;
    for (int i = 0; i < tbl->count; i++) {
        Node *m = tbl->items[i];
        if (m->type == N_OBJ || toml_is_aot(m)) has_child = 1;
        else has_direct = 1;
    }
    if (print_header && (has_direct || !has_child)) {
        if (b->size() > 0) b->append_ch('\n');
        b->append_ch('[');
        b->append(prefix);
        b->append("]\n");
    }
    /* scalars and plain arrays first */
    for (int i = 0; i < tbl->count; i++) {
        Node *m = tbl->items[i];
        int is_sub_table = m->type == N_OBJ;
        int is_aot = toml_is_aot(m);
        if (is_sub_table || is_aot) continue;
        toml_key_out(b, m->key == (char *)0 ? "" : m->key);
        b->append(" = ");
        toml_value_out(b, m);
        b->append_ch('\n');
    }
    /* sub-tables */
    for (int i = 0; i < tbl->count; i++) {
        Node *m = tbl->items[i];
        if (m->type != N_OBJ) continue;
        char sub[1024];
        const char *k = m->key == (char *)0 ? "" : m->key;
        Buf nb = Buf();
        nb.append(prefix);
        if (nb.size() > 0) nb.append_ch('.');
        if (toml_bare_ok(k)) nb.append(k);
        else {
            nb.append_ch('"');
            nb.append(k);
            nb.append_ch('"');
        }
        snprintf(sub, sizeof(sub), "%s", nb.cstr());
        toml_write_table(m, b, sub, 1);
    }
    /* arrays of tables */
    for (int i = 0; i < tbl->count; i++) {
        Node *m = tbl->items[i];
        if (!toml_is_aot(m)) continue;
        const char *k = m->key == (char *)0 ? "" : m->key;
        Buf nb = Buf();
        nb.append(prefix);
        if (nb.size() > 0) nb.append_ch('.');
        if (toml_bare_ok(k)) nb.append(k);
        else {
            nb.append_ch('"');
            nb.append(k);
            nb.append_ch('"');
        }
        for (int j = 0; j < m->count; j++) {
            if (b->size() > 0) b->append_ch('\n');
            b->append("[[");
            b->append(nb.cstr());
            b->append("]]\n");
            toml_write_table(m->items[j], b, nb.cstr(), 0);
        }
    }
}

static void toml_write(Node *root, Buf *b) {
    if (root->type != N_OBJ) {
        b->append("# top-level value is not a table; wrapped as 'value'\n");
        Node *w = node_new(N_OBJ);
        node_set(w, "value", root);
        root = w;
    }
    toml_write_table(root, b, "", 0);
}

/* ------------------------------------------------------------------ */
/* XML parser                                                          */
/* ------------------------------------------------------------------ */

static void xml_entity(Buf *b, const char *name, size_t len) {
    if (len == 3 && strncmp(name, "amp", 3) == 0) b->append_ch('&');
    else if (len == 2 && strncmp(name, "lt", 2) == 0) b->append_ch('<');
    else if (len == 2 && strncmp(name, "gt", 2) == 0) b->append_ch('>');
    else if (len == 4 && strncmp(name, "quot", 4) == 0) b->append_ch('"');
    else if (len == 4 && strncmp(name, "apos", 4) == 0) b->append_ch('\'');
    else if (len > 1 && name[0] == '#') {
        long cp = 0;
        if (name[1] == 'x' || name[1] == 'X') cp = strtol(name + 2, (char **)0, 16);
        else cp = strtol(name + 1, (char **)0, 10);
        utf8_append(b, (uint32_t)cp);
    } else {
        b->append_ch('&');
        b->append_n(name, len);
        b->append_ch(';');
    }
}

static void xml_unescape(const char *s, size_t len, Buf *out) {
    size_t i = 0;
    while (i < len) {
        if (s[i] == '&') {
            size_t j = i + 1;
            while (j < len && s[j] != ';' && j - i < 16) j++;
            if (j < len && s[j] == ';') {
                xml_entity(out, s + i + 1, j - i - 1);
                i = j + 1;
                continue;
            }
        }
        out->append_ch(s[i]);
        i++;
    }
}

static int xml_name_char(int c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-' || c == '.' || c == ':' || c >= 0x80;
}

class XmlParser {
    const char *s;
    size_t len;
    size_t pos;
    int line;

    XmlParser(const char *src, size_t n) {
        this->s = src;
        this->len = n;
        this->pos = 0;
        this->line = 1;
    }

    int startswith(const char *lit) {
    size_t n = strlen(lit);
    return this->pos + n <= this->len && strncmp(this->s + this->pos, lit, n) == 0;
}

    void skip_ws(void) {
    while (this->pos < this->len && (this->s[this->pos] == ' ' || this->s[this->pos] == '\t' || this->s[this->pos] == '\n' || this->s[this->pos] == '\r')) {
        if (this->s[this->pos] == '\n') this->line++;
        this->pos++;
    }
}

    int name(char *out, size_t cap) {
    size_t n = 0;
    while (this->pos < this->len && xml_name_char((unsigned char)this->s[this->pos])) {
        if (n + 1 < cap) out[n] = this->s[this->pos];
        n++;
        this->pos++;
    }
    if (n == 0) return -1;
    if (n >= cap) n = cap - 1;
    out[n] = 0;
    return 0;
}

    void skip_misc(void) {
    for (;;) {
        this->skip_ws();
        if (this->pos + 1 < this->len && this->s[this->pos] == '<' && this->s[this->pos + 1] == '?') {
            while (this->pos + 1 < this->len && !(this->s[this->pos] == '?' && this->s[this->pos + 1] == '>')) this->pos++;
            if (this->pos + 1 < this->len) this->pos += 2;
            continue;
        }
        if (this->pos + 3 < this->len && strncmp(this->s + this->pos, "<!--", 4) == 0) {
            this->pos += 4;
            while (this->pos + 2 < this->len && strncmp(this->s + this->pos, "-->", 3) != 0) {
                if (this->s[this->pos] == '\n') this->line++;
                this->pos++;
            }
            if (this->pos + 2 < this->len) this->pos += 3;
            continue;
        }
        if (this->pos + 8 < this->len && strncmp(this->s + this->pos, "<!DOCTYPE", 9) == 0) {
            while (this->pos < this->len && this->s[this->pos] != '>') this->pos++;
            if (this->pos < this->len) this->pos++;
            continue;
        }
        break;
    }
}

/* Wrap element content in the xml2json convention: attributes as @name, text as #text. */
    void attach(Node *obj, const char *name, Node *content) {
    if (content->type == N_OBJ) {
        /* merge attribute/text members directly into the element object */
        for (int i = 0; i < content->count; i++) {
            Node *m = content->items[i];
            node_add_repeatable(obj, m->key == (char *)0 ? "" : m->key, m);
        }
        return;
    }
    if (content->type == N_NULL) {
        node_add(obj, content);
        content->key = doc_dup_str(name);
        return;
    }
    if (content->type == N_STR) {
        content->key = doc_dup_str(name);
        node_add(obj, content);
        return;
    }
    node_add(obj, content);
    content->key = doc_dup_str(name);
}

    CPLUS_NULLABLE Node *element(int depth) {
    if (depth > 128) {
        set_err("xml line %d: nesting too deep", this->line);
        return (Node *)0;
    }
    if (!(this->pos < this->len && this->s[this->pos] == '<')) {
        set_err("xml line %d: expected '<'", this->line);
        return (Node *)0;
    }
    this->pos++;
    char tag[128];
    if (this->name(tag, sizeof(tag)) != 0) {
        set_err("xml line %d: expected element name", this->line);
        return (Node *)0;
    }
    Node *attrs = node_new(N_OBJ);
    /* attributes */
    for (;;) {
        this->skip_ws();
        if (this->pos >= this->len) {
            set_err("xml line %d: unterminated start tag <%s>", this->line, tag);
            return (Node *)0;
        }
        char c = this->s[this->pos];
        if (c == '>' || c == '/') break;
        char aname[128];
        if (this->name(aname, sizeof(aname)) != 0) {
            set_err("xml line %d: expected attribute name in <%s>", this->line, tag);
            return (Node *)0;
        }
        this->skip_ws();
        if (this->pos >= this->len || this->s[this->pos] != '=') {
            set_err("xml line %d: expected '=' after attribute '%s'", this->line, aname);
            return (Node *)0;
        }
        this->pos++;
        this->skip_ws();
        if (this->pos >= this->len || (this->s[this->pos] != '"' && this->s[this->pos] != '\'')) {
            set_err("xml line %d: expected quoted value for attribute '%s'", this->line, aname);
            return (Node *)0;
        }
        char q = this->s[this->pos++];
        size_t vs = this->pos;
        while (this->pos < this->len && this->s[this->pos] != q) {
            if (this->s[this->pos] == '\n') this->line++;
            this->pos++;
        }
        if (this->pos >= this->len) {
            set_err("xml line %d: unterminated attribute value for '%s'", this->line, aname);
            return (Node *)0;
        }
        Buf ab = Buf();
        xml_unescape(this->s + vs, this->pos - vs, &ab);
        this->pos++;
        char ak[160];
        snprintf(ak, sizeof(ak), "@%s", aname);
        node_set(attrs, ak, node_strn(ab.cstr(), ab.size()));
    }
    int self_closing = 0;
    if (this->s[this->pos] == '/') {
        self_closing = 1;
        this->pos++;
    }
    if (this->pos >= this->len || this->s[this->pos] != '>') {
        set_err("xml line %d: expected '>' closing <%s>", this->line, tag);
        return (Node *)0;
    }
    this->pos++;
    Node *content;
    Buf text = Buf();
    Node *children = node_new(N_OBJ);
    int has_children = 0;
    if (!self_closing) {
        for (;;) {
            if (this->pos >= this->len) {
                set_err("xml line %d: unclosed element <%s>", this->line, tag);
                return (Node *)0;
            }
            if (this->s[this->pos] == '<') {
                if (this->pos + 3 < this->len && strncmp(this->s + this->pos, "<!--", 4) == 0) {
                    this->pos += 4;
                    while (this->pos + 2 < this->len && strncmp(this->s + this->pos, "-->", 3) != 0) {
                        if (this->s[this->pos] == '\n') this->line++;
                        this->pos++;
                    }
                    if (this->pos + 2 < this->len) this->pos += 3;
                    continue;
                }
                if (this->pos + 8 < this->len && strncmp(this->s + this->pos, "<![CDATA[", 9) == 0) {
                    this->pos += 9;
                    size_t cs = this->pos;
                    while (this->pos + 2 < this->len && strncmp(this->s + this->pos, "]]>", 3) != 0) {
                        if (this->s[this->pos] == '\n') this->line++;
                        this->pos++;
                    }
                    if (this->pos + 2 >= this->len) {
                        set_err("xml line %d: unterminated CDATA", this->line);
                        return (Node *)0;
                    }
                    text.append_n(this->s + cs, this->pos - cs);
                    this->pos += 3;
                    continue;
                }
                if (this->pos + 1 < this->len && this->s[this->pos + 1] == '/') {
                    /* closing tag */
                    this->pos += 2;
                    char close[128];
                    if (this->name(close, sizeof(close)) != 0) {
                        set_err("xml line %d: expected closing tag name", this->line);
                        return (Node *)0;
                    }
                    this->skip_ws();
                    if (this->pos >= this->len || this->s[this->pos] != '>') {
                        set_err("xml line %d: expected '>' in </%s>", this->line, close);
                        return (Node *)0;
                    }
                    this->pos++;
                    if (strcmp(close, tag) != 0) {
                        set_err("xml line %d: mismatched closing tag </%s> for <%s>", this->line, close, tag);
                        return (Node *)0;
                    }
                    break;
                }
                Node *child = this->element(depth + 1);
                if (child == (Node *)0) return (Node *)0;
                /* child root object has one member: name -> content */
                if (child->count == 1 && child->items[0]->key != (char *)0) {
                    Node *m = child->items[0];
                    char cname[128];
                    snprintf(cname, sizeof(cname), "%s", m->key);
                    m->key = (char *)0;
                    node_add_repeatable(children, cname, m);
                    has_children = 1;
                }
                continue;
            }
            size_t ts = this->pos;
            while (this->pos < this->len && this->s[this->pos] != '<') {
                if (this->s[this->pos] == '\n') this->line++;
                this->pos++;
            }
            xml_unescape(this->s + ts, this->pos - ts, &text);
        }
    }
    /* trim trailing/leading whitespace-only text when there are children */
    size_t tlen = text.size();
    size_t tstart = 0;
    while (tlen > 0 && (text.cstr()[tlen - 1] == ' ' || text.cstr()[tlen - 1] == '\n' || text.cstr()[tlen - 1] == '\t' || text.cstr()[tlen - 1] == '\r'))
        tlen--;
    while (tstart < tlen && (text.cstr()[tstart] == ' ' || text.cstr()[tstart] == '\n' || text.cstr()[tstart] == '\t' || text.cstr()[tstart] == '\r'))
        tstart++;
    Node *wrapper = node_new(N_OBJ);
    if (attrs->count > 0) {
        for (int i = 0; i < attrs->count; i++) node_add(wrapper, attrs->items[i]);
    }
    if (has_children) {
        for (int i = 0; i < children->count; i++) node_add(wrapper, children->items[i]);
        if (tlen > tstart) node_set(wrapper, "#text", node_strn(text.cstr() + tstart, tlen - tstart));
        content = wrapper;
    } else if (attrs->count > 0) {
        if (tlen > tstart) node_set(wrapper, "#text", node_strn(text.cstr() + tstart, tlen - tstart));
        content = wrapper;
    } else {
        if (tlen > tstart) content = node_strn(text.cstr() + tstart, tlen - tstart);
        else content = node_null();
    }
    Node *result = node_new(N_OBJ);
    if (content->type == N_OBJ) {
        /* reuse the wrapper object as the element value */
        node_set(result, tag, content);
    } else {
        node_set(result, tag, content);
    }
    return result;
}
};

/* The XML root element name is carried in the root node's `key`. */
static CPLUS_NULLABLE Node *xml_parse_root(const char *src, size_t len) {
    XmlParser x = XmlParser(src, len);
    x.skip_misc();
    Node *content = x.element(0);
    if (content == (Node *)0) return (Node *)0;
    x.skip_misc();
    if (x.pos != x.len) {
        set_err("xml line %d: trailing content after root element", x.line);
        return (Node *)0;
    }
    if (content->count == 1) {
        Node *v = content->items[0];
        const char *name = v->key == (char *)0 ? "root" : v->key;
        v->key = doc_dup_str(name);
        return v;
    }
    return content;
}

/* ------------------------------------------------------------------ */
/* XML writer                                                          */
/* ------------------------------------------------------------------ */

static void xml_escape(Buf *b, const char *s, int attr) {
    for (const char *p = s; *p != 0; p++) {
        char c = *p;
        if (c == '&') b->append("&amp;");
        else if (c == '<') b->append("&lt;");
        else if (c == '>') b->append("&gt;");
        else if (c == '"' && attr) b->append("&quot;");
        else b->append_ch(c);
    }
}

static void xml_write_node(Buf *b, const char *name, Node *n, int level);

/* Write the members of an element value object (attrs, children, text). */
static void xml_write_elem(Buf *b, const char *name, Node *n, int level) {
    b->repeat(' ', level * 2);
    b->append_ch('<');
    b->append(name);
    if (n->type == N_OBJ) {
        for (int i = 0; i < n->count; i++) {
            Node *m = n->items[i];
            if (m->key != (char *)0 && m->key[0] == '@') {
                b->append_ch(' ');
                b->append(m->key + 1);
                b->append("=\"");
                Node *av = m;
                if (av->type == N_NULL) { /* empty */ }
                else if (av->type == N_STR) xml_escape(b, av->sval, 1);
                else {
                    Buf tmp = Buf();
                    if (av->type == N_BOOL) tmp.append(av->bval ? "true" : "false");
                    else if (av->type == N_INT) tmp.printf("%lld", av->ival);
                    else if (av->type == N_FLOAT) tmp.printf("%.17g", av->fval);
                    xml_escape(b, tmp.cstr(), 1);
                }
                b->append_ch('"');
            }
        }
    }
    /* collect child count */
    int children = 0;
    CPLUS_NULLABLE const char *text = nullptr;
    if (n->type == N_OBJ) {
        for (int i = 0; i < n->count; i++) {
            Node *m = n->items[i];
            if (m->key != (char *)0 && m->key[0] == '@') continue;
            if (m->key != (char *)0 && strcmp(m->key, "#text") == 0) {
                if (m->type == N_STR && m->sval != (char *)0) text = m->sval;
                continue;
            }
            children++;
        }
    } else if (n->type == N_STR && n->sval != (char *)0) {
        text = n->sval;
    } else if (n->type != N_NULL) {
        text = "?";
    }
    if (children == 0) {
        if (text == (const char *)0 || text[0] == 0) {
            b->append("/>\n");
            return;
        }
        b->append_ch('>');
        xml_escape(b, text, 0);
        b->append("</");
        b->append(name);
        b->append(">\n");
        return;
    }
    b->append(">\n");
    if (n->type == N_OBJ) {
        for (int i = 0; i < n->count; i++) {
            Node *m = n->items[i];
            if (m->key == (char *)0 || m->key[0] == '@') continue;
            if (strcmp(m->key, "#text") == 0) continue;
            if (m->type == N_ARR) {
                for (int k = 0; k < m->count; k++) xml_write_node(b, m->key, m->items[k], level + 1);
            } else {
                xml_write_node(b, m->key, m, level + 1);
            }
        }
    }
    b->repeat(' ', level * 2);
    b->append("</");
    b->append(name);
    b->append(">\n");
}

static void xml_write_node(Buf *b, const char *name, Node *n, int level) {
    if (n->type == N_ARR) {
        for (int k = 0; k < n->count; k++) xml_write_node(b, name, n->items[k], level);
        return;
    }
    if (n->type == N_OBJ) {
        xml_write_elem(b, name, n, level);
        return;
    }
    if (n->type == N_NULL) {
        b->repeat(' ', level * 2);
        b->append_ch('<');
        b->append(name);
        b->append("/>\n");
        return;
    }
    b->repeat(' ', level * 2);
    b->append_ch('<');
    b->append(name);
    b->append_ch('>');
    if (n->type == N_STR) xml_escape(b, n->sval == (char *)0 ? "" : n->sval, 0);
    else if (n->type == N_BOOL) b->append(n->bval ? "true" : "false");
    else if (n->type == N_INT) b->printf("%lld", n->ival);
    else if (n->type == N_FLOAT) b->printf("%.17g", n->fval);
    b->append("</");
    b->append(name);
    b->append(">\n");
}

/* Write a full document. The root element name comes from root->key when set
 * (e.g. parsed from XML), otherwise it is "root". */
static void xml_write(Node *root, Buf *b) {
    b->append("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    const char *name = "root";
    if (root->key != (char *)0 && root->key[0] != '@') name = root->key;
    if (root->type == N_OBJ && root->count == 1 && root->items[0]->key != (char *)0 &&
        root->items[0]->key[0] != '@' && root->items[0]->key[0] != '#') {
        /* single-key object: treat that key as the root element name */
        name = root->items[0]->key;
    }
    xml_write_node(b, name, root, 0);
}

/* ------------------------------------------------------------------ */
/* INI parser and writer                                               */
/* ------------------------------------------------------------------ */

static int ini_is_space(int c) { return c == ' ' || c == '\t' || c == '\r'; }

/* Find the first '=' or ':' not inside backticks/quotes. */
static int ini_find_delim(const char *s, size_t len) {
    int in_bt = 0, in_dq = 0, in_sq = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_bt) { if (c == '`') in_bt = 0; continue; }
        if (in_dq) { if (c == '\\') i++; else if (c == '"') in_dq = 0; continue; }
        if (in_sq) { if (c == '\'') in_sq = 0; continue; }
        if (c == '`') { in_bt = 1; continue; }
        if (c == '"') { in_dq = 1; continue; }
        if (c == '\'') { in_sq = 1; continue; }
        if (c == '=' || c == ':') return (int)i;
    }
    return -1;
}

/* Strip an inline comment from an ini value: ';' or '#' after whitespace or at the start. */
static size_t ini_strip_inline_comment(const char *s, size_t len) {
    int in_bt = 0, in_dq = 0, in_sq = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_bt) { if (c == '`') in_bt = 0; continue; }
        if (in_dq) { if (c == '\\') i++; else if (c == '"') in_dq = 0; continue; }
        if (in_sq) { if (c == '\'') in_sq = 0; continue; }
        if (c == '`') { in_bt = 1; continue; }
        if (c == '"') { in_dq = 1; continue; }
        if (c == '\'') { in_sq = 1; continue; }
        if ((c == ';' || c == '#') && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t'))
            return i;
    }
    return len;
}

static CPLUS_NULLABLE Node *ini_parse(const char *src, size_t len) {
    Node *root = node_new(N_OBJ);
    root->v_start = 0;
    root->v_end = 0;
    Node *cur = root;
    size_t pos = 0;
    int line_no = 0;
    while (pos < len) {
        size_t ls = pos;
        while (pos < len && src[pos] != '\n') pos++;
        size_t le = pos;
        size_t line_next = pos < len ? pos + 1 : pos;
        if (pos < len) pos++;
        line_no++;
        size_t lce = le;
        if (lce > ls && src[lce - 1] == '\r') lce--;
        size_t a = ls, b = lce;
        while (a < b && ini_is_space(src[a])) a++;
        while (b > a && ini_is_space(src[b - 1])) b--;
        if (a >= b) continue;
        if (src[a] == ';' || src[a] == '#') continue;
        if (src[a] == '[') {
            size_t e = a + 1;
            while (e < b && src[e] != ']') e++;
            if (e >= b) {
                set_err("ini line %d: expected ']'", line_no);
                return (Node *)0;
            }
            char name[256];
            size_t nlen = e - (a + 1);
            while (nlen > 0 && ini_is_space(src[a + 1 + nlen - 1])) nlen--;
            size_t nstart = a + 1;
            while (nlen > 0 && ini_is_space(src[nstart])) { nstart++; nlen--; }
            if (nlen >= sizeof(name)) nlen = sizeof(name) - 1;
            memcpy(name, src + nstart, nlen);
            name[nlen] = 0;
            cur = root;
            char *p = name;
            for (;;) {
                char *dot = strchr(p, '.');
                if (dot != (char *)0) *dot = 0;
                Node *next = node_get(cur, p);
                if (next == (Node *)0 || next->type != N_OBJ) {
                    next = node_new(N_OBJ);
                    node_set(cur, p, next);
                }
                cur = next;
                if (dot == (char *)0) break;
                p = dot + 1;
            }
            continue;
        }
        int delim = ini_find_delim(src + a, b - a);
        if (delim < 0) {
            set_err("ini line %d: expected 'key = value'", line_no);
            return (Node *)0;
        }
        size_t ke = a + (size_t)delim;
        while (ke > a && ini_is_space(src[ke - 1])) ke--;
        char key[256];
        size_t klen = ke - a;
        if (klen >= sizeof(key)) klen = sizeof(key) - 1;
        memcpy(key, src + a, klen);
        key[klen] = 0;
        size_t vs = a + (size_t)delim + 1;
        while (vs < b && ini_is_space(src[vs])) vs++;
        size_t ve = vs + ini_strip_inline_comment(src + vs, b - vs);
        while (ve > vs && ini_is_space(src[ve - 1])) ve--;
        size_t vvs = vs, vve = ve;
        if (vve - vvs >= 2 && ((src[vvs] == '\x60' && src[vve - 1] == '\x60') ||
            (src[vvs] == '"' && src[vve - 1] == '"') || (src[vvs] == '\'' && src[vve - 1] == '\''))) {
            vvs++; vve--;
        }
        Node *v = node_strn(src + vvs, vve - vvs);
        v->v_start = (long long)vs;
        v->v_end = (long long)ve;
        v->m_start = (long long)ls;
        v->m_end = (long long)line_next;
        v->indent = 0;
        node_set(cur, key, v);
    }
    root->block_end = (long long)len;
    return root;
}

static void ini_write_value(Buf *b, Node *n) {
    n = node_deref(n);
    Buf raw = Buf();
    if (n == (Node *)0 || n->type == N_NULL) {
        b->append("");
        return;
    }
    if (n->type == N_STR) raw.append(n->sval == (char *)0 ? "" : n->sval);
    else if (n->type == N_BOOL) raw.append(n->bval ? "true" : "false");
    else if (n->type == N_INT) raw.printf("%lld", n->ival);
    else if (n->type == N_FLOAT) {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "%.17g", n->fval);
        raw.append(tmp);
    } else if (n->type == N_ARR) {
        for (int i = 0; i < n->count; i++) {
            if (i > 0) raw.append(",");
            Node *it = node_deref(n->items[i]);
            if (it != (Node *)0 && it->type == N_STR) raw.append(it->sval);
            else if (it != (Node *)0 && it->type == N_INT) raw.printf("%lld", it->ival);
            else if (it != (Node *)0 && it->type == N_BOOL) raw.append(it->bval ? "true" : "false");
        }
    } else {
        json_write(n, &raw, 0, 0, 1);
    }
    int needs_bt = 0;
    for (size_t i = 0; i < raw.size(); i++) {
        char c = raw.cstr()[i];
        if (c == ';' || c == '#' || c == '=' || c == ':' || c == '\n') needs_bt = 1;
    }
    if (raw.size() > 0 && (raw.cstr()[0] == ' ' || raw.cstr()[raw.size() - 1] == ' ')) needs_bt = 1;
    if (needs_bt) {
        b->append_ch('`');
        b->append(raw.cstr());
        b->append_ch('`');
    } else {
        b->append(raw.cstr());
    }
}

static void ini_write_section(Node *obj, Buf *b, const char *prefix) {
    for (int i = 0; i < obj->count; i++) {
        Node *v = node_deref(obj->items[i]);
        const char *k = obj->items[i]->key == (char *)0 ? "" : obj->items[i]->key;
        if (v != (Node *)0 && v->type == N_OBJ) continue;
        b->append(k);
        b->append(" = ");
        ini_write_value(b, v);
        b->append_ch('\n');
    }
    for (int i = 0; i < obj->count; i++) {
        Node *v = node_deref(obj->items[i]);
        const char *k = obj->items[i]->key == (char *)0 ? "" : obj->items[i]->key;
        if (v == (Node *)0 || v->type != N_OBJ) continue;
        b->append_ch('\n');
        b->append_ch('[');
        if (prefix != (const char *)0 && prefix[0] != 0) {
            b->append(prefix);
            b->append_ch('.');
        }
        b->append(k);
        b->append("]\n");
        Buf np = Buf();
        if (prefix != (const char *)0 && prefix[0] != 0) { np.append(prefix); np.append_ch('.'); }
        np.append(k);
        ini_write_section(v, b, np.cstr());
    }
}

static void ini_write(Node *root, Buf *b) {
    root = node_deref(root);
    if (root == (Node *)0) return;
    if (root->type != N_OBJ) {
        ini_write_value(b, root);
        b->append_ch('\n');
        return;
    }
    ini_write_section(root, b, "");
}

/* ------------------------------------------------------------------ */
/* CSV / TSV parser and writer                                         */
/* ------------------------------------------------------------------ */

/* Split one CSV record (possibly spanning quoted newlines). */
static int csv_next_record(const char *src, size_t len, size_t *pos, char delim, char ***out_fields, size_t **out_lens, int *out_count) {
    int cap = 8;
    char **fields = (char **)doc_alloc((size_t)cap * sizeof(char *));
    size_t *lens = (size_t *)doc_alloc((size_t)cap * sizeof(size_t));
    int n = 0;
    size_t p = *pos;
    if (p >= len) { *out_fields = fields; *out_lens = lens; *out_count = 0; return 0; }
    for (;;) {
        Buf f = Buf();
        if (p < len && src[p] == '"') {
            p++;
            for (;;) {
                if (p >= len) break;
                if (src[p] == '"') {
                    if (p + 1 < len && src[p + 1] == '"') { f.append_ch('"'); p += 2; continue; }
                    p++;
                    break;
                }
                f.append_ch(src[p++]);
            }
        } else {
            while (p < len && src[p] != delim && src[p] != '\n' && src[p] != '\r') f.append_ch(src[p++]);
        }
        if (n == cap) {
            int ncap = cap * 2;
            char **nf = (char **)doc_alloc((size_t)ncap * sizeof(char *));
            size_t *nl = (size_t *)doc_alloc((size_t)ncap * sizeof(size_t));
            for (int i = 0; i < n; i++) { nf[i] = fields[i]; nl[i] = lens[i]; }
            fields = nf;
            lens = nl;
            cap = ncap;
        }
        fields[n] = doc_dup(f.cstr(), f.size());
        lens[n] = f.size();
        n++;
        if (p < len && src[p] == delim) { p++; continue; }
        if (p < len && src[p] == '\r') p++;
        if (p < len && src[p] == '\n') p++;
        break;
    }
    *pos = p;
    *out_fields = fields;
    *out_lens = lens;
    *out_count = n;
    return 0;
}

static Node *csv_parse_delim(const char *src, size_t len, char delim) {
    size_t pos = 0;
    CPLUS_NULLABLE char **fields = nullptr;
    CPLUS_NULLABLE size_t *lens = nullptr;
    int nf = 0;
    while (pos < len && (src[pos] == '\n' || src[pos] == '\r')) pos++;
    if (pos >= len) return node_new(N_ARR);
    csv_next_record(src, len, &pos, delim, &fields, &lens, &nf);
    int ncols = nf;
    char **headers = (char **)doc_alloc((size_t)(ncols > 0 ? ncols : 1) * sizeof(char *));
    for (int i = 0; i < ncols; i++) headers[i] = fields[i];
    Node *arr = node_new(N_ARR);
    while (pos < len) {
        while (pos < len && (src[pos] == '\n' || src[pos] == '\r')) pos++;
        if (pos >= len) break;
        csv_next_record(src, len, &pos, delim, &fields, &lens, &nf);
        if (nf == 0) break;
        if (nf == 1 && lens[0] == 0) continue;
        Node *row = node_new(N_OBJ);
        for (int i = 0; i < ncols; i++) {
            const char *cell = i < nf ? fields[i] : "";
            Node *v = yaml_scalar(cell, strlen(cell));
            node_set(row, headers[i], v);
        }
        node_add(arr, row);
    }
    return arr;
}

static void csv_write_cell(Buf *b, const char *s, char delim, int force_quote) {
    int quote = force_quote;
    for (const char *p = s; *p != 0; p++) {
        if (*p == delim || *p == '"' || *p == '\n' || *p == '\r') { quote = 1; break; }
    }
    if (!quote) { b->append(s); return; }
    b->append_ch('"');
    for (const char *p = s; *p != 0; p++) {
        if (*p == '"') b->append("\"\"");
        else b->append_ch(*p);
    }
    b->append_ch('"');
}

static void node_scalar_text(Buf *b, Node *n) {
    n = node_deref(n);
    if (n == (Node *)0 || n->type == N_NULL) return;
    if (n->type == N_STR) b->append(n->sval == (char *)0 ? "" : n->sval);
    else if (n->type == N_BOOL) b->append(n->bval ? "true" : "false");
    else if (n->type == N_INT) b->printf("%lld", n->ival);
    else if (n->type == N_FLOAT) {
        char tmp[64];
        if (n->fval == (double)(long long)n->fval && n->fval < 1e15 && n->fval > -1e15) snprintf(tmp, sizeof(tmp), "%.1f", n->fval);
        else snprintf(tmp, sizeof(tmp), "%.17g", n->fval);
        b->append(tmp);
    } else json_write(n, b, 0, 0, 1);
}

static void csv_write_delim(Node *root, Buf *b, char delim) {
    root = node_deref(root);
    if (root == (Node *)0) return;
    if (root->type != N_ARR) {
        /* single map: header + one row */
        Node *o = root->type == N_OBJ ? root : (Node *)0;
        if (o == (Node *)0) return;
        for (int i = 0; i < o->count; i++) {
            if (i > 0) b->append_ch(delim);
            csv_write_cell(b, o->items[i]->key == (char *)0 ? "" : o->items[i]->key, delim, 0);
        }
        b->append_ch('\n');
        for (int i = 0; i < o->count; i++) {
            if (i > 0) b->append_ch(delim);
            Buf cell = Buf();
            node_scalar_text(&cell, o->items[i]);
            csv_write_cell(b, cell.cstr(), delim, 0);
        }
        b->append_ch('\n');
        return;
    }
    /* list of lists: write as-is; list of maps: header from first map keys */
    int has_map = 0;
    for (int i = 0; i < root->count; i++) {
        Node *it = node_deref(root->items[i]);
        if (it != (Node *)0 && it->type == N_OBJ) { has_map = 1; break; }
    }
    if (has_map && root->count > 0) {
        Node *first = node_deref(root->items[0]);
        if (first != (Node *)0 && first->type == N_OBJ) {
            for (int i = 0; i < first->count; i++) {
                if (i > 0) b->append_ch(delim);
                csv_write_cell(b, first->items[i]->key == (char *)0 ? "" : first->items[i]->key, delim, 0);
            }
            b->append_ch('\n');
            for (int r = 0; r < root->count; r++) {
                Node *row = node_deref(root->items[r]);
                if (row == (Node *)0 || row->type != N_OBJ) continue;
                for (int i = 0; i < first->count; i++) {
                    if (i > 0) b->append_ch(delim);
                    Node *v = node_get(row, first->items[i]->key == (char *)0 ? "" : first->items[i]->key);
                    Buf cell = Buf();
                    node_scalar_text(&cell, v);
                    csv_write_cell(b, cell.cstr(), delim, 0);
                }
                b->append_ch('\n');
            }
            return;
        }
    }
    for (int r = 0; r < root->count; r++) {
        Node *row = node_deref(root->items[r]);
        if (row == (Node *)0) continue;
        if (row->type == N_ARR) {
            for (int i = 0; i < row->count; i++) {
                if (i > 0) b->append_ch(delim);
                Buf cell = Buf();
                node_scalar_text(&cell, row->items[i]);
                csv_write_cell(b, cell.cstr(), delim, 0);
            }
            b->append_ch('\n');
        } else {
            Buf cell = Buf();
            node_scalar_text(&cell, row);
            csv_write_cell(b, cell.cstr(), delim, 0);
            b->append_ch('\n');
        }
    }
}

/* ------------------------------------------------------------------ */
/* Query: dotted path with [index]                                     */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE Node *query_path(Node *root, const char *path) {
    if (path[0] == 0) return root;
    Node *cur = root;
    const char *p = path;
    while (*p != 0) {
        if (*p == '.') {
            p++;
            continue;
        }
        if (*p == '[') {
            p++;
            char *end = nullptr;
            long idx = strtol(p, &end, 10);
            if (end == p || *end != ']' || idx < 0) {
                set_err("query: invalid index in path near '[%s'", p);
                return (Node *)0;
            }
            if (cur->type != N_ARR) {
                set_err("query: cannot index non-array with [%ld]", idx);
                return (Node *)0;
            }
            if (idx >= cur->count) {
                set_err("query: index %ld out of range (array has %d elements)", idx, cur->count);
                return (Node *)0;
            }
            cur = cur->items[idx];
            p = end + 1;
            continue;
        }
        /* key segment up to '.' or '[' */
        const char *ks = p;
        while (*p != 0 && *p != '.' && *p != '[') p++;
        size_t klen = (size_t)(p - ks);
        char key[256];
        if (klen >= sizeof(key)) klen = sizeof(key) - 1;
        memcpy(key, ks, klen);
        key[klen] = 0;
        if (cur->type != N_OBJ) {
            set_err("query: cannot descend into non-object with key '%s'", key);
            return (Node *)0;
        }
        Node *next = node_get(cur, key);
        if (next == (Node *)0) {
            set_err("query: key '%s' not found", key);
            return (Node *)0;
        }
        cur = next;
    }
    return cur;
}

/* ------------------------------------------------------------------ */
/* Expression language: AST and parser                                 */
/* ------------------------------------------------------------------ */

typedef enum {
    E_IDENT, E_FIELD, E_INDEX, E_SLICE, E_ITER, E_RECURSE, E_LITERAL, E_PIPE, E_COMMA,
    E_ARRAY, E_OBJECT, E_CALL, E_BINARY, E_UNARY, E_IF, E_ASSIGN, E_VAR_BIND, E_VAR,
    E_OPTIONAL, E_STR_INTERP
} EKind;

typedef struct Expr Expr;
struct Expr {
    EKind kind;
    char *name;        /* field key/pattern, function name, variable, operator */
    char *text;        /* string literal */
    Node *lit;         /* literal value */
    Expr *a;
    Expr *b;
    Expr *c;
    Expr **args;
    int argc;
    Expr **keys;       /* object constructor keys, NULL when static */
    char **static_keys;
    int nentries;
    int opt;           /* suppress errors from this node */
};

static Expr *ex_new(EKind k) {
    Expr *e = (Expr *)doc_alloc(sizeof(Expr));
    memset(e, 0, sizeof(Expr));
    e->kind = k;
    return e;
}

static int ep_is_ident_start(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int ep_is_ident_char(int c) {
    return ep_is_ident_start(c) || (c >= '0' && c <= '9');
}

class ExprParser {
    const char *s;
    size_t len;
    size_t pos;

    ExprParser(const char *text, size_t n) {
        this->s = text;
        this->len = n;
        this->pos = 0;
    }

    void ws(void) {
    if (this->s == nullptr) return;
    while (this->pos < this->len) {
        char c = this->s[this->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') this->pos++;
        else break;
    }
}

    int peek(void) {
    if (this->s == nullptr) return -1;
    return this->pos < this->len ? (unsigned char)this->s[this->pos] : -1;
}

    int word(const char *w) {
    if (this->s == nullptr) return 0;
    this->ws();
    if (this->s == nullptr) return 0;
    size_t n = strlen(w);
    if (this->pos + n > this->len) return 0;
    if (strncmp(this->s + this->pos, w, n) != 0) return 0;
    if (this->pos + n < this->len && ep_is_ident_char((unsigned char)this->s[this->pos + n])) return 0;
    return 1;
}

    int take_word(const char *w) {
    if (this->s == nullptr) return 0;
    if (!this->word(w)) return 0;
    this->pos += strlen(w);
    return 1;
}

    int str_startswith(const char *lit) {
    if (this->s == nullptr) return 0;
    size_t n = strlen(lit);
    if (this->pos + n > this->len) return 0;
    return strncmp(this->s + this->pos, lit, n) == 0;
}

    void err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof(g_err), fmt, ap);
    va_end(ap);
}


/* Read a double/single quoted string, handling interpolation in "..." strings. */
    CPLUS_NULLABLE Expr *string(void) {
    if (this->s == nullptr) return nullptr;
    char q = this->s[this->pos++];
    Buf cur = Buf();
    Expr **parts = nullptr;
    int nparts = 0, cap = 0;
    int had_interp = 0;
    for (;;) {
        if (this->pos >= this->len) {
            this->err("unterminated string in expression");
            return nullptr;
        }
        char c = this->s[this->pos++];
        if (c == q) break;
        if (c == '\\' && this->pos < this->len) {
            char e = this->s[this->pos++];
            if (e == 'n') cur.append_ch('\n');
            else if (e == 't') cur.append_ch('\t');
            else if (e == 'r') cur.append_ch('\r');
            else if (e == '"') cur.append_ch('"');
            else if (e == '\'') cur.append_ch('\'');
            else if (e == '\\') cur.append_ch('\\');
            else if (e == '/') cur.append_ch('/');
            else if (e == 'u' && this->pos + 4 <= this->len) {
                uint32_t cp = 0;
                int ok = 1;
                for (int k = 0; k < 4; k++) {
                    int h = (unsigned char)this->s[this->pos + k];
                    int d = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                    if (d < 0) { ok = 0; break; }
                    cp = (cp << 4) | (uint32_t)d;
                }
                if (ok) {
                    this->pos += 4;
                    utf8_append(&cur, cp);
                } else cur.append("\\u");
            } else if (e == '(' && q == '"') {
                /* interpolation: find the matching ')' */
                had_interp = 1;
                Expr *lit = ex_new(E_LITERAL);
                lit->lit = node_strn(cur.cstr(), cur.size());
                cur.reset();
                if (nparts == cap) {
                    int ncap = cap == 0 ? 4 : cap * 2;
                    Expr **np = (Expr **)doc_alloc((size_t)ncap * sizeof(Expr *));
                    if (parts != nullptr) { for (int i = 0; i < nparts; i++) np[i] = parts[i]; }
                    parts = np;
                    cap = ncap;
                }
                if (parts != nullptr) { parts[nparts++] = lit; }
                size_t es = this->pos;
                int depth = 1, in_s = 0, in_d = 0;
                while (this->pos < this->len) {
                    char d = this->s[this->pos];
                    if (in_d) { if (d == '\\') this->pos++; else if (d == '"') in_d = 0; }
                    else if (in_s) { if (d == '\'') in_s = 0; }
                    else if (d == '"') in_d = 1;
                    else if (d == '\'') in_s = 1;
                    else if (d == '(') depth++;
                    else if (d == ')') { depth--; if (depth == 0) break; }
                    this->pos++;
                }
                if (this->pos >= this->len) {
                    this->err("unterminated interpolation");
                    return nullptr;
                }
                ExprParser sub = ExprParser(this->s + es, this->pos - es);
                Expr *inner = sub.pipe();
                if (inner == nullptr) return nullptr;
                this->pos++; /* ')' */
                if (nparts == cap) {
                    int ncap = cap == 0 ? 4 : cap * 2;
                    Expr **np = (Expr **)doc_alloc((size_t)ncap * sizeof(Expr *));
                    if (parts != nullptr) { for (int i = 0; i < nparts; i++) np[i] = parts[i]; }
                    parts = np;
                    cap = ncap;
                }
                if (parts != nullptr) { parts[nparts++] = inner; }
            } else {
                cur.append_ch('\\');
                cur.append_ch(e);
            }
        } else {
            cur.append_ch(c);
        }
    }
    if (!had_interp) {
        Expr *e = ex_new(E_LITERAL);
        e->lit = node_strn(cur.cstr(), cur.size());
        return e;
    }
    Expr *lit = ex_new(E_LITERAL);
    lit->lit = node_strn(cur.cstr(), cur.size());
    if (nparts == cap) {
        int ncap = cap == 0 ? 4 : cap * 2;
        Expr **np = (Expr **)doc_alloc((size_t)ncap * sizeof(Expr *));
        if (parts != nullptr) { for (int i = 0; i < nparts; i++) np[i] = parts[i]; }
        parts = np;
        cap = ncap;
    }
    if (parts != nullptr) { parts[nparts++] = lit; }
    Expr *e = ex_new(E_STR_INTERP);
    e->args = parts;
    e->argc = nparts;
    return e;
}

    Expr *field_suffix(Expr *base) {
    if (this->s == nullptr) return nullptr;
    Expr *f = ex_new(E_FIELD);
    f->a = base;
    if (this->peek() == '"') {
        Expr *s = this->string();
        if (s == nullptr) return nullptr;
        f->name = doc_dup_str(s->lit->sval);
        return f;
    }
    size_t start = this->pos;
    while (this->pos < this->len) {
        int c = (unsigned char)this->s[this->pos];
        if (ep_is_ident_char(c) || c == '-' || c == '*') this->pos++;
        else break;
    }
    if (this->pos == start) {
        this->err("expected field name after '.'");
        return nullptr;
    }
    f->name = doc_dup(this->s + start, this->pos - start);
    return f;
}

    Expr *index_suffix(Expr *base) {
    if (this->s == nullptr) return nullptr;
    this->pos++; /* '[' */
    this->ws();
    if (this->peek() == ']') {
        this->pos++;
        Expr *it = ex_new(E_ITER);
        it->a = base;
        return it;
    }
    Expr *first = this->pipe();
    if (first == nullptr) return nullptr;
    this->ws();
    if (this->peek() == ':') {
        this->pos++;
        this->ws();
        Expr *second = nullptr;
        if (this->peek() != ']') {
            second = this->pipe();
            if (second == nullptr) return nullptr;
        }
        this->ws();
        if (this->peek() != ']') { this->err("expected ']' in slice"); return nullptr; }
        this->pos++;
        Expr *sl = ex_new(E_SLICE);
        sl->a = base;
        sl->b = first;
        sl->c = second;
        return sl;
    }
    if (this->peek() != ']') { this->err("expected ']'"); return nullptr; }
    this->pos++;
    Expr *ix = ex_new(E_INDEX);
    ix->a = base;
    ix->b = first;
    return ix;
}

    Expr *primary(void) {
    if (this->s == nullptr) return nullptr;
    this->ws();
    int c = this->peek();
    if (c < 0) { this->err("unexpected end of expression"); return nullptr; }
    if (c == '.') {
        if (this->pos + 1 < this->len && this->s[this->pos + 1] == '.') {
            this->pos += 2;
            return ex_new(E_RECURSE);
        }
        this->pos++;
        Expr *id = ex_new(E_IDENT);
        if (this->pos < this->len) {
            int d = (unsigned char)this->s[this->pos];
            if (ep_is_ident_start(d) || d == '"' || d == '*') {
                Expr *f = this->field_suffix(id);
                return f;
            }
        }
        return id;
    }
    if (c == '(') {
        this->pos++;
        Expr *e = this->pipe();
        if (e == nullptr) return nullptr;
        this->ws();
        if (this->peek() != ')') { this->err("expected ')'"); return nullptr; }
        this->pos++;
        return e;
    }
    if (c == '[') {
        this->pos++;
        this->ws();
        Expr *arr = ex_new(E_ARRAY);
        if (this->peek() == ']') {
            this->pos++;
            return arr;
        }
        Expr *inner = this->pipe();
        if (inner == nullptr) return nullptr;
        this->ws();
        if (this->peek() != ']') { this->err("expected ']' in array"); return nullptr; }
        this->pos++;
        arr->a = inner;
        return arr;
    }
    if (c == '{') {
        this->pos++;
        Expr *obj = ex_new(E_OBJECT);
        Expr **keys = nullptr;
        char **sk = nullptr;
        Expr **vals = nullptr;
        int n = 0, cap = 0;
        this->ws();
        if (this->peek() == '}') { this->pos++; obj->nentries = 0; return obj; }
        for (;;) {
            this->ws();
            char *skey = nullptr;
            Expr *kexpr = nullptr;
            if (this->peek() == '"') {
                Expr *s = this->string();
                if (s == nullptr) return nullptr;
                skey = doc_dup_str(s->lit->sval);
            } else if (this->peek() == '(') {
                this->pos++;
                kexpr = this->pipe();
                if (kexpr == nullptr) return nullptr;
                this->ws();
                if (this->peek() != ')') { this->err("expected ')' in object key"); return nullptr; }
                this->pos++;
            } else {
                size_t st = this->pos;
                while (this->pos < this->len && (ep_is_ident_char((unsigned char)this->s[this->pos]) || this->s[this->pos] == '-')) this->pos++;
                if (this->pos == st) { this->err("expected object key"); return nullptr; }
                skey = doc_dup(this->s + st, this->pos - st);
            }
            this->ws();
            if (this->peek() != ':') { this->err("expected ':' in object"); return nullptr; }
            this->pos++;
            Expr *val = this->pipe_nc();
            if (val == nullptr) return nullptr;
            if (n == cap) {
                int ncap = cap == 0 ? 4 : cap * 2;
                Expr **nk = (Expr **)doc_alloc((size_t)ncap * sizeof(Expr *));
                char **ns = (char **)doc_alloc((size_t)ncap * sizeof(char *));
                Expr **nv = (Expr **)doc_alloc((size_t)ncap * sizeof(Expr *));
                if (keys != nullptr && sk != nullptr && vals != nullptr) { for (int i = 0; i < n; i++) { nk[i] = keys[i]; ns[i] = sk[i]; nv[i] = vals[i]; } }
                keys = nk; sk = ns; vals = nv; cap = ncap;
            }
            if (keys != nullptr && sk != nullptr && vals != nullptr) { keys[n] = kexpr; sk[n] = skey; vals[n] = val; } n++;
            this->ws();
            if (this->peek() == ',') { this->pos++; continue; }
            if (this->peek() == '}') { this->pos++; break; }
            this->err("expected ',' or '}' in object");
            return nullptr;
        }
        obj->nentries = n;
        obj->keys = keys;
        obj->static_keys = sk;
        obj->args = vals;
        return obj;
    }
    if (c == '"' || c == '\'') {
        return this->string();
    }
    if (c == '$') {
        this->pos++;
        size_t st = this->pos;
        while (this->pos < this->len && ep_is_ident_char((unsigned char)this->s[this->pos])) this->pos++;
        if (this->pos == st) { this->err("expected variable name"); return nullptr; }
        Expr *v = ex_new(E_VAR);
        v->name = doc_dup(this->s + st, this->pos - st);
        return v;
    }
    if (c == '-') {
        this->pos++;
        Expr *u = ex_new(E_UNARY);
        u->name = doc_dup_str("-");
        u->a = this->primary();
        if (u->a == nullptr) return nullptr;
        return u;
    }
    if ((c >= '0' && c <= '9')) {
        size_t st = this->pos;
        while (this->pos < this->len) {
            int d = (unsigned char)this->s[this->pos];
            if ((d >= '0' && d <= '9') || d == '.' || d == 'e' || d == 'E' || d == '+' || d == '-') {
                if ((d == '+' || d == '-') && !(this->s[this->pos - 1] == 'e' || this->s[this->pos - 1] == 'E')) break;
                this->pos++;
            } else break;
        }
        char tmp[128];
        size_t n = this->pos - st;
        if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
        memcpy(tmp, this->s + st, n);
        tmp[n] = 0;
        Expr *e = ex_new(E_LITERAL);
        e->lit = node_typed_str(tmp);
        return e;
    }
    if (ep_is_ident_start(c)) {
        size_t st = this->pos;
        while (this->pos < this->len && ep_is_ident_char((unsigned char)this->s[this->pos])) this->pos++;
        char *word = doc_dup(this->s + st, this->pos - st);
        if (strcmp(word, "true") == 0 || strcmp(word, "false") == 0 || strcmp(word, "null") == 0) {
            Expr *e = ex_new(E_LITERAL);
            e->lit = node_typed_str(word);
            return e;
        }
        if (strcmp(word, "if") == 0) {
            return this->if_expr();
        }
        if (strcmp(word, "and") == 0 || strcmp(word, "or") == 0) {
            this->err("unexpected '%s'", word);
            return nullptr;
        }
        Expr *call = ex_new(E_CALL);
        call->name = word;
        this->ws();
        if (this->peek() == '(') {
            this->pos++;
            this->ws();
            Expr **args = nullptr;
            int argc = 0, cap = 0;
            if (this->peek() != ')') {
                for (;;) {
                    Expr *arg = this->pipe_nc();
                    if (arg == nullptr) return nullptr;
                    if (argc == cap) {
                        int ncap = cap == 0 ? 4 : cap * 2;
                        Expr **na = (Expr **)doc_alloc((size_t)ncap * sizeof(Expr *));
                        if (args != nullptr) { for (int i = 0; i < argc; i++) na[i] = args[i]; }
                        args = na;
                        cap = ncap;
                    }
                    if (args != nullptr) { args[argc] = arg; } argc++;
                    this->ws();
                    if (this->peek() == ';') { this->pos++; this->ws(); continue; }
                    if (this->peek() == ',') { this->pos++; this->ws(); continue; }
                    break;
                }
            }
            this->ws();
            if (this->peek() != ')') { this->err("expected ')' after %s arguments", word); return nullptr; }
            this->pos++;
            call->args = args;
            call->argc = argc;
        }
        return call;
    }
    this->err("unexpected character '%c' in expression", c);
    return nullptr;
}

    Expr *if_expr(void) {
    if (this->s == nullptr) return nullptr;
    Expr *conds[32];
    Expr *thens[32];
    int n = 0;
    Expr *cur_cond = this->pipe();
    if (cur_cond == nullptr) return nullptr;
    for (;;) {
        if (!this->take_word("then")) { this->err("expected 'then'"); return nullptr; }
        Expr *cur_then = this->pipe();
        if (cur_then == nullptr) return nullptr;
        if (n >= 32) { this->err("too many elif branches"); return nullptr; }
        conds[n] = cur_cond;
        thens[n] = cur_then;
        n++;
        if (this->take_word("elif")) {
            cur_cond = this->pipe();
            if (cur_cond == nullptr) return nullptr;
            continue;
        }
        break;
    }
    Expr *els = nullptr;
    if (this->take_word("else")) {
        els = this->pipe();
        if (els == nullptr) return nullptr;
    }
    if (!this->take_word("end")) { this->err("expected 'end'"); return nullptr; }
    Expr *result = els;
    for (int i = n - 1; i >= 0; i--) {
        Expr *e = ex_new(E_IF);
        e->a = conds[i];
        e->b = thens[i];
        e->c = result;
        result = e;
    }
    return result;
}

    Expr *postfix(void) {
    if (this->s == nullptr) return nullptr;
    Expr *e = this->primary();
    if (e == nullptr) return nullptr;
    for (;;) {
        this->ws();
        int c = this->peek();
        if (c == '[') {
            e = this->index_suffix(e);
            if (e == nullptr) return nullptr;
            continue;
        }
        if (c == '.') {
            size_t save = this->pos;
            this->pos++;
            if (this->pos < this->len) {
                int d = (unsigned char)this->s[this->pos];
                if (ep_is_ident_start(d) || d == '"' || d == '*') {
                    e = this->field_suffix(e);
                    if (e == nullptr) return nullptr;
                    continue;
                }
            }
            this->pos = save;
            break;
        }
        if (c == '?') {
            this->pos++;
            Expr *o = ex_new(E_OPTIONAL);
            o->a = e;
            e = o;
            continue;
        }
        break;
    }
    return e;
}

    Expr *unary(void) {
    if (this->s == nullptr) return nullptr;
    this->ws();
    if (this->peek() == '-') {
        this->pos++;
        Expr *u = ex_new(E_UNARY);
        u->name = doc_dup_str("-");
        u->a = this->unary();
        if (u->a == nullptr) return nullptr;
        return u;
    }
    if (this->take_word("not")) {
        return this->postfix();
    }
    return this->postfix();
}

    Expr *mul(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->unary();
    if (left == nullptr) return nullptr;
    for (;;) {
        this->ws();
        int c = this->peek();
        if (c == '/' && !(this->pos + 1 < this->len && this->s[this->pos + 1] == '/')) {
            this->pos++;
            Expr *r = this->unary();
            if (r == nullptr) return nullptr;
            Expr *b = ex_new(E_BINARY);
            b->name = doc_dup_str("/");
            b->a = left; b->b = r; left = b;
            continue;
        }
        if (c == '%') {
            this->pos++;
            Expr *r = this->unary();
            if (r == nullptr) return nullptr;
            Expr *b = ex_new(E_BINARY);
            b->name = doc_dup_str("%");
            b->a = left; b->b = r; left = b;
            continue;
        }
        if (c == '*') {
            if (this->pos + 1 < this->len && this->s[this->pos + 1] == '=') break;
            size_t save = this->pos;
            this->pos++;
            char opbuf[4];
            opbuf[0] = '*'; opbuf[1] = 0; opbuf[2] = 0; opbuf[3] = 0;
            if (this->pos < this->len) {
                char d = this->s[this->pos];
                if (d == '+' || d == 'd' || d == 'n' || d == '?') {
                    opbuf[1] = d;
                    this->pos++;
                }
            }
            (void)save;
            Expr *r = this->unary();
            if (r == nullptr) return nullptr;
            Expr *b = ex_new(E_BINARY);
            b->name = doc_dup(opbuf, strlen(opbuf));
            b->a = left; b->b = r; left = b;
            continue;
        }
        break;
    }
    return left;
}

    Expr *add(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->mul();
    if (left == nullptr) return nullptr;
    for (;;) {
        this->ws();
        int c = this->peek();
        if ((c == '+' || c == '-') && !(this->pos + 1 < this->len && this->s[this->pos + 1] == '=')) {
            this->pos++;
            Expr *r = this->mul();
            if (r == nullptr) return nullptr;
            Expr *b = ex_new(E_BINARY);
            b->name = doc_dup_str(c == '+' ? "+" : "-");
            b->a = left; b->b = r; left = b;
            continue;
        }
        break;
    }
    return left;
}

    Expr *cmp(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->add();
    if (left == nullptr) return nullptr;
    for (;;) {
        this->ws();
        const char *op = nullptr;
        if (this->str_startswith("==")) { op = "=="; this->pos += 2; }
        else if (this->str_startswith("!=")) { op = "!="; this->pos += 2; }
        else if (this->str_startswith("<=")) { op = "<="; this->pos += 2; }
        else if (this->str_startswith(">=")) { op = ">="; this->pos += 2; }
        else if (this->peek() == '<') { op = "<"; this->pos++; }
        else if (this->peek() == '>') { op = ">"; this->pos++; }
        if (op == nullptr) break;
        Expr *r = this->add();
        if (r == nullptr) return nullptr;
        Expr *b = ex_new(E_BINARY);
        b->name = doc_dup_str(op);
        b->a = left; b->b = r; left = b;
    }
    return left;
}

    Expr *and_expr(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->cmp();
    if (left == nullptr) return nullptr;
    for (;;) {
        if (!this->take_word("and")) break;
        Expr *r = this->cmp();
        if (r == nullptr) return nullptr;
        Expr *b = ex_new(E_BINARY);
        b->name = doc_dup_str("and");
        b->a = left; b->b = r; left = b;
    }
    return left;
}

    Expr *or_expr(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->and_expr();
    if (left == nullptr) return nullptr;
    for (;;) {
        if (!this->take_word("or")) break;
        Expr *r = this->and_expr();
        if (r == nullptr) return nullptr;
        Expr *b = ex_new(E_BINARY);
        b->name = doc_dup_str("or");
        b->a = left; b->b = r; left = b;
    }
    return left;
}

    Expr *alt(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->or_expr();
    if (left == nullptr) return nullptr;
    for (;;) {
        this->ws();
        if (!this->str_startswith("//")) break;
        this->pos += 2;
        Expr *r = this->or_expr();
        if (r == nullptr) return nullptr;
        Expr *b = ex_new(E_BINARY);
        b->name = doc_dup_str("//");
        b->a = left; b->b = r; left = b;
    }
    return left;
}

    Expr *assign(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->alt();
    if (left == nullptr) return nullptr;
    this->ws();
    const char *op = nullptr;
    if (this->str_startswith("|=")) { op = "|="; this->pos += 2; }
    else if (this->str_startswith("+=")) { op = "+="; this->pos += 2; }
    else if (this->str_startswith("-=")) { op = "-="; this->pos += 2; }
    else if (this->str_startswith("*=")) { op = "*="; this->pos += 2; }
    else if (this->str_startswith("==")) { op = nullptr; }
    else if (this->peek() == '=') { op = "="; this->pos++; }
    if (op == nullptr) return left;
    Expr *rhs = this->assign();
    if (rhs == nullptr) return nullptr;
    Expr *a = ex_new(E_ASSIGN);
    a->name = doc_dup_str(op);
    a->a = left;
    a->b = rhs;
    return a;
}

    Expr *comma(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->assign();
    if (left == nullptr) return nullptr;
    for (;;) {
        this->ws();
        if (this->peek() != ',') break;
        this->pos++;
        Expr *r = this->assign();
        if (r == nullptr) return nullptr;
        Expr *b = ex_new(E_COMMA);
        b->a = left; b->b = r; left = b;
    }
    return left;
}

/* pipe level, no top-level comma (for object values and call arguments) */
    Expr *pipe_nc(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->assign();
    if (left == nullptr) return nullptr;
    for (;;) {
        this->ws();
        if (this->peek() != '|' || this->str_startswith("|=")) break;
        this->pos++;
        Expr *r = this->assign();
        if (r == nullptr) return nullptr;
        Expr *b = ex_new(E_PIPE);
        b->a = left; b->b = r; left = b;
    }
    return left;
}

    Expr *pipe(void) {
    if (this->s == nullptr) return nullptr;
    Expr *left = this->comma();
    if (left == nullptr) return nullptr;
    this->ws();
    if (this->take_word("as")) {
        this->ws();
        char *vname = nullptr;
        if (this->peek() == '$') {
            this->pos++;
            size_t st = this->pos;
            while (this->pos < this->len && ep_is_ident_char((unsigned char)this->s[this->pos])) this->pos++;
            vname = doc_dup(this->s + st, this->pos - st);
        } else {
            this->err("expected $name after 'as'");
            return nullptr;
        }
        if (!this->take_word("ref")) { /* optional ref */ }
        this->ws();
        if (this->peek() != '$' && this->pos >= 0) {
            /* handled above */
        }
        this->ws();
        if (this->peek() != '|') { this->err("expected '|' after as $%s", vname); return nullptr; }
        this->pos++;
        Expr *body = this->pipe();
        if (body == nullptr) return nullptr;
        Expr *b = ex_new(E_VAR_BIND);
        b->a = left;
        b->name = vname;
        b->b = body;
        return b;
    }
    for (;;) {
        this->ws();
        if (this->peek() != '|' || this->str_startswith("|=")) break;
        this->pos++;
        Expr *r = this->comma();
        if (r == nullptr) return nullptr;
        Expr *b = ex_new(E_PIPE);
        b->a = left; b->b = r; left = b;
    }
    return left;
}
};

static CPLUS_NULLABLE Expr *expr_parse(const char *s, size_t len) {
    ExprParser p = ExprParser(s, len);
    Expr *e = p.pipe();
    if (e == nullptr) return nullptr;
    p.ws();
    if (p.pos != p.len) {
        set_err("unexpected '%c' in expression", p.s[p.pos]);
        return nullptr;
    }
    return e;
}

/* Expression language: evaluation                                     */
/* ------------------------------------------------------------------ */

typedef struct PathSeg {
    int is_index;
    long long idx;
    char *key;
    struct PathSeg * CPLUS_NULLABLE prev;
} PathSeg;

typedef struct {
    Node *v;
    PathSeg * CPLUS_NULLABLE path;
} RVal;

class Res {
    RVal * CPLUS_NULLABLE items;
    int count;
    int cap;

    Res() {
        this->items = (RVal *)0;
        this->count = 0;
        this->cap = 0;
    }

    void add(Node *v, PathSeg * CPLUS_NULLABLE p) {
        if (this->count == this->cap) {
            int ncap = this->cap == 0 ? 4 : this->cap * 2;
            RVal *ni = (RVal *)doc_alloc((size_t)ncap * sizeof(RVal));
            for (int i = 0; i < this->count; i++) ni[i] = this->items[i];
            this->items = ni;
            this->cap = ncap;
        }
        this->items[this->count].v = v;
        this->items[this->count].path = p;
        this->count++;
    }

    void extend(Res *src) {
        for (int i = 0; i < src->count; i++) this->add(src->items[i].v, src->items[i].path);
    }

    Node *to_array(void) {
        Node *arr = node_new(N_ARR);
        for (int i = 0; i < this->count; i++) node_add(arr, this->items[i].v);
        return arr;
    }
};

typedef struct VarBind {
    char *name;
    Node *val;
    struct VarBind * CPLUS_NULLABLE next;
} VarBind;

class Env {
    Node *root;
    int doc_index;
    int file_index;
    VarBind * CPLUS_NULLABLE vars;
    int quiet;
    int depth;

    Env() {
        this->root = (Node *)0;
        this->doc_index = 0;
        this->file_index = 0;
        this->vars = (VarBind *)0;
        this->quiet = 0;
        this->depth = 0;
    }

    void set_var(const char *name, Node *v) {
        VarBind *vb = (VarBind *)doc_alloc(sizeof(VarBind));
        vb->name = doc_dup_str(name);
        vb->val = v;
        vb->next = this->vars;
        this->vars = vb;
    }

    CPLUS_NULLABLE Node *get_var(const char *name) {
        for (VarBind *vb = this->vars; vb != (VarBind *)0; vb = vb->next) {
            if (strcmp(vb->name, name) == 0) return vb->val;
        }
        return (Node *)0;
    }
};

static RVal rval(Node *v, PathSeg * CPLUS_NULLABLE p) {
    RVal r;
    r.v = v;
    r.path = p;
    return r;
}

static PathSeg *path_push_key(PathSeg * CPLUS_NULLABLE prev, const char *key) {
    PathSeg *s = (PathSeg *)doc_alloc(sizeof(PathSeg));
    memset(s, 0, sizeof(PathSeg));
    s->is_index = 0;
    s->key = doc_dup_str(key);
    s->prev = prev;
    return s;
}

static PathSeg *path_push_idx(PathSeg * CPLUS_NULLABLE prev, long long idx) {
    PathSeg *s = (PathSeg *)doc_alloc(sizeof(PathSeg));
    memset(s, 0, sizeof(PathSeg));
    s->is_index = 1;
    s->idx = idx;
    s->prev = prev;
    return s;
}

static const char *node_type_name(Node *n) {
    n = node_deref(n);
    if (n == (Node *)0) return "null";
    switch (n->type) {
    case N_NULL: return "null";
    case N_BOOL: return "boolean";
    case N_INT:
    case N_FLOAT: return "number";
    case N_STR: return "string";
    case N_ARR: return "array";
    case N_OBJ: return "object";
    default: return "null";
    }
}

static int glob_match(const char *pat, const char *s) {
    while (*pat != 0) {
        if (*pat == '*') {
            while (*pat == '*') pat++;
            if (*pat == 0) return 1;
            for (const char *q = s; ; q++) {
                if (glob_match(pat, q)) return 1;
                if (*q == 0) return 0;
            }
        }
        if (*s == 0 || *pat != *s) return 0;
        pat++;
        s++;
    }
    return *s == 0;
}

static int node_deep_eq(Node *a, Node *b) {
    a = node_deref(a);
    b = node_deref(b);
    if (a == (Node *)0) a = node_null();
    if (b == (Node *)0) b = node_null();
    if (a == b) return 1;
    if ((a->type == N_INT || a->type == N_FLOAT) && (b->type == N_INT || b->type == N_FLOAT)) {
        double da = a->type == N_INT ? (double)a->ival : a->fval;
        double db = b->type == N_INT ? (double)b->ival : b->fval;
        return da == db;
    }
    if (a->type != b->type) return 0;
    switch (a->type) {
    case N_NULL: return 1;
    case N_BOOL: return a->bval == b->bval;
    case N_STR: return strcmp(a->sval == (char *)0 ? "" : a->sval, b->sval == (char *)0 ? "" : b->sval) == 0;
    case N_ARR:
        if (a->count != b->count) return 0;
        for (int i = 0; i < a->count; i++) if (!node_deep_eq(a->items[i], b->items[i])) return 0;
        return 1;
    case N_OBJ:
        if (a->count != b->count) return 0;
        for (int i = 0; i < a->count; i++) {
            Node *bv = node_get(b, a->items[i]->key == (char *)0 ? "" : a->items[i]->key);
            if (bv == (Node *)0) return 0;
            if (!node_deep_eq(a->items[i], bv)) return 0;
        }
        return 1;
    default: return 0;
    }
}

static int node_cmp(Node *a, Node *b) {
    a = node_deref(a);
    b = node_deref(b);
    if (a == (Node *)0) a = node_null();
    if (b == (Node *)0) b = node_null();
    if ((a->type == N_INT || a->type == N_FLOAT) && (b->type == N_INT || b->type == N_FLOAT)) {
        double da = a->type == N_INT ? (double)a->ival : a->fval;
        double db = b->type == N_INT ? (double)b->ival : b->fval;
        return da < db ? -1 : (da > db ? 1 : 0);
    }
    if (a->type == N_STR && b->type == N_STR) {
        int c = strcmp(a->sval == (char *)0 ? "" : a->sval, b->sval == (char *)0 ? "" : b->sval);
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }
    if (a->type == N_BOOL && b->type == N_BOOL) return a->bval - b->bval;
    if (a->type == N_NULL && b->type == N_NULL) return 0;
    if (a->type == N_NULL) return -1;
    if (b->type == N_NULL) return 1;
    return (int)a->type - (int)b->type;
}

static int node_is_number(Node *n) {
    n = node_deref(n);
    return n != (Node *)0 && (n->type == N_INT || n->type == N_FLOAT);
}

static double node_num(Node *n) {
    n = node_deref(n);
    if (n == (Node *)0) return 0.0;
    if (n->type == N_INT) return (double)n->ival;
    if (n->type == N_FLOAT) return n->fval;
    if (n->type == N_STR) return strtod(n->sval == (char *)0 ? "" : n->sval, (char **)0);
    if (n->type == N_BOOL) return n->bval ? 1.0 : 0.0;
    return 0.0;
}

static void node_to_text(Buf *b, Node *n) {
    n = node_deref(n);
    if (n == (Node *)0 || n->type == N_NULL) return;
    if (n->type == N_STR) { b->append(n->sval == (char *)0 ? "" : n->sval); return; }
    if (n->type == N_BOOL) { b->append(n->bval ? "true" : "false"); return; }
    if (n->type == N_INT) { b->printf("%lld", n->ival); return; }
    if (n->type == N_FLOAT) {
        char tmp[64];
        if (n->fval == (double)(long long)n->fval && n->fval < 1e15 && n->fval > -1e15) snprintf(tmp, sizeof(tmp), "%.1f", n->fval);
        else snprintf(tmp, sizeof(tmp), "%.17g", n->fval);
        b->append(tmp);
        return;
    }
    if (n->type == N_ARR) {
        b->append_ch('[');
        for (int i = 0; i < n->count; i++) { if (i > 0) b->append(","); node_to_text(b, n->items[i]); }
        b->append_ch(']');
        return;
    }
    if (n->type == N_OBJ) {
        b->append_ch('{');
        for (int i = 0; i < n->count; i++) {
            if (i > 0) b->append(",");
            json_quote(b, n->items[i]->key == (char *)0 ? "" : n->items[i]->key);
            b->append_ch(':');
            node_to_text(b, n->items[i]);
        }
        b->append_ch('}');
        return;
    }
}

static Node *node_make_num(double d) {
    if (d == (double)(long long)d && d < 9e15 && d > -9e15) return node_int((long long)d);
    return node_float(d);
}

/* Merge `over` into a copy of `base`. mode: 0 replace, '+' concat arrays, 'd' merge by index,
 * 'n' only add what isn't there, '?' only change what is there. */
static Node *node_merge(Node *base, Node *over, int mode) {
    base = node_deref(base);
    over = node_deref(over);
    Node *res = node_clone(base);
    if (res->type != N_OBJ || over == (Node *)0 || over->type != N_OBJ) return node_clone(over);
    for (int i = 0; i < over->count; i++) {
        Node *ov = over->items[i];
        const char *key = ov->key == (char *)0 ? "" : ov->key;
        Node *cur = node_get(res, key);
        if (mode == 'n' && cur != (Node *)0) continue;
        if (mode == '?' && cur == (Node *)0) continue;
        if (cur != (Node *)0 && (cur->type == N_OBJ || cur->type == N_ARR) &&
            (node_deref(ov)->type == N_OBJ || node_deref(ov)->type == N_ARR)) {
            if (cur->type == N_OBJ && node_deref(ov)->type == N_OBJ) {
                Node *m = node_merge(cur, ov, mode);
                Node *m2 = m;
                int idx = -1;
                for (int k = 0; k < res->count; k++) if (res->items[k] == cur) idx = k;
                if (idx >= 0) { m2->key = cur->key; res->items[idx] = m2; }
                continue;
            }
            if (cur->type == N_ARR && node_deref(ov)->type == N_ARR) {
                if (mode == '+') {
                    Node *m = node_clone(cur);
                    for (int k = 0; k < node_deref(ov)->count; k++) node_add(m, node_clone(node_deref(ov)->items[k]));
                    m->key = cur->key;
                    int idx = -1;
                    for (int k = 0; k < res->count; k++) if (res->items[k] == cur) idx = k;
                    if (idx >= 0) res->items[idx] = m;
                    continue;
                }
                if (mode == 'd') {
                    Node *m = node_clone(cur);
                    Node *o = node_deref(ov);
                    for (int k = 0; k < o->count; k++) {
                        if (k >= m->count) node_add(m, node_clone(o->items[k]));
                        else m->items[k] = node_merge(m->items[k], o->items[k], mode);
                    }
                    m->key = cur->key;
                    int idx = -1;
                    for (int k = 0; k < res->count; k++) if (res->items[k] == cur) idx = k;
                    if (idx >= 0) res->items[idx] = m;
                    continue;
                }
            }
        }
        Node *cp = node_clone(ov);
        cp->key = doc_dup_str(key);
        if (cur != (Node *)0) {
            for (int k = 0; k < res->count; k++) if (res->items[k] == cur) { res->items[k] = cp; break; }
        } else {
            node_add(res, cp);
        }
    }
    return res;
}

static CPLUS_NULLABLE Node *node_binop(const char *op, Node *a, Node *b, Env *env);

static CPLUS_NULLABLE Node *path_child(Node *root, PathSeg * CPLUS_NULLABLE leaf, int drop_last) {
    PathSeg *segs[128];
    int n = 0;
    for (PathSeg *s = leaf; s != (PathSeg *)0 && n < 128; s = s->prev) segs[n++] = s;
    if (drop_last) n--;
    Node *cur = root;
    for (int k = n - 1; k >= 0; k--) {
        cur = node_deref(cur);
        if (cur == (Node *)0) return (Node *)0;
        PathSeg *s = segs[k];
        if (s->is_index) {
            if (cur->type != N_ARR) return (Node *)0;
            long long ix = s->idx < 0 ? (long long)cur->count + s->idx : s->idx;
            if (ix < 0 || ix >= cur->count) return (Node *)0;
            cur = cur->items[ix];
        } else {
            if (cur->type != N_OBJ) return (Node *)0;
            cur = node_get(cur, s->key);
            if (cur == (Node *)0) return (Node *)0;
        }
    }
    return cur;
}

static void replace_member(Node *obj, const char *key, Node *val) {
    for (int i = 0; i < obj->count; i++) {
        if (obj->items[i]->key != (char *)0 && strcmp(obj->items[i]->key, key) == 0) {
            val->key = obj->items[i]->key;
            obj->items[i] = val;
            return;
        }
    }
    node_set(obj, key, val);
}

static void set_at_rootptr(Node **rootp, PathSeg * CPLUS_NULLABLE leaf, Node *val) {
    PathSeg *segs[128];
    int n = 0;
    for (PathSeg *s = leaf; s != (PathSeg *)0 && n < 128; s = s->prev) segs[n++] = s;
    if (n == 0) { *rootp = val; return; }
    Node *cur = *rootp;
    if (cur == (Node *)0 || (cur->type != N_OBJ && cur->type != N_ARR)) {
        cur = segs[n - 1]->is_index ? node_new(N_ARR) : node_new(N_OBJ);
        *rootp = cur;
    }
    for (int k = n - 1; k >= 0; k--) {
        PathSeg *s = segs[k];
        int last = k == 0;
        if (s->is_index) {
            if (cur->type != N_ARR) return;
            long long ix = s->idx;
            if (ix < 0) ix = (long long)cur->count + ix;
            if (ix < 0) ix = 0;
            while (cur->count <= ix) node_add(cur, node_null());
            if (last) { cur->items[ix] = val; return; }
            cur = cur->items[ix];
            continue;
        }
        if (cur->type != N_OBJ) return;
        if (last) {
            Node *child = node_get(cur, s->key);
            if (child == (Node *)0) node_set(cur, s->key, val);
            else replace_member(cur, s->key, val);
            return;
        }
        Node *child = node_get(cur, s->key);
        if (child == (Node *)0 || (node_deref(child)->type != N_OBJ && node_deref(child)->type != N_ARR)) {
            Node *newc = segs[k - 1]->is_index ? node_new(N_ARR) : node_new(N_OBJ);
            if (child == (Node *)0) node_set(cur, s->key, newc);
            else replace_member(cur, s->key, newc);
            child = newc;
        }
        cur = node_deref(child);
    }
}

static void set_at_path(Env *env, PathSeg * CPLUS_NULLABLE leaf, Node *val) {
    set_at_rootptr(&env->root, leaf, val);
}

static void del_at_rootptr(Node **rootp, PathSeg * CPLUS_NULLABLE leaf) {
    if (leaf == (PathSeg *)0) { *rootp = node_null(); return; }
    Node *parent = leaf->prev == (PathSeg *)0 ? *rootp : path_child(*rootp, leaf->prev, 0);
    parent = node_deref(parent);
    if (parent == (Node *)0) return;
    if (leaf->is_index) {
        if (parent->type != N_ARR) return;
        long long ix = leaf->idx < 0 ? (long long)parent->count + leaf->idx : leaf->idx;
        if (ix < 0 || ix >= parent->count) return;
        for (int i = (int)ix; i + 1 < parent->count; i++) parent->items[i] = parent->items[i + 1];
        parent->count--;
    } else {
        if (parent->type != N_OBJ) return;
        for (int i = 0; i < parent->count; i++) {
            if (parent->items[i]->key != (char *)0 && strcmp(parent->items[i]->key, leaf->key) == 0) {
                for (int k = i; k + 1 < parent->count; k++) parent->items[k] = parent->items[k + 1];
                parent->count--;
                return;
            }
        }
    }
}

static void del_at_path(Env *env, PathSeg * CPLUS_NULLABLE leaf) {
    del_at_rootptr(&env->root, leaf);
}

static Res ev(Expr *e, Env *env, RVal in);

/* Find all values at a path from result objects. */
static Node *build_path_array(PathSeg * CPLUS_NULLABLE leaf) {
    PathSeg *segs[128];
    int n = 0;
    for (PathSeg *s = leaf; s != (PathSeg *)0 && n < 128; s = s->prev) segs[n++] = s;
    Node *arr = node_new(N_ARR);
    for (int k = n - 1; k >= 0; k--) {
        if (segs[k]->is_index) node_add(arr, node_int(segs[k]->idx));
        else node_add(arr, node_str(segs[k]->key));
    }
    return arr;
}

static PathSeg *path_from_array(Node *arr, PathSeg * CPLUS_NULLABLE base) {
    PathSeg *cur = base;
    arr = node_deref(arr);
    if (arr == (Node *)0 || arr->type != N_ARR) return cur;
    for (int i = 0; i < arr->count; i++) {
        Node *it = node_deref(arr->items[i]);
        if (it == (Node *)0) continue;
        if (it->type == N_INT) cur = path_push_idx(cur, it->ival);
        else if (it->type == N_STR) cur = path_push_key(cur, it->sval == (char *)0 ? "" : it->sval);
        else if (it->type == N_FLOAT) cur = path_push_idx(cur, (long long)it->fval);
    }
    return cur;
}

static void recurse_collect(Node *v, PathSeg * CPLUS_NULLABLE p, Res *out, int depth) {
    if (depth > 128) return;
    out->add(v, p);
    Node *d = node_deref(v);
    if (d == (Node *)0) return;
    if (d->type == N_OBJ) {
        for (int i = 0; i < d->count; i++)
            recurse_collect(d->items[i], path_push_key(p, d->items[i]->key == (char *)0 ? "" : d->items[i]->key), out, depth + 1);
    } else if (d->type == N_ARR) {
        for (int i = 0; i < d->count; i++)
            recurse_collect(d->items[i], path_push_idx(p, i), out, depth + 1);
    }
}

/* Flatten an array result list into one array node. */
static CPLUS_NULLABLE Node *ev_arg(Expr *arg, Env *env, RVal in, int *ok) {
    Res r = ev(arg, env, in);
    RVal *rv_items = r.items;
    if (r.count == 0 || rv_items == nullptr) { *ok = 0; return node_null(); }
    *ok = 1;
    Node *first_val = rv_items[0].v;
    return first_val;
}

static CPLUS_NULLABLE char *ev_arg_str(Expr *arg, Env *env, RVal in, int *ok) {
    Node *v = ev_arg(arg, env, in, ok);
    if (!*ok) return nullptr;
    v = node_deref(v);
    if (v == (Node *)0 || v->type != N_STR) {
        if (v != (Node *)0 && (v->type == N_INT || v->type == N_FLOAT || v->type == N_BOOL)) {
            Buf b = Buf();
            node_to_text(&b, v);
            return doc_dup_str(b.cstr());
        }
        *ok = 0;
        return nullptr;
    }
    return v->sval == (char *)0 ? doc_dup_str("") : v->sval;
}

static int ev_call_builtin(Expr *e, Env *env, RVal in, Res *out, const char *name);

static Res ev_assign(Expr *e, Env *env, RVal in) {
    Res out = Res();
    Node *base = in.path == (PathSeg *)0 ? in.v : env->root;
    if (base == (Node *)0) base = node_null();
    Res targets = ev(e->a, env, rval(base, nullptr));
    const char *op = e->name;
    if (strcmp(op, "=") == 0) {
        Res rhs = ev(e->b, env, rval(base, nullptr));
        for (int i = 0; i < rhs.count; i++) {
            for (int k = 0; k < targets.count; k++) {
                if (targets.items[k].path == (PathSeg *)0) continue;
                set_at_rootptr(&base, targets.items[k].path, node_clone(rhs.items[i].v));
            }
        }
    } else {
        for (int k = 0; k < targets.count; k++) {
            if (targets.items[k].path == (PathSeg *)0) continue;
            Node *old = node_deref(targets.items[k].v);
            Res rr = ev(e->b, env, targets.items[k]);
            if (rr.count == 0) continue;
            Node *newv = rr.items[0].v;
            if (strcmp(op, "|=") == 0) {
                set_at_rootptr(&base, targets.items[k].path, node_clone(newv));
            } else {
                Node *combined = node_binop(op[0] == '+' ? "+" : (op[0] == '-' ? "-" : "*"), old, newv, env);
                if (combined != (Node *)0) set_at_rootptr(&base, targets.items[k].path, combined);
            }
        }
    }
    if (in.path == (PathSeg *)0) env->root = base;
    out.add(base, (PathSeg *)0);
    return out;
}

static Res ev(Expr *e, Env *env, RVal in) {
    Res out = Res();
    if (e == (Expr *)0) return out;
    if (env->depth > 200) { set_err("expression nested too deep"); return out; }
    switch (e->kind) {
    case E_IDENT:
        out.add(in.v, in.path);
        return out;
    case E_FIELD: {
        Res base = ev(e->a, env, in);
        for (int i = 0; i < base.count; i++) {
            Node *v = node_deref(base.items[i].v);
            if (v != (Node *)0 && v->type == N_OBJ) {
                if (strchr(e->name, '*') != (char *)0) {
                    for (int k = 0; k < v->count; k++) {
                        const char *key = v->items[k]->key == (char *)0 ? "" : v->items[k]->key;
                        if (glob_match(e->name, key))
                            out.add(v->items[k], path_push_key(base.items[i].path, key));
                    }
                } else {
                    Node *m = node_get(v, e->name);
                    if (m != (Node *)0) out.add(m, path_push_key(base.items[i].path, e->name));
                    else out.add(node_null(), path_push_key(base.items[i].path, e->name));
                }
            } else if (v != (Node *)0 && v->type == N_ARR) {
                if (e->opt || env->quiet > 0) continue;
                char msg[256];
                snprintf(msg, sizeof(msg), "cannot index array with \"%s\"", e->name);
                set_err("%s", msg);
                return Res();
            } else {
                out.add(node_null(), path_push_key(base.items[i].path, e->name));
            }
        }
        return out;
    }
    case E_INDEX: {
        Res base = ev(e->a, env, in);
        Res ix = ev(e->b, env, in);
        for (int i = 0; i < base.count; i++) {
            Node *v = node_deref(base.items[i].v);
            for (int k = 0; k < ix.count; k++) {
                Node *iv = node_deref(ix.items[k].v);
                if (iv != (Node *)0 && iv->type == N_STR && v != (Node *)0 && v->type == N_OBJ) {
                    Node *m = node_get(v, iv->sval);
                    out.add(m != (Node *)0 ? m : node_null(), path_push_key(base.items[i].path, iv->sval));
                } else if (iv != (Node *)0 && (iv->type == N_INT || iv->type == N_FLOAT) && v != (Node *)0 && v->type == N_ARR) {
                    long long idx = iv->type == N_INT ? iv->ival : (long long)iv->fval;
                    if (idx < 0) idx = (long long)v->count + idx;
                    if (idx >= 0 && idx < v->count) out.add(v->items[idx], path_push_idx(base.items[i].path, idx));
                    else out.add(node_null(), path_push_idx(base.items[i].path, idx));
                } else if (iv != (Node *)0 && (iv->type == N_INT || iv->type == N_FLOAT)) {
                    long long idx = iv->type == N_INT ? iv->ival : (long long)iv->fval;
                    if (idx < 0) idx = (long long)v->count + idx;
                    out.add(node_null(), path_push_idx(base.items[i].path, idx));
                } else if (iv != (Node *)0 && iv->type == N_STR) {
                    out.add(node_null(), path_push_key(base.items[i].path, iv->sval));
                } else if (!e->opt && env->quiet == 0) {
                    set_err("cannot index %s", node_type_name(v));
                    return Res();
                }
            }
        }
        return out;
    }
    case E_SLICE: {
        Res base = ev(e->a, env, in);
        int ok1 = 1, ok2 = 1;
        CPLUS_NULLABLE Node *from_v = e->b == (Expr *)0 ? (Node *)0 : ev_arg(e->b, env, in, &ok1);
        CPLUS_NULLABLE Node *to_v = e->c == (Expr *)0 ? (Node *)0 : ev_arg(e->c, env, in, &ok2);
        for (int i = 0; i < base.count; i++) {
            Node *v = node_deref(base.items[i].v);
            if (v == (Node *)0) continue;
            if (v->type == N_ARR) {
                long long cnt = v->count;
                long long a = (from_v == (Node *)0) ? 0 : (long long)node_num(from_v);
                long long b = (to_v == (Node *)0) ? cnt : (long long)node_num(to_v);
                if (a < 0) a += cnt;
                if (b < 0) b += cnt;
                if (a < 0) a = 0;
                if (b > cnt) b = cnt;
                Node *arr = node_new(N_ARR);
                for (long long k = a; k < b; k++) node_add(arr, v->items[k]);
                out.add(arr, (PathSeg *)0);
            } else if (v->type == N_STR) {
                const char *s = v->sval == (char *)0 ? "" : v->sval;
                long long cnt = (long long)strlen(s);
                long long a = (from_v == (Node *)0) ? 0 : (long long)node_num(from_v);
                long long b = (to_v == (Node *)0) ? cnt : (long long)node_num(to_v);
                if (a < 0) a += cnt;
                if (b < 0) b += cnt;
                if (a < 0) a = 0;
                if (b > cnt) b = cnt;
                if (b < a) b = a;
                out.add(node_strn(s + a, (size_t)(b - a)), (PathSeg *)0);
            }
        }
        return out;
    }
    case E_ITER: {
        Res base = ev(e->a, env, in);
        for (int i = 0; i < base.count; i++) {
            Node *v = node_deref(base.items[i].v);
            if (v == (Node *)0 || v->type == N_NULL) continue;
            if (v->type == N_ARR) {
                for (int k = 0; k < v->count; k++)
                    out.add(v->items[k], path_push_idx(base.items[i].path, k));
            } else if (v->type == N_OBJ) {
                for (int k = 0; k < v->count; k++)
                    out.add(v->items[k], path_push_key(base.items[i].path, v->items[k]->key == (char *)0 ? "" : v->items[k]->key));
            } else {
                if (e->opt || env->quiet > 0) continue;
                set_err("cannot iterate over %s", node_type_name(v));
                return Res();
            }
        }
        return out;
    }
    case E_RECURSE:
        recurse_collect(in.v, in.path, &out, 0);
        return out;
    case E_LITERAL:
        out.add(e->lit, (PathSeg *)0);
        return out;
    case E_STR_INTERP: {
        Buf b = Buf();
        for (int i = 0; i < e->argc; i++) {
            Expr *part = e->args[i];
            if (part->kind == E_LITERAL) {
                node_to_text(&b, part->lit);
            } else {
                Res r = ev(part, env, in);
                if (r.count > 0) node_to_text(&b, r.items[0].v);
            }
        }
        out.add(node_strn(b.cstr(), b.size()), (PathSeg *)0);
        return out;
    }
    case E_PIPE: {
        Res left = ev(e->a, env, in);
        for (int i = 0; i < left.count; i++) {
            Res right = ev(e->b, env, left.items[i]);
            out.extend(&right);
        }
        return out;
    }
    case E_COMMA: {
        Res left = ev(e->a, env, in);
        Res right = ev(e->b, env, in);
        out.extend(&left);
        out.extend(&right);
        return out;
    }
    case E_ARRAY: {
        Node *arr = node_new(N_ARR);
        if (e->a != (Expr *)0) {
            Res r = ev(e->a, env, in);
            for (int i = 0; i < r.count; i++) node_add(arr, node_plain_clone(r.items[i].v));
        }
        out.add(arr, (PathSeg *)0);
        return out;
    }
    case E_OBJECT: {
        Node *obj = node_new(N_OBJ);
        int ok = 1;
        for (int i = 0; i < e->nentries; i++) {
            Buf kb = Buf();
            if (e->static_keys != (char **)0 && e->static_keys[i] != (char *)0) {
                kb.append(e->static_keys[i]);
            } else {
                Res kr = ev(e->keys[i], env, in);
                if (kr.count > 0) node_to_text(&kb, kr.items[0].v);
            }
            Res vr = ev(e->args[i], env, in);
            Node *val = vr.count > 0 ? node_plain_clone(vr.items[0].v) : node_null();
            node_set(obj, kb.cstr(), val);
            (void)ok;
        }
        out.add(obj, (PathSeg *)0);
        return out;
    }
    case E_CALL:
        if (ev_call_builtin(e, env, in, &out, e->name)) return out;
        if (env->quiet == 0) set_err("unknown function '%s'", e->name);
        return Res();
    case E_BINARY: {
        const char *op = e->name;
        if (strcmp(op, "and") == 0 || strcmp(op, "or") == 0) {
            Res left = ev(e->a, env, in);
            for (int i = 0; i < left.count; i++) {
                int lv = node_truthy(left.items[i].v);
                if (strcmp(op, "and") == 0 && !lv) { out.add(node_bool(0), (PathSeg *)0); continue; }
                if (strcmp(op, "or") == 0 && lv) { out.add(node_bool(1), (PathSeg *)0); continue; }
                Res right = ev(e->b, env, in);
                for (int k = 0; k < right.count; k++) out.add(node_bool(node_truthy(right.items[k].v)), (PathSeg *)0);
            }
            return out;
        }
        if (strcmp(op, "//") == 0) {
            Res left = ev(e->a, env, in);
            int any = 0;
            for (int i = 0; i < left.count; i++) {
                if (node_truthy(left.items[i].v)) { out.add(left.items[i].v, left.items[i].path); any = 1; }
            }
            if (!any) {
                Res right = ev(e->b, env, in);
                out.extend(&right);
            }
            return out;
        }
        Res left = ev(e->a, env, in);
        for (int i = 0; i < left.count; i++) {
            Res right = ev(e->b, env, in);
            for (int k = 0; k < right.count; k++) {
                Node *r = node_binop(op, left.items[i].v, right.items[k].v, env);
                if (r != (Node *)0) out.add(r, (PathSeg *)0);
            }
        }
        return out;
    }
    case E_UNARY: {
        Res a = ev(e->a, env, in);
        for (int i = 0; i < a.count; i++) {
            Node *v = node_deref(a.items[i].v);
            if (v != (Node *)0 && v->type == N_INT) out.add(node_int(-v->ival), (PathSeg *)0);
            else if (v != (Node *)0 && v->type == N_FLOAT) out.add(node_float(-v->fval), (PathSeg *)0);
            else out.add(node_null(), (PathSeg *)0);
        }
        return out;
    }
    case E_IF: {
        Res cond = ev(e->a, env, in);
        int yes = 0;
        for (int i = 0; i < cond.count; i++) if (node_truthy(cond.items[i].v)) yes = 1;
        if (yes) return ev(e->b, env, in);
        if (e->c != (Expr *)0) return ev(e->c, env, in);
        out.add(in.v, in.path);
        return out;
    }
    case E_ASSIGN:
        return ev_assign(e, env, in);
    case E_VAR_BIND: {
        Res vals = ev(e->a, env, in);
        for (int i = 0; i < vals.count; i++) {
            Env sub = *env;
            sub.depth = env->depth + 1;
            sub.set_var(e->name, vals.items[i].v);
            Res body = ev(e->b, &sub, in);
            out.extend(&body);
        }
        return out;
    }
    case E_VAR: {
        Node *v = env->get_var(e->name);
        if (v == (Node *)0) {
            if (env->quiet == 0) set_err("undefined variable $%s", e->name);
            return Res();
        }
        out.add(v, (PathSeg *)0);
        return out;
    }
    case E_OPTIONAL: {
        Env sub = *env;
        sub.quiet = env->quiet + 1;
        return ev(e->a, &sub, in);
    }
    }
    return out;
}

static CPLUS_NULLABLE Node *node_binop(const char *op, Node *a, Node *b, Env *env) {
    a = node_deref(a);
    b = node_deref(b);
    if (a == (Node *)0) a = node_null();
    if (b == (Node *)0) b = node_null();
    if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0) {
        int eq;
        if (b->type == N_STR && a->type == N_STR && strchr(b->sval == (char *)0 ? "" : b->sval, '*') != (char *)0)
            eq = glob_match(b->sval, a->sval == (char *)0 ? "" : a->sval);
        else eq = node_deep_eq(a, b);
        if (strcmp(op, "!=") == 0) eq = !eq;
        return node_bool(eq);
    }
    if (strcmp(op, "<") == 0) return node_bool(node_cmp(a, b) < 0);
    if (strcmp(op, "<=") == 0) return node_bool(node_cmp(a, b) <= 0);
    if (strcmp(op, ">") == 0) return node_bool(node_cmp(a, b) > 0);
    if (strcmp(op, ">=") == 0) return node_bool(node_cmp(a, b) >= 0);
    if (strcmp(op, "+") == 0) {
        if (a->type == N_NULL) return node_clone(b);
        if (b->type == N_NULL) return node_clone(a);
        if (node_is_number(a) && node_is_number(b)) return node_make_num(node_num(a) + node_num(b));
        if (a->type == N_STR && b->type == N_STR) {
            Buf s = Buf();
            s.append(a->sval == (char *)0 ? "" : a->sval);
            s.append(b->sval == (char *)0 ? "" : b->sval);
            return node_strn(s.cstr(), s.size());
        }
        if (a->type == N_ARR) {
            Node *arr = node_clone(a);
            if (b->type == N_ARR) for (int i = 0; i < b->count; i++) node_add(arr, node_clone(b->items[i]));
            else node_add(arr, node_clone(b));
            return arr;
        }
        if (a->type == N_OBJ && b->type == N_OBJ) {
            Node *o = node_clone(a);
            for (int i = 0; i < b->count; i++) {
                Node *cp = node_clone(b->items[i]);
                replace_member(o, b->items[i]->key == (char *)0 ? "" : b->items[i]->key, cp);
                (void)o;
            }
            return o;
        }
        if (a->type == N_STR && b->type != N_STR) {
            Buf s = Buf();
            s.append(a->sval == (char *)0 ? "" : a->sval);
            node_to_text(&s, b);
            return node_strn(s.cstr(), s.size());
        }
        return node_null();
    }
    if (strcmp(op, "-") == 0) {
        if (node_is_number(a) && node_is_number(b)) return node_make_num(node_num(a) - node_num(b));
        if (a->type == N_ARR) {
            Node *arr = node_new(N_ARR);
            for (int i = 0; i < a->count; i++) {
                int drop = 0;
                if (b->type == N_ARR) { for (int k = 0; k < b->count; k++) if (node_deep_eq(a->items[i], b->items[k])) drop = 1; }
                else if (node_deep_eq(a->items[i], b)) drop = 1;
                if (!drop) node_add(arr, node_clone(a->items[i]));
            }
            return arr;
        }
        return node_null();
    }
    if (op[0] == '*') {
        char flag = op[1];
        if (flag == 0 && node_is_number(a) && node_is_number(b)) return node_make_num(node_num(a) * node_num(b));
        if (flag == 0 && a->type == N_STR && node_is_number(b)) {
            int n = (int)node_num(b);
            Buf s = Buf();
            for (int i = 0; i < n; i++) s.append(a->sval == (char *)0 ? "" : a->sval);
            return node_strn(s.cstr(), s.size());
        }
        if (a->type == N_OBJ && b->type == N_OBJ) {
            int mode = 0;
            if (flag == '+') mode = '+';
            else if (flag == 'd') mode = 'd';
            else if (flag == 'n') mode = 'n';
            else if (flag == '?') mode = '?';
            return node_merge(a, b, mode);
        }
        if (flag == 0 && node_is_number(a) && node_is_number(b)) return node_make_num(node_num(a) * node_num(b));
        return node_clone(b);
    }
    if (strcmp(op, "/") == 0) {
        if (node_is_number(a) && node_is_number(b)) {
            double d = node_num(b);
            if (d == 0.0) { set_err("division by zero"); return (Node *)0; }
            return node_make_num(node_num(a) / d);
        }
        if (a->type == N_STR && b->type == N_STR) {
            const char *s = a->sval == (char *)0 ? "" : a->sval;
            const char *sep = b->sval == (char *)0 ? "" : b->sval;
            size_t sl = strlen(sep);
            Node *arr = node_new(N_ARR);
            if (sl == 0) { node_add(arr, node_str(s)); return arr; }
            const char *p = s;
            for (;;) {
                const char *q = strstr(p, sep);
                if (q == (const char *)0) { node_add(arr, node_str(p)); break; }
                node_add(arr, node_strn(p, (size_t)(q - p)));
                p = q + sl;
            }
            return arr;
        }
        return node_null();
    }
    if (strcmp(op, "%") == 0) {
        if (node_is_number(a) && node_is_number(b)) {
            long long bb = (long long)node_num(b);
            if (bb == 0) { set_err("division by zero"); return (Node *)0; }
            return node_int((long long)node_num(a) % bb);
        }
        return node_null();
    }
    return (Node *)0;
    (void)env;
}

/* yaml text for a node in a small compact form for interpolation errors etc. */
static char *node_json_text(Node *n) {
    Buf b = Buf();
    node_to_text(&b, n);
    return doc_dup(b.cstr(), b.size());
}

/* Forward decl for load. */
static CPLUS_NULLABLE char *read_all(const char *path, size_t *len_out);

static CPLUS_NULLABLE Node *eval_load_file(const char *path) {
    size_t len = 0;
    char *src = read_all(path, &len);
    if (src == (char *)0) return (Node *)0;
    const char *dot = strrchr(path, '.');
    CPLUS_NULLABLE Node *r = nullptr;
    if (dot != (const char *)0) {
        if (strcmp(dot, ".json") == 0 || strcmp(dot, ".jsonc") == 0) r = json_parse(src, len);
        else if (strcmp(dot, ".toml") == 0) r = toml_parse(src, len);
        else if (strcmp(dot, ".xml") == 0) r = xml_parse_root(src, len);
        else if (strcmp(dot, ".ini") == 0) r = ini_parse(src, len);
        else if (strcmp(dot, ".csv") == 0) r = csv_parse_delim(src, len, ',');
        else if (strcmp(dot, ".tsv") == 0) r = csv_parse_delim(src, len, '\t');
    }
    if (r == (Node *)0) r = yaml_parse(src, len);
    return r;
}

/* Sort helper: insertion sort of decorated items. */
typedef struct { Node *item; Node *key; } SortPair;

static int ev_call_builtin(Expr *e, Env *env, RVal in, Res *out, const char *name) {
    (void)env;
    /* 0-argument filters and constants */
    if (strcmp(name, "empty") == 0) return 1;
    if (strcmp(name, "not") == 0) { out->add(node_bool(!node_truthy(in.v)), (PathSeg *)0); return 1; }
    if (strcmp(name, "length") == 0) {
        Node *v = node_deref(in.v);
        long long n = 0;
        if (v != (Node *)0) {
            if (v->type == N_ARR || v->type == N_OBJ) n = v->count;
            else if (v->type == N_STR) n = (long long)strlen(v->sval == (char *)0 ? "" : v->sval);
            else if (v->type == N_NULL) n = 0;
            else n = (long long)node_num(v);
            if (n < 0) n = -n;
        }
        out->add(node_int(n), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "keys") == 0 || strcmp(name, "keys_unsorted") == 0) {
        Node *v = node_deref(in.v);
        Node *arr = node_new(N_ARR);
        if (v != (Node *)0 && v->type == N_OBJ) {
            for (int i = 0; i < v->count; i++) node_add(arr, node_str(v->items[i]->key == (char *)0 ? "" : v->items[i]->key));
            if (strcmp(name, "keys") == 0) {
                for (int i = 1; i < arr->count; i++) {
                    Node *x = arr->items[i];
                    int j = i - 1;
                    while (j >= 0 && strcmp(arr->items[j]->sval, x->sval) > 0) { arr->items[j + 1] = arr->items[j]; j--; }
                    arr->items[j + 1] = x;
                }
            }
        } else if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) node_add(arr, node_int(i));
        }
        out->add(arr, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "type") == 0) { out->add(node_str(node_type_name(in.v)), (PathSeg *)0); return 1; }
    if (strcmp(name, "kind") == 0) {
        Node *v = node_deref(in.v);
        const char *k = "scalar";
        if (v != (Node *)0 && v->type == N_OBJ) k = "map";
        else if (v != (Node *)0 && v->type == N_ARR) k = "seq";
        out->add(node_str(k), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "tag") == 0) {
        Node *v = node_deref(in.v);
        const char *t = "!!null";
        if (v != (Node *)0) {
            if (v->type == N_STR) t = "!!str";
            else if (v->type == N_INT) t = "!!int";
            else if (v->type == N_FLOAT) t = "!!float";
            else if (v->type == N_BOOL) t = "!!bool";
            else if (v->type == N_OBJ) t = "!!map";
            else if (v->type == N_ARR) t = "!!seq";
        }
        out->add(node_str(t), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "line_comment") == 0) {
        Node *src = in.v;
        if (src != (Node *)0 && src->line_comment != (char *)0) {
            const char *s = src->line_comment;
            if (s[0] == '#') {
                s++;
                if (s[0] == ' ') s++;
            }
            out->add(node_str(s), (PathSeg *)0);
        } else out->add(node_null(), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "head_comment") == 0) {
        Node *src = in.v;
        if (src != (Node *)0 && src->head_comment != (char *)0) out->add(node_str(src->head_comment), (PathSeg *)0);
        else out->add(node_null(), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "anchor") == 0 || strcmp(name, "alias") == 0) {
        Node *src = in.v;
        if (src != (Node *)0) {
            const char *s = strcmp(name, "anchor") == 0 ? src->anchor : src->alias;
            if (s != (char *)0) { out->add(node_str(s), (PathSeg *)0); return 1; }
        }
        out->add(node_null(), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "key") == 0) {
        PathSeg *p = in.path;
        if (p == (PathSeg *)0) out->add(node_null(), (PathSeg *)0);
        else if (p->is_index) out->add(node_int(p->idx), (PathSeg *)0);
        else out->add(node_str(p->key), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "path") == 0) {
        out->add(build_path_array(in.path), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "root") == 0) { out->add(env->root, (PathSeg *)0); return 1; }
    if (strcmp(name, "di") == 0 || strcmp(name, "document_index") == 0) { out->add(node_int(env->doc_index), (PathSeg *)0); return 1; }
    if (strcmp(name, "fi") == 0 || strcmp(name, "file_index") == 0) { out->add(node_int(env->file_index), (PathSeg *)0); return 1; }
    if (strcmp(name, "parent") == 0 || strcmp(name, "parents") == 0) {
        int levels = 1;
        if (e->argc > 0) {
            int ok = 1;
            Node *lv = ev_arg(e->args[0], env, in, &ok);
            if (ok) levels = (int)node_num(lv);
        }
        if (strcmp(name, "parents") == 0) {
            PathSeg *p = in.path;
            while (p != (PathSeg *)0) {
                p = p->prev;
                Node *v = p == (PathSeg *)0 ? env->root : path_child(env->root, p, 0);
                if (v != (Node *)0) out->add(v, p);
            }
            return 1;
        }
        PathSeg *p = in.path;
        for (int i = 0; i < levels && p != (PathSeg *)0; i++) p = p->prev;
        Node *v = p == (PathSeg *)0 ? env->root : path_child(env->root, p, 0);
        if (v != (Node *)0) out->add(v, p);
        return 1;
    }
    if (strcmp(name, "upcase") == 0 || strcmp(name, "ascii_upcase") == 0 ||
        strcmp(name, "downcase") == 0 || strcmp(name, "ascii_downcase") == 0) {
        int up = name[0] == 'u' || name[0] == 'a' && strstr(name, "upcase") != (const char *)0;
        Node *v = node_deref(in.v);
        if (v == (Node *)0 || v->type != N_STR) { out->add(node_null(), (PathSeg *)0); return 1; }
        const char *s = v->sval == (char *)0 ? "" : v->sval;
        Buf b = Buf();
        for (const char *p = s; *p != 0; p++) {
            unsigned char c = (unsigned char)*p;
            if (up && c >= 'a' && c <= 'z') c = (unsigned char)(c - 32);
            else if (!up && c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
            b.append_ch((char)c);
        }
        out->add(node_strn(b.cstr(), b.size()), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "trim") == 0) {
        Node *v = node_deref(in.v);
        if (v == (Node *)0 || v->type != N_STR) { out->add(node_null(), (PathSeg *)0); return 1; }
        const char *s = v->sval == (char *)0 ? "" : v->sval;
        const char *a = s;
        while (*a == ' ' || *a == '\t' || *a == '\n' || *a == '\r') a++;
        const char *b = a + strlen(a);
        while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\n' || b[-1] == '\r')) b--;
        out->add(node_strn(a, (size_t)(b - a)), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "to_string") == 0 || strcmp(name, "tostring") == 0) {
        Node *v = node_deref(in.v);
        if (v != (Node *)0 && v->type == N_STR) { out->add(v, (PathSeg *)0); return 1; }
        out->add(node_str(node_json_text(v)), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "to_number") == 0 || strcmp(name, "tonumber") == 0) {
        Node *v = node_deref(in.v);
        if (v != (Node *)0 && v->type == N_STR) {
            char *end = nullptr;
            double d = strtod(v->sval, &end);
            if (end != v->sval && *end == 0) { out->add(node_make_num(d), (PathSeg *)0); return 1; }
        }
        out->add(v, (PathSeg *)0);
        return 1;
    }
    /* functions with arguments follow */
    if (!(e->argc > 0)) {
        if (strcmp(name, "sort") == 0) {
            Node *v = node_deref(in.v);
            Node *arr = node_new(N_ARR);
            if (v != (Node *)0 && v->type == N_ARR) {
                for (int i = 0; i < v->count; i++) node_add(arr, node_clone(v->items[i]));
                for (int i = 1; i < arr->count; i++) {
                    Node *x = arr->items[i];
                    int j = i - 1;
                    while (j >= 0 && node_cmp(arr->items[j], x) > 0) { arr->items[j + 1] = arr->items[j]; j--; }
                    arr->items[j + 1] = x;
                }
            }
            out->add(arr, (PathSeg *)0);
            return 1;
        }
        if (strcmp(name, "reverse") == 0) {
            Node *v = node_deref(in.v);
            if (v != (Node *)0 && v->type == N_ARR) {
                Node *arr = node_new(N_ARR);
                for (int i = v->count - 1; i >= 0; i--) node_add(arr, node_clone(v->items[i]));
                out->add(arr, (PathSeg *)0);
            } else if (v != (Node *)0 && v->type == N_STR) {
                const char *s = v->sval == (char *)0 ? "" : v->sval;
                size_t n = strlen(s);
                Buf b = Buf();
                for (size_t i = n; i > 0; i--) b.append_ch(s[i - 1]);
                out->add(node_strn(b.cstr(), b.size()), (PathSeg *)0);
            } else out->add(node_null(), (PathSeg *)0);
            return 1;
        }
        if (strcmp(name, "first") == 0 || strcmp(name, "last") == 0) {
            Node *v = node_deref(in.v);
            if (v != (Node *)0 && v->type == N_ARR && v->count > 0) {
                Node *it = strcmp(name, "first") == 0 ? v->items[0] : v->items[v->count - 1];
                long long idx = strcmp(name, "first") == 0 ? 0 : v->count - 1;
                out->add(it, path_push_idx(in.path, idx));
            }
            return 1;
        }
        if (strcmp(name, "min") == 0 || strcmp(name, "max") == 0) {
            Node *v = node_deref(in.v);
            if (v != (Node *)0 && v->type == N_ARR && v->count > 0) {
                Node *best = v->items[0];
                for (int i = 1; i < v->count; i++) {
                    int c = node_cmp(v->items[i], best);
                    if ((strcmp(name, "min") == 0 && c < 0) || (strcmp(name, "max") == 0 && c > 0)) best = v->items[i];
                }
                out->add(best, (PathSeg *)0);
            } else out->add(node_null(), (PathSeg *)0);
            return 1;
        }
        if (strcmp(name, "unique") == 0) {
            Node *v = node_deref(in.v);
            Node *arr = node_new(N_ARR);
            if (v != (Node *)0 && v->type == N_ARR) {
                for (int i = 0; i < v->count; i++) {
                    int dup = 0;
                    for (int k = 0; k < arr->count; k++) if (node_deep_eq(arr->items[k], v->items[i])) dup = 1;
                    if (!dup) node_add(arr, node_clone(v->items[i]));
                }
            }
            out->add(arr, (PathSeg *)0);
            return 1;
        }
        if (strcmp(name, "flatten") == 0) {
            Node *v = node_deref(in.v);
            Node *arr = node_new(N_ARR);
            if (v != (Node *)0 && v->type == N_ARR) {
                for (int i = 0; i < v->count; i++) {
                    Node *it = node_deref(v->items[i]);
                    if (it != (Node *)0 && it->type == N_ARR) {
                        for (int k = 0; k < it->count; k++) {
                            Node *sub = node_deref(it->items[k]);
                            if (sub != (Node *)0 && sub->type == N_ARR) {
                                for (int j = 0; j < sub->count; j++) node_add(arr, node_clone(sub->items[j]));
                            } else node_add(arr, node_clone(it->items[k]));
                        }
                    } else node_add(arr, node_clone(v->items[i]));
                }
            }
            out->add(arr, (PathSeg *)0);
            return 1;
        }
        if (strcmp(name, "add") == 0) {
            Node *v = node_deref(in.v);
            Node *acc = node_null();
            if (v != (Node *)0 && v->type == N_ARR) {
                for (int i = 0; i < v->count; i++) {
                    Node *nx = node_binop("+", acc, v->items[i], env);
                    if (nx != (Node *)0) acc = nx;
                }
            }
            out->add(acc, (PathSeg *)0);
            return 1;
        }
        if (strcmp(name, "any") == 0 || strcmp(name, "all") == 0) {
            Node *v = node_deref(in.v);
            int want_all = strcmp(name, "all") == 0;
            int r = want_all ? 1 : 0;
            if (v != (Node *)0 && v->type == N_ARR) {
                for (int i = 0; i < v->count; i++) {
                    int t = node_truthy(v->items[i]);
                    if (want_all && !t) r = 0;
                    if (!want_all && t) r = 1;
                }
            }
            out->add(node_bool(r), (PathSeg *)0);
            return 1;
        }
    }
    /* argument-taking builtins */
    int ok = 1;
    if (strcmp(name, "select") == 0) {
        Res c = ev(e->args[0], env, in);
        int yes = 0;
        for (int i = 0; i < c.count; i++) if (node_truthy(c.items[i].v)) yes = 1;
        if (yes) out->add(in.v, in.path);
        return 1;
    }
    if (strcmp(name, "has") == 0) {
        Node *k = ev_arg(e->args[0], env, in, &ok);
        Node *v = node_deref(in.v);
        int has = 0;
        if (ok && v != (Node *)0) {
            if (v->type == N_OBJ && k->type == N_STR) has = node_get(v, k->sval) != (Node *)0;
            else if (v->type == N_ARR && (k->type == N_INT || k->type == N_FLOAT)) {
                long long ix = k->type == N_INT ? k->ival : (long long)k->fval;
                has = ix >= 0 && ix < v->count;
            }
        }
        out->add(node_bool(has), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "contains") == 0) {
        Node *needle = ev_arg(e->args[0], env, in, &ok);
        Node *v = node_deref(in.v);
        int has = 0;
        if (ok && v != (Node *)0) {
            if (v->type == N_STR && needle->type == N_STR)
                has = strstr(v->sval == (char *)0 ? "" : v->sval, needle->sval == (char *)0 ? "" : needle->sval) != (const char *)0;
            else if (v->type == N_ARR && needle->type == N_ARR) {
                has = 1;
                for (int i = 0; i < needle->count && has; i++) {
                    int found = 0;
                    for (int k = 0; k < v->count; k++) if (node_deep_eq(v->items[k], needle->items[i])) found = 1;
                    if (!found) has = 0;
                }
            } else if (v->type == N_OBJ && needle->type == N_OBJ) {
                has = 1;
                for (int i = 0; i < needle->count && has; i++) {
                    Node *sv = node_get(v, needle->items[i]->key == (char *)0 ? "" : needle->items[i]->key);
                    if (sv == (Node *)0 || !node_deep_eq(sv, needle->items[i])) has = 0;
                }
            } else has = node_deep_eq(v, needle);
        }
        out->add(node_bool(has), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "map") == 0) {
        Node *v = node_deref(in.v);
        Node *arr = node_new(N_ARR);
        if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                Res r = ev(e->args[0], env, rval(v->items[i], path_push_idx(in.path, i)));
                for (int k = 0; k < r.count; k++) node_add(arr, r.items[k].v);
            }
        } else if (v != (Node *)0 && v->type == N_OBJ) {
            for (int i = 0; i < v->count; i++) {
                Res r = ev(e->args[0], env, rval(v->items[i], path_push_key(in.path, v->items[i]->key == (char *)0 ? "" : v->items[i]->key)));
                for (int k = 0; k < r.count; k++) node_add(arr, r.items[k].v);
            }
        }
        out->add(arr, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "filter") == 0) {
        Node *v = node_deref(in.v);
        Node *arr = node_new(N_ARR);
        if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                Res r = ev(e->args[0], env, rval(v->items[i], (PathSeg *)0));
                int yes = 0;
                for (int k = 0; k < r.count; k++) if (node_truthy(r.items[k].v)) yes = 1;
                if (yes) node_add(arr, node_clone(v->items[i]));
            }
        }
        out->add(arr, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "map_values") == 0) {
        Node *v = node_deref(in.v);
        if (v != (Node *)0 && v->type == N_OBJ) {
            Node *obj = node_new(N_OBJ);
            for (int i = 0; i < v->count; i++) {
                Res r = ev(e->args[0], env, rval(v->items[i], (PathSeg *)0));
                if (r.count > 0) node_set(obj, v->items[i]->key == (char *)0 ? "" : v->items[i]->key, r.items[0].v);
            }
            out->add(obj, (PathSeg *)0);
        } else if (v != (Node *)0 && v->type == N_ARR) {
            Node *arr = node_new(N_ARR);
            for (int i = 0; i < v->count; i++) {
                Res r = ev(e->args[0], env, rval(v->items[i], (PathSeg *)0));
                if (r.count > 0) node_add(arr, r.items[0].v);
            }
            out->add(arr, (PathSeg *)0);
        } else out->add(v, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "del") == 0) {
        Node *base = in.path == (PathSeg *)0 ? in.v : env->root;
        if (base == (Node *)0) base = node_null();
        Res targets = Res();
        for (int i = 0; i < e->argc; i++) {
            Res r = ev(e->args[i], env, rval(base, nullptr));
            targets.extend(&r);
        }
        for (int i = 0; i < targets.count; i++) del_at_rootptr(&base, targets.items[i].path);
        if (in.path == (PathSeg *)0) env->root = base;
        out->add(base, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "pick") == 0) {
        Node *keys = ev_arg(e->args[0], env, in, &ok);
        Node *v = node_deref(in.v);
        Node *obj = node_new(N_OBJ);
        if (ok && v != (Node *)0 && v->type == N_OBJ && keys->type == N_ARR) {
            for (int i = 0; i < keys->count; i++) {
                Node *k = node_deref(keys->items[i]);
                if (k == (Node *)0 || k->type != N_STR) continue;
                Node *mv = node_get(v, k->sval);
                if (mv != (Node *)0) node_set(obj, k->sval, node_clone(mv));
            }
        }
        out->add(obj, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "omit") == 0) {
        Node *keys = ev_arg(e->args[0], env, in, &ok);
        Node *v = node_deref(in.v);
        Node *obj = node_new(N_OBJ);
        if (ok && v != (Node *)0 && v->type == N_OBJ && keys->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                const char *k = v->items[i]->key == (char *)0 ? "" : v->items[i]->key;
                int skip = 0;
                for (int j = 0; j < keys->count; j++) {
                    Node *kk = node_deref(keys->items[j]);
                    if (kk != (Node *)0 && kk->type == N_STR && strcmp(kk->sval, k) == 0) skip = 1;
                }
                if (!skip) node_set(obj, k, node_clone(v->items[i]));
            }
        }
        out->add(obj, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "to_entries") == 0) {
        Node *v = node_deref(in.v);
        Node *arr = node_new(N_ARR);
        if (v != (Node *)0 && v->type == N_OBJ) {
            for (int i = 0; i < v->count; i++) {
                Node *ent = node_new(N_OBJ);
                node_set(ent, "key", node_str(v->items[i]->key == (char *)0 ? "" : v->items[i]->key));
                node_set(ent, "value", node_clone(v->items[i]));
                node_add(arr, ent);
            }
        } else if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                Node *ent = node_new(N_OBJ);
                node_set(ent, "key", node_int(i));
                node_set(ent, "value", node_clone(v->items[i]));
                node_add(arr, ent);
            }
        }
        out->add(arr, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "from_entries") == 0) {
        Node *v = node_deref(in.v);
        Node *obj = node_new(N_OBJ);
        if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                Node *ent = node_deref(v->items[i]);
                if (ent == (Node *)0 || ent->type != N_OBJ) continue;
                Node *kv = node_get(ent, "key");
                if (kv == (Node *)0) kv = node_get(ent, "name");
                Node *vv = node_get(ent, "value");
                if (kv == (Node *)0 || vv == (Node *)0) continue;
                Buf kb = Buf();
                node_to_text(&kb, kv);
                node_set(obj, kb.cstr(), node_clone(vv));
            }
        }
        out->add(obj, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "with_entries") == 0) {
        Node *v = node_deref(in.v);
        Node *obj = node_new(N_OBJ);
        if (v != (Node *)0 && v->type == N_OBJ) {
            for (int i = 0; i < v->count; i++) {
                Node *ent = node_new(N_OBJ);
                node_set(ent, "key", node_str(v->items[i]->key == (char *)0 ? "" : v->items[i]->key));
                node_set(ent, "value", node_clone(v->items[i]));
                Res r = ev(e->args[0], env, rval(ent, (PathSeg *)0));
                for (int k = 0; k < r.count; k++) {
                    Node *ne = node_deref(r.items[k].v);
                    if (ne == (Node *)0 || ne->type != N_OBJ) continue;
                    Node *kv = node_get(ne, "key");
                    Node *vv = node_get(ne, "value");
                    if (kv == (Node *)0 || vv == (Node *)0) continue;
                    Buf kb = Buf();
                    node_to_text(&kb, kv);
                    node_set(obj, kb.cstr(), node_clone(vv));
                }
            }
        }
        out->add(obj, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "with") == 0 && e->argc >= 2) {
        Node *base = in.path == (PathSeg *)0 ? in.v : env->root;
        if (base == (Node *)0) base = node_null();
        Res targets = ev(e->args[0], env, rval(base, nullptr));
        for (int i = 0; i < targets.count; i++) {
            if (targets.items[i].path == (PathSeg *)0) continue;
            Res r = ev(e->args[1], env, targets.items[i]);
            if (r.count > 0) set_at_rootptr(&base, targets.items[i].path, node_clone(r.items[0].v));
        }
        if (in.path == (PathSeg *)0) env->root = base;
        out->add(base, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "setpath") == 0 && e->argc >= 2) {
        Node *base = in.path == (PathSeg *)0 ? in.v : env->root;
        if (base == (Node *)0) base = node_null();
        Node *pa = ev_arg(e->args[0], env, in, &ok);
        Node *nv = ev_arg(e->args[1], env, in, &ok);
        if (ok) set_at_rootptr(&base, path_from_array(pa, (PathSeg *)0), node_clone(nv));
        if (in.path == (PathSeg *)0) env->root = base;
        out->add(base, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "delpaths") == 0) {
        Node *base = in.path == (PathSeg *)0 ? in.v : env->root;
        if (base == (Node *)0) base = node_null();
        Node *pa = ev_arg(e->args[0], env, in, &ok);
        if (ok && pa->type == N_ARR) {
            for (int i = 0; i < pa->count; i++) del_at_rootptr(&base, path_from_array(pa->items[i], (PathSeg *)0));
        }
        if (in.path == (PathSeg *)0) env->root = base;
        out->add(base, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "split") == 0) {
        char *sep = ev_arg_str(e->args[0], env, in, &ok);
        Node *v = node_deref(in.v);
        Node *arr = node_new(N_ARR);
        if (ok && v != (Node *)0 && v->type == N_STR) {
            const char *s = v->sval == (char *)0 ? "" : v->sval;
            size_t sl = strlen(sep);
            if (sl == 0) { node_add(arr, node_str(s)); }
            else {
                const char *p = s;
                for (;;) {
                    const char *q = strstr(p, sep);
                    if (q == (const char *)0) { node_add(arr, node_str(p)); break; }
                    node_add(arr, node_strn(p, (size_t)(q - p)));
                    p = q + sl;
                }
            }
        }
        out->add(arr, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "join") == 0) {
        char *sep = ev_arg_str(e->args[0], env, in, &ok);
        Node *v = node_deref(in.v);
        Buf b = Buf();
        if (ok && v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                if (i > 0) b.append(sep);
                Node *it = node_deref(v->items[i]);
                if (it != (Node *)0 && it->type != N_NULL) node_to_text(&b, it);
            }
        }
        out->add(node_strn(b.cstr(), b.size()), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "startswith") == 0 || strcmp(name, "endswith") == 0) {
        char *pat = ev_arg_str(e->args[0], env, in, &ok);
        Node *v = node_deref(in.v);
        int r = 0;
        if (ok && v != (Node *)0 && v->type == N_STR) {
            const char *s = v->sval == (char *)0 ? "" : v->sval;
            size_t sl = strlen(s), pl = strlen(pat);
            if (strcmp(name, "startswith") == 0) r = sl >= pl && strncmp(s, pat, pl) == 0;
            else r = sl >= pl && strcmp(s + sl - pl, pat) == 0;
        }
        out->add(node_bool(r), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "test") == 0) {
        char *pat = ev_arg_str(e->args[0], env, in, &ok);
        Node *v = node_deref(in.v);
        int r = 0;
        if (ok && v != (Node *)0 && v->type == N_STR) {
            regex_t re;
            if (regcomp(&re, pat, REG_EXTENDED | REG_NOSUB) == 0) {
                r = regexec(&re, v->sval == (char *)0 ? "" : v->sval, 0, (regmatch_t *)0, 0) == 0;
                regfree(&re);
            }
        }
        out->add(node_bool(r), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "sub") == 0 && e->argc >= 2) {
        char *pat = ev_arg_str(e->args[0], env, in, &ok);
        char *repl = ev_arg_str(e->args[1], env, in, &ok);
        Node *v = node_deref(in.v);
        if (ok && v != (Node *)0 && v->type == N_STR) {
            const char *s = v->sval == (char *)0 ? "" : v->sval;
            regex_t re;
            regmatch_t m[10];
            if (regcomp(&re, pat, REG_EXTENDED) == 0 && regexec(&re, s, 10, m, 0) == 0) {
                Buf b = Buf();
                b.append_n(s, (size_t)m[0].rm_so);
                /* substitute ${N} and \N backreferences */
                for (const char *p = repl; *p != 0; p++) {
                    int group = -1;
                    if (*p == '$' && p[1] == '{' && p[2] >= '0' && p[2] <= '9') { group = p[2] - '0'; p += 3; }
                    else if (*p == '\\' && p[1] >= '0' && p[1] <= '9') { group = p[1] - '0'; p += 1; }
                    if (group >= 0 && group < 10 && m[group].rm_so >= 0) {
                        b.append_n(s + m[group].rm_so, (size_t)(m[group].rm_eo - m[group].rm_so));
                    } else b.append_ch(*p);
                }
                b.append(s + m[0].rm_eo);
                regfree(&re);
                out->add(node_strn(b.cstr(), b.size()), (PathSeg *)0);
                return 1;
            }
        }
        out->add(v != (Node *)0 ? v : node_null(), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "sort_by") == 0) {
        Node *v = node_deref(in.v);
        Node *arr = node_new(N_ARR);
        if (v != (Node *)0 && v->type == N_ARR) {
            int n = v->count;
            Node **items = (Node **)doc_alloc((size_t)(n > 0 ? n : 1) * sizeof(Node *));
            Node **keys = (Node **)doc_alloc((size_t)(n > 0 ? n : 1) * sizeof(Node *));
            for (int i = 0; i < n; i++) {
                items[i] = node_clone(v->items[i]);
                Res r = ev(e->args[0], env, rval(v->items[i], (PathSeg *)0));
                keys[i] = r.count > 0 ? r.items[0].v : node_null();
            }
            for (int i = 1; i < n; i++) {
                Node *xi = items[i];
                Node *xk = keys[i];
                int j = i - 1;
                while (j >= 0 && node_cmp(keys[j], xk) > 0) { items[j + 1] = items[j]; keys[j + 1] = keys[j]; j--; }
                items[j + 1] = xi;
                keys[j + 1] = xk;
            }
            for (int i = 0; i < n; i++) node_add(arr, items[i]);
        }
        out->add(arr, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "unique_by") == 0) {
        Node *v = node_deref(in.v);
        Node *arr = node_new(N_ARR);
        Node *seen = node_new(N_ARR);
        if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                Res r = ev(e->args[0], env, rval(v->items[i], (PathSeg *)0));
                Node *k = r.count > 0 ? r.items[0].v : node_null();
                int dup = 0;
                for (int j = 0; j < seen->count; j++) if (node_deep_eq(seen->items[j], k)) dup = 1;
                if (!dup) { node_add(seen, k); node_add(arr, node_clone(v->items[i])); }
            }
        }
        out->add(arr, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "group_by") == 0) {
        Node *v = node_deref(in.v);
        Node *outer = node_new(N_ARR);
        Node *keys = node_new(N_ARR);
        if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                Res r = ev(e->args[0], env, rval(v->items[i], (PathSeg *)0));
                Node *k = r.count > 0 ? r.items[0].v : node_null();
                int found = -1;
                for (int j = 0; j < keys->count; j++) if (node_deep_eq(keys->items[j], k)) found = j;
                if (found < 0) {
                    Node *grp = node_new(N_ARR);
                    node_add(grp, node_clone(v->items[i]));
                    node_add(keys, k);
                    node_add(outer, grp);
                } else node_add(outer->items[found], node_clone(v->items[i]));
            }
        }
        out->add(outer, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "first") == 0 || strcmp(name, "last") == 0) {
        Res r = ev(e->args[0], env, in);
        if (r.count > 0) {
            if (strcmp(name, "first") == 0) out->add(r.items[0].v, r.items[0].path);
            else out->add(r.items[r.count - 1].v, r.items[r.count - 1].path);
        }
        return 1;
    }
    if (strcmp(name, "limit") == 0 && e->argc >= 2) {
        Node *n = ev_arg(e->args[0], env, in, &ok);
        long lim = ok ? (long)node_num(n) : 0;
        Res r = ev(e->args[1], env, in);
        for (long i = 0; i < lim && i < r.count; i++) out->add(r.items[i].v, r.items[i].path);
        return 1;
    }
    if (strcmp(name, "any_c") == 0 || strcmp(name, "all_c") == 0) {
        Node *v = node_deref(in.v);
        int want_all = strcmp(name, "all_c") == 0;
        int r = want_all ? 1 : 0;
        if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                Res rr = ev(e->args[0], env, rval(v->items[i], (PathSeg *)0));
                int t = 0;
                for (int k = 0; k < rr.count; k++) if (node_truthy(rr.items[k].v)) t = 1;
                if (want_all && !t) r = 0;
                if (!want_all && t) r = 1;
            }
        }
        out->add(node_bool(r), (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "flatten") == 0) {
        Node *v = node_deref(in.v);
        Node *dv = ev_arg(e->args[0], env, in, &ok);
        int depth = ok ? (int)node_num(dv) : 1;
        Node *arr = node_new(N_ARR);
        if (v != (Node *)0 && v->type == N_ARR) {
            for (int i = 0; i < v->count; i++) {
                Node *it = node_deref(v->items[i]);
                if (depth > 0 && it != (Node *)0 && it->type == N_ARR) {
                    for (int k = 0; k < it->count; k++) node_add(arr, node_clone(it->items[k]));
                } else node_add(arr, node_clone(v->items[i]));
            }
        }
        out->add(arr, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "load") == 0 || strcmp(name, "load_str") == 0) {
        char *path = ev_arg_str(e->args[0], env, in, &ok);
        if (ok) {
            size_t len = 0;
            char *src = read_all(path, &len);
            if (src == (char *)0) { if (env->quiet == 0) set_err("%s", g_err); return 1; }
            if (strcmp(name, "load_str") == 0) out->add(node_strn(src, len), (PathSeg *)0);
            else {
                Node *r = eval_load_file(path);
                if (r == (Node *)0) { if (env->quiet == 0) set_err("%s", g_err); return 1; }
                out->add(r, (PathSeg *)0);
            }
        }
        return 1;
    }
    if (strcmp(name, "strenv") == 0 || strcmp(name, "env") == 0) {
        char *nm = ev_arg_str(e->args[0], env, in, &ok);
        if (ok) {
            const char *val = getenv(nm);
            if (val == (const char *)0) val = "";
            if (strcmp(name, "strenv") == 0) out->add(node_str(val), (PathSeg *)0);
            else out->add(yaml_scalar(val, strlen(val)), (PathSeg *)0);
        }
        return 1;
    }
    if (strcmp(name, "envsubst") == 0) {
        Node *v = node_deref(in.v);
        if (v != (Node *)0 && v->type == N_STR) {
            const char *s = v->sval == (char *)0 ? "" : v->sval;
            Buf b = Buf();
            for (const char *p = s; *p != 0;) {
                if (p[0] == '$' && p[1] == '{') {
                    const char *q = strchr(p + 2, '}');
                    if (q != (const char *)0) {
                        char nm[128];
                        size_t n = (size_t)(q - (p + 2));
                        if (n >= sizeof(nm)) n = sizeof(nm) - 1;
                        memcpy(nm, p + 2, n);
                        nm[n] = 0;
                        const char *val = getenv(nm);
                        if (val != (const char *)0) b.append(val);
                        p = q + 1;
                        continue;
                    }
                }
                b.append_ch(*p++);
            }
            out->add(node_strn(b.cstr(), b.size()), (PathSeg *)0);
        } else out->add(v, (PathSeg *)0);
        return 1;
    }
    if (strcmp(name, "explode") == 0) {
        Node *v = ev_arg(e->args[0], env, in, &ok);
        Node *c = node_plain_clone(v);
        out->add(c, (PathSeg *)0);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* File IO and CLI                                                     */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE char *read_all(const char *path, size_t *len_out) {
    FILE *f = strcmp(path, "-") == 0 ? stdin : fopen(path, "rb");
    if (f == (FILE *)0) {
        set_err("cannot open '%s': %s", path, strerror(errno));
        return (char *)0;
    }
    Buf b = Buf();
    char chunk[65536];
    for (;;) {
        size_t n = fread(chunk, 1, sizeof(chunk), f);
        if (n > 0) b.append_n(chunk, n);
        if (n < sizeof(chunk)) break;
    }
    if (f != stdin) fclose(f);
    *len_out = b.size();
    return doc_dup(b.cstr(), b.size());
}

typedef enum { FMT_NONE, FMT_JSON, FMT_YAML, FMT_TOML, FMT_XML, FMT_INI, FMT_CSV, FMT_TSV, FMT_JSONC } Fmt;

static Fmt fmt_from_name(const char *s) {
    if (strcmp(s, "json") == 0 || strcmp(s, "j") == 0) return FMT_JSON;
    if (strcmp(s, "jsonc") == 0) return FMT_JSONC;
    if (strcmp(s, "yaml") == 0 || strcmp(s, "yml") == 0 || strcmp(s, "y") == 0) return FMT_YAML;
    if (strcmp(s, "toml") == 0) return FMT_TOML;
    if (strcmp(s, "xml") == 0 || strcmp(s, "x") == 0) return FMT_XML;
    if (strcmp(s, "ini") == 0) return FMT_INI;
    if (strcmp(s, "csv") == 0 || strcmp(s, "c") == 0) return FMT_CSV;
    if (strcmp(s, "tsv") == 0 || strcmp(s, "t") == 0) return FMT_TSV;
    return FMT_NONE;
}

static int fmt_is_supported_name(const char *s) {
    if (strcmp(s, "hcl") == 0 || strcmp(s, "tf") == 0 || strcmp(s, "tfvars") == 0 ||
        strcmp(s, "props") == 0 || strcmp(s, "p") == 0 || strcmp(s, "properties") == 0 ||
        strcmp(s, "lua") == 0 || strcmp(s, "l") == 0 || strcmp(s, "kyaml") == 0 || strcmp(s, "ky") == 0 ||
        strcmp(s, "base64") == 0 || strcmp(s, "base64url") == 0 || strcmp(s, "uri") == 0 ||
        strcmp(s, "shell") == 0 || strcmp(s, "s") == 0) return 1;
    return 0;
}

static Fmt fmt_from_ext(const char *path) {
    const char *dot = strrchr(path, '.');
    if (dot == (const char *)0) return FMT_NONE;
    dot++;
    if (strcmp(dot, "json") == 0) return FMT_JSON;
    if (strcmp(dot, "jsonc") == 0) return FMT_JSONC;
    if (strcmp(dot, "yaml") == 0 || strcmp(dot, "yml") == 0) return FMT_YAML;
    if (strcmp(dot, "toml") == 0) return FMT_TOML;
    if (strcmp(dot, "xml") == 0) return FMT_XML;
    if (strcmp(dot, "ini") == 0) return FMT_INI;
    if (strcmp(dot, "csv") == 0) return FMT_CSV;
    if (strcmp(dot, "tsv") == 0) return FMT_TSV;
    return FMT_NONE;
}

static const char *fmt_name(Fmt f) {
    switch (f) {
    case FMT_JSON: return "json";
    case FMT_JSONC: return "jsonc";
    case FMT_YAML: return "yaml";
    case FMT_TOML: return "toml";
    case FMT_XML: return "xml";
    case FMT_INI: return "ini";
    case FMT_CSV: return "csv";
    case FMT_TSV: return "tsv";
    default: return "?";
    }
}

static CPLUS_NULLABLE Node *parse_any(Fmt f, const char *src, size_t len) {
    if (f == FMT_JSON) return json_parse(src, len);
    if (f == FMT_JSONC) {
        int save = g_jsonc;
        g_jsonc = 1;
        Node *r = json_parse(src, len);
        g_jsonc = save;
        return r;
    }
    if (f == FMT_YAML) return yaml_parse(src, len);
    if (f == FMT_TOML) return toml_parse(src, len);
    if (f == FMT_XML) return xml_parse_root(src, len);
    if (f == FMT_INI) return ini_parse(src, len);
    if (f == FMT_CSV) return csv_parse_delim(src, len, ',');
    if (f == FMT_TSV) return csv_parse_delim(src, len, '\t');
    set_err("unsupported input format");
    return (Node *)0;
}

static void write_any(Fmt f, Node *root, Buf *out, int indent, int compact) {
    if (f == FMT_JSON || f == FMT_JSONC) {
        json_write(root, out, indent, 0, compact);
        out->append_ch('\n');
    } else if (f == FMT_YAML) {
        yaml_write(root, out, 0);
    } else if (f == FMT_TOML) {
        toml_write(root, out);
    } else if (f == FMT_XML) {
        xml_write(root, out);
    } else if (f == FMT_INI) {
        ini_write(root, out);
    } else if (f == FMT_CSV) {
        csv_write_delim(root, out, ',');
    } else if (f == FMT_TSV) {
        csv_write_delim(root, out, '\t');
    }
}

/* ------------------------------------------------------------------ */
/* Exact in-place edits: diff two trees and patch the original bytes   */
/* ------------------------------------------------------------------ */

typedef struct {
    long long s;
    long long e;
    char *text;
} Edit;

class Edits {
    Edit *items;
    int count;
    int cap;

    Edits() {
        this->items = (Edit *)0;
        this->count = 0;
        this->cap = 0;
    }

    void add(long long s, long long e, const char *text) {
        if (this->count == this->cap) {
            int ncap = this->cap == 0 ? 8 : this->cap * 2;
            Edit *ni = (Edit *)doc_alloc((size_t)ncap * sizeof(Edit));
            for (int i = 0; i < this->count; i++) ni[i] = this->items[i];
            this->items = ni;
            this->cap = ncap;
        }
        this->items[this->count].s = s;
        this->items[this->count].e = e;
        this->items[this->count].text = doc_dup_str(text);
        this->count++;
    }
};

static long long line_start_at(const char *src, long long pos) {
    while (pos > 0 && src[pos - 1] != '\n') pos--;
    return pos;
}

static int line_indent_at(const char *src, long long pos) {
    long long ls = line_start_at(src, pos);
    int n = 0;
    while (src[ls + n] == ' ') n++;
    return n;
}

static long long line_end_after(const char *src, size_t len, long long pos) {
    while (pos < (long long)len && src[pos] != '\n') pos++;
    if (pos < (long long)len) pos++;
    return pos;
}

static char *yaml_scalar_for_edit(const char *src, Node *oldn, Node *newn) {
    Buf b = Buf();
    newn = node_deref(newn);
    if (newn != (Node *)0 && newn->type == N_STR && oldn != (Node *)0) {
        char q = src[oldn->v_start];
        if (q == '"') { yaml_quote(&b, newn->sval == (char *)0 ? "" : newn->sval); return doc_dup(b.cstr(), b.size()); }
        if (q == '\'') {
            b.append_ch('\'');
            for (const char *p = newn->sval == (char *)0 ? "" : newn->sval; *p != 0; p++) {
                if (*p == '\'') b.append("''");
                else b.append_ch(*p);
            }
            b.append_ch('\'');
            return doc_dup(b.cstr(), b.size());
        }
    }
    yaml_scalar_out(&b, newn != (Node *)0 ? newn : node_null());
    return doc_dup(b.cstr(), b.size());
}

static char *scalar_for_edit(Fmt fmt, const char *src, Node *oldn, Node *newn) {
    if (fmt == FMT_YAML) return yaml_scalar_for_edit(src, oldn, newn);
    Buf b = Buf();
    newn = node_deref(newn);
    if (newn == (Node *)0) newn = node_null();
    if (fmt == FMT_JSON || fmt == FMT_JSONC) json_write(newn, &b, 0, 0, 1);
    else if (fmt == FMT_TOML) toml_value_out(&b, newn);
    else if (fmt == FMT_INI) ini_write_value(&b, newn);
    else node_to_text(&b, newn);
    return doc_dup(b.cstr(), b.size());
}

/* End of the last content line of a [section] (TOML/INI). */
static long long section_end_offset(const char *src, size_t len, const char *path, int is_ini) {
    char cur[512];
    cur[0] = 0;
    long long last_end = 0;
    size_t pos = 0;
    while (pos < len) {
        size_t ls = pos;
        while (pos < len && src[pos] != '\n') pos++;
        size_t line_next = pos < len ? pos + 1 : pos;
        size_t le = pos;
        size_t a = ls, b = le;
        while (a < b && (src[a] == ' ' || src[a] == '\t')) a++;
        while (b > a && (src[b - 1] == '\r' || src[b - 1] == ' ' || src[b - 1] == '\t')) b--;
        if (a < b && src[a] == '[') {
            size_t e = a + 1;
            if (e < b && src[e] == '[') e++;
            size_t he = e;
            while (he < b && src[he] != ']') he++;
            char hdr[512];
            size_t hn = he - e;
            if (hn >= sizeof(hdr)) hn = sizeof(hdr) - 1;
            /* trim spaces inside header */
            memcpy(hdr, src + e, hn);
            hdr[hn] = 0;
            size_t h0 = 0, h1 = strlen(hdr);
            while (h0 < h1 && (hdr[h0] == ' ' || hdr[h0] == '\t')) h0++;
            while (h1 > h0 && (hdr[h1 - 1] == ' ' || hdr[h1 - 1] == '\t')) h1--;
            memmove(hdr, hdr + h0, h1 - h0);
            hdr[h1 - h0] = 0;
            if (strcmp(cur, path) == 0) return last_end;
            strcpy(cur, hdr);
            last_end = (long long)line_next;
        } else if (a < b && src[a] != '#' && src[a] != ';' && src[a] != '/') {
            last_end = (long long)line_next;
        }
        pos = line_next;
    }
    if (strcmp(cur, path) == 0) return last_end;
    return -1;
}

static void append_line_break_if_needed(const char *src, long long pos, Buf *b) {
    if (pos > 0 && src[pos - 1] != '\n') b->append_ch('\n');
}

/* Serialize one object member (YAML block) at `indent`. */
static char *yaml_member_text(int indent, const char *key, Node *val) {
    Buf b = Buf();
    Node *tmp = node_new(N_OBJ);
    Node *cp = node_clone(val);
    node_set(tmp, key, cp);
    b.repeat(' ', indent);
    yaml_write(tmp, &b, 0);
    /* yaml_write(tmp, level 0) indents members by 0; shift the lines by `indent` spaces */
    if (indent > 0) {
        Buf out = Buf();
        const char *s = b.cstr();
        int at_line_start = 1;
        for (const char *p = s; *p != 0; p++) {
            if (at_line_start) out.repeat(' ', indent);
            out.append_ch(*p);
            at_line_start = (*p == '\n');
        }
        return doc_dup(out.cstr(), out.size());
    }
    return doc_dup(b.cstr(), b.size());
}

static char *yaml_seq_item_text(int indent, Node *val) {
    Buf b = Buf();
    Node *tmp = node_new(N_ARR);
    node_add(tmp, node_clone(val));
    yaml_write(tmp, &b, 0);
    if (indent > 0) {
        Buf out = Buf();
        const char *s = b.cstr();
        int at_line_start = 1;
        for (const char *p = s; *p != 0; p++) {
            if (at_line_start) out.repeat(' ', indent);
            out.append_ch(*p);
            at_line_start = (*p == '\n');
        }
        return doc_dup(out.cstr(), out.size());
    }
    return doc_dup(b.cstr(), b.size());
}

static void yaml_flow_value_out(Buf *b, Node *n) {
    n = node_deref(n);
    if (n == (Node *)0) { b->append("null"); return; }
    if (n->type == N_OBJ) {
        b->append_ch('{');
        for (int i = 0; i < n->count; i++) {
            if (i > 0) b->append(", ");
            const char *k = n->items[i]->key == (char *)0 ? "" : n->items[i]->key;
            if (yaml_plain_ok(k)) b->append(k); else yaml_quote(b, k);
            b->append(": ");
            yaml_flow_value_out(b, n->items[i]);
        }
        b->append_ch('}');
        return;
    }
    if (n->type == N_ARR) {
        b->append_ch('[');
        for (int i = 0; i < n->count; i++) {
            if (i > 0) b->append(", ");
            yaml_flow_value_out(b, n->items[i]);
        }
        b->append_ch(']');
        return;
    }
    yaml_scalar_out(b, n);
}

static int edits_diff(Edits *ed, const char *src, size_t len, Node *o, Node *n, Fmt fmt, int depth, const char *path);

static int edits_diff_obj(Edits *ed, const char *src, size_t len, Node *o, Node *n, Fmt fmt, int depth, const char *path) {
    for (int i = 0; i < o->count; i++) {
        const char *key = o->items[i]->key == (char *)0 ? "" : o->items[i]->key;
        Node *nm = node_get(n, key);
        if (nm == (Node *)0) {
            /* delete member */
            if (fmt == FMT_YAML) {
                if (o->items[i]->m_start <= 0 && o->items[i]->m_end <= 0) return 0;
                ed->add(o->items[i]->m_start, o->items[i]->m_end, "");
            } else if (fmt == FMT_JSON || fmt == FMT_JSONC) {
                if (i + 1 < o->count) ed->add(o->items[i]->m_start, o->items[i + 1]->m_start, "");
                else if (i > 0) ed->add(o->items[i - 1]->v_end, o->items[i]->v_end, "");
                else return 0;
            } else if (fmt == FMT_TOML || fmt == FMT_INI) {
                if (o->items[i]->m_start < 0 || o->items[i]->m_end <= o->items[i]->m_start) return 0;
                ed->add(o->items[i]->m_start, o->items[i]->m_end, "");
            } else return 0;
        } else {
            char child_path[512];
            snprintf(child_path, sizeof(child_path), "%s%s%s", path, path[0] ? "." : "", key);
            if (!edits_diff(ed, src, len, o->items[i], nm, fmt, depth + 1, child_path)) return 0;
        }
    }
    for (int i = 0; i < n->count; i++) {
        const char *key = n->items[i]->key == (char *)0 ? "" : n->items[i]->key;
        if (node_get(o, key) != (Node *)0) continue;
        Node *nv = n->items[i];
        char child_path[512];
        snprintf(child_path, sizeof(child_path), "%s%s%s", path, path[0] ? "." : "", key);
        if (fmt == FMT_YAML) {
            if (o->style == 3 && o->v_end > o->v_start && src[o->v_end - 1] == '}') {
                Buf ins = Buf();
                if (o->count > 0) ins.append(", ");
                const char *k = key;
                if (yaml_plain_ok(k)) ins.append(k); else yaml_quote(&ins, k);
                ins.append(": ");
                yaml_flow_value_out(&ins, nv);
                ed->add(o->v_end - 1, o->v_end - 1, ins.cstr());
                continue;
            }
            if (o->count == 0 || o->block_end <= 0) return 0;
            int indent = line_indent_at(src, o->items[0]->m_start);
            if (indent % 2 != 0) indent = o->indent;
            char *txt = yaml_member_text(indent, key, nv);
            Buf ins = Buf();
            append_line_break_if_needed(src, o->block_end, &ins);
            ins.append(txt);
            ed->add(o->block_end, o->block_end, ins.cstr());
        } else if (fmt == FMT_JSON || fmt == FMT_JSONC) {
            if (o->count == 0) return 0;
            int multiline = 0;
            for (long long k = o->v_start; k < o->block_end; k++) if (src[k] == '\n') multiline = 1;
            int indent = multiline ? line_indent_at(src, o->items[0]->m_start) : 0;
            if (indent % 2 != 0) return 0;
            Buf member = Buf();
            json_quote(&member, key);
            member.append_ch(':');
            if (multiline) member.append_ch(' ');
            json_write(nv, &member, 2, indent / 2, multiline ? 0 : 1);
            Buf ins = Buf();
            ins.append_ch(',');
            if (multiline) { ins.append_ch('\n'); ins.repeat(' ', indent); }
            else ins.append_ch(' ');
            ins.append(member.cstr());
            long long at = o->items[o->count - 1]->v_end;
            ed->add(at, at, ins.cstr());
        } else if (fmt == FMT_TOML) {
            if (node_deref(nv)->type == N_OBJ) {
                /* append a new table at the end of the file */
                Node *wrapper = node_new(N_OBJ);
                Node *parent = wrapper;
                char *pp = doc_dup_str(path);
                char *tok = pp;
                while (tok != (char *)0 && tok[0] != 0) {
                    char *dot = strchr(tok, '.');
                    if (dot != (char *)0) *dot = 0;
                    Node *nx = node_get(parent, tok);
                    if (nx == (Node *)0 || nx->type != N_OBJ) {
                        nx = node_new(N_OBJ);
                        node_set(parent, tok, nx);
                    }
                    parent = nx;
                    if (dot == (char *)0) break;
                    tok = dot + 1;
                }
                node_set(parent, key, node_clone(nv));
                Buf tb = Buf();
                toml_write(wrapper, &tb);
                Buf ins = Buf();
                ins.append_ch('\n');
                ins.append(tb.cstr());
                ed->add((long long)len, (long long)len, ins.cstr());
            } else {
                long long at = section_end_offset(src, len, path, 0);
                if (at < 0) return 0;
                Buf ins = Buf();
                append_line_break_if_needed(src, at, &ins);
                toml_key_out(&ins, key);
                ins.append(" = ");
                toml_value_out(&ins, nv);
                ins.append_ch('\n');
                ed->add(at, at, ins.cstr());
            }
        } else if (fmt == FMT_INI) {
            if (node_deref(nv)->type == N_OBJ) {
                /* new section at the end of the file */
                Buf ins = Buf();
                ins.append_ch('\n');
                ins.append_ch('[');
                if (path[0] != 0) { ins.append(path); ins.append_ch('.'); }
                ins.append(key);
                ins.append("]\n");
                Node *o2 = node_deref(nv);
                for (int k = 0; k < o2->count; k++) {
                    Node *mv = node_deref(o2->items[k]);
                    if (mv != (Node *)0 && mv->type == N_OBJ) continue;
                    ins.append(o2->items[k]->key == (char *)0 ? "" : o2->items[k]->key);
                    ins.append(" = ");
                    ini_write_value(&ins, mv);
                    ins.append_ch('\n');
                }
                ed->add((long long)len, (long long)len, ins.cstr());
            } else {
                long long at = section_end_offset(src, len, path, 1);
                if (at < 0) return 0;
                Buf ins = Buf();
                append_line_break_if_needed(src, at, &ins);
                ins.append(key);
                ins.append(" = ");
                ini_write_value(&ins, nv);
                ins.append_ch('\n');
                ed->add(at, at, ins.cstr());
            }
        } else return 0;
        (void)child_path;
    }
    return 1;
}

static int edits_diff(Edits *ed, const char *src, size_t len, Node *o, Node *n, Fmt fmt, int depth, const char *path) {
    o = node_deref(o);
    n = node_deref(n);
    if (o == (Node *)0) o = node_null();
    if (n == (Node *)0) n = node_null();
    if (o->type != N_OBJ && o->type != N_ARR && n->type != N_OBJ && n->type != N_ARR) {
        if (node_deep_eq(o, n)) return 1;
        if (o->v_end <= o->v_start) return 0;
        char *txt = scalar_for_edit(fmt, src, o, n);
        ed->add(o->v_start, o->v_end, txt);
        return 1;
    }
    if (o->type == N_OBJ && n->type == N_OBJ) return edits_diff_obj(ed, src, len, o, n, fmt, depth, path);
    if (o->type == N_ARR && n->type == N_ARR) {
        int common = o->count < n->count ? o->count : n->count;
        for (int i = 0; i < common; i++) {
            char child_path[512];
            snprintf(child_path, sizeof(child_path), "%s[%d]", path, i);
            if (!edits_diff(ed, src, len, o->items[i], n->items[i], fmt, depth + 1, child_path)) return 0;
        }
        if (n->count > o->count) {
            if (o->count == 0) return 0;
            if (fmt == FMT_YAML) {
                if (o->style == 3 && o->v_end > o->v_start && src[o->v_end - 1] == ']') {
                    Buf ins = Buf();
                    for (int i = o->count; i < n->count; i++) {
                        if (i > 0) ins.append(", ");
                        yaml_flow_value_out(&ins, n->items[i]);
                    }
                    ed->add(o->v_end - 1, o->v_end - 1, ins.cstr());
                    return 1;
                }
                int indent = line_indent_at(src, o->items[0]->m_start);
                if (indent % 2 != 0) indent = o->indent;
                Buf ins = Buf();
                append_line_break_if_needed(src, o->block_end, &ins);
                for (int i = o->count; i < n->count; i++) {
                    char *txt = yaml_seq_item_text(indent, n->items[i]);
                    ins.append(txt);
                }
                ed->add(o->block_end, o->block_end, ins.cstr());
            } else if (fmt == FMT_JSON || fmt == FMT_JSONC) {
                int multiline = 0;
                for (long long k = o->v_start; k < o->block_end; k++) if (src[k] == '\n') multiline = 1;
                int indent = multiline ? line_indent_at(src, o->items[0]->m_start) : 0;
                Buf ins = Buf();
                for (int i = o->count; i < n->count; i++) {
                    ins.append_ch(',');
                    if (multiline) { ins.append_ch('\n'); ins.repeat(' ', indent); }
                    else ins.append_ch(' ');
                    json_write(n->items[i], &ins, 2, indent / 2, multiline ? 0 : 1);
                }
                long long at = o->items[o->count - 1]->v_end;
                ed->add(at, at, ins.cstr());
            } else if (fmt == FMT_TOML) {
                if (o->v_start <= 0 || o->v_end <= o->v_start) return 0;
                Node *last = o->items[o->count - 1];
                int multiline = 0;
                for (long long k = last->v_end; k < o->v_end; k++) if (src[k] == '\n') multiline = 1;
                Buf ins = Buf();
                long long at = last->v_end;
                int comma_present = 0;
                if (multiline) {
                    long long sc = at;
                    while (sc < o->v_end && (src[sc] == ' ' || src[sc] == '\t')) sc++;
                    if (sc < o->v_end && src[sc] == ',') { comma_present = 1; at = sc + 1; }
                }
                for (int i = o->count; i < n->count; i++) {
                    if (i == o->count && !comma_present) ins.append_ch(',');
                    if (multiline) {
                        int indent = line_indent_at(src, last->v_start);
                        if (indent % 2 != 0) indent = 2;
                        ins.append_ch('\n');
                        ins.repeat(' ', indent);
                    } else {
                        if (i > o->count || comma_present) ins.append_ch(' ');
                    }
                    toml_value_out(&ins, n->items[i]);
                }
                if (!multiline && comma_present) {
                    /* trailing comma exists; just append after it */
                }
                ed->add(at, at, ins.cstr());
            } else return 0;
        } else if (n->count < o->count) {
            for (int i = n->count; i < o->count; i++) {
                if (fmt == FMT_YAML) {
                    if (o->items[i]->m_start <= 0) return 0;
                    ed->add(o->items[i]->m_start, o->items[i]->m_end, "");
                } else if (fmt == FMT_JSON || fmt == FMT_JSONC) {
                    if (i + 1 < o->count) ed->add(o->items[i]->m_start, o->items[i + 1]->m_start, "");
                    else if (i > 0) ed->add(o->items[i - 1]->v_end, o->items[i]->v_end, "");
                    else return 0;
                } else return 0;
            }
        }
        return 1;
    }
    return 0;
}

static int edit_compare(const void *a, const void *b) {
    const Edit *x = (const Edit *)a;
    const Edit *y = (const Edit *)b;
    if (x->s < y->s) return -1;
    if (x->s > y->s) return 1;
    return 0;
}

static int node_equiv(Fmt fmt, Node *a, Node *b) {
    if (fmt != FMT_INI) return node_deep_eq(a, b);
    a = node_deref(a);
    b = node_deref(b);
    if (a == (Node *)0) a = node_null();
    if (b == (Node *)0) b = node_null();
    if (a->type == N_OBJ && b->type == N_OBJ) {
        if (a->count != b->count) return 0;
        for (int i = 0; i < a->count; i++) {
            Node *bv = node_get(b, a->items[i]->key == (char *)0 ? "" : a->items[i]->key);
            if (bv == (Node *)0 || !node_equiv(fmt, a->items[i], bv)) return 0;
        }
        return 1;
    }
    if (a->type == N_ARR && b->type == N_ARR) {
        if (a->count != b->count) return 0;
        for (int i = 0; i < a->count; i++) if (!node_equiv(fmt, a->items[i], b->items[i])) return 0;
        return 1;
    }
    Buf x = Buf();
    Buf y = Buf();
    node_to_text(&x, a);
    node_to_text(&y, b);
    return strcmp(x.cstr(), y.cstr()) == 0;
}

static int patch_document(const char *src, size_t len, Node *orig, Node *work, Fmt fmt, Buf *out) {
    Edits ed = Edits();
    if (!edits_diff(&ed, src, len, orig, work, fmt, 0, "")) return 0;
    out->reset();
    if (ed.count == 0) {
        out->append_n(src, len);
        return 1;
    }
    /* insertion sort by start offset */
    for (int i = 1; i < ed.count; i++) {
        Edit x = ed.items[i];
        int j = i - 1;
        while (j >= 0 && ed.items[j].s > x.s) { ed.items[j + 1] = ed.items[j]; j--; }
        ed.items[j + 1] = x;
    }
    long long cur = 0;
    for (int i = 0; i < ed.count; i++) {
        if (ed.items[i].s < cur) return 0;
        if (ed.items[i].s > (long long)len) return 0;
        out->append_n(src + cur, (size_t)(ed.items[i].s - cur));
        out->append(ed.items[i].text);
        cur = ed.items[i].e;
    }
    if (cur < (long long)len) out->append_n(src + cur, (size_t)((long long)len - cur));
    /* verify: parse the patched text and compare with the intended tree */
    int save_jsonc = g_jsonc;
    if (fmt == FMT_JSON || fmt == FMT_JSONC) g_jsonc = 1;
    char save_err[512];
    memcpy(save_err, g_err, sizeof(g_err));
    g_err[0] = 0;
    Node *re = parse_any(fmt, out->cstr(), out->size());
    g_jsonc = save_jsonc;
    memcpy(g_err, save_err, sizeof(g_err));
    if (re == (Node *)0) return 0;
    if (!node_equiv(fmt, re, work)) return 0;
    return 1;
}

static const char *UQ_USAGE =
    "uq reads, changes and converts YAML, JSON, XML, TOML, INI, CSV and TSV.\n"
    "\n"
    "Formats: json, yaml, toml, xml, jsonc, ini, csv, tsv\n"
    "\n"
    "Usage:\n"
    "  uq [flags] [expression] [file]...\n"
    "\n"
    "Examples:\n"
    "  uq '.stuff' file.yml                          print the node \"stuff\"\n"
    "  uq -i '.stuff = \"foo\"' file.yml               change a file in place, the rest stays as it is\n"
    "  uq -o json file.yml                           YAML to JSON\n"
    "  cat file.yml | uq '.a.b'                      read from a pipe\n"
    "  uq -n '.a.b = \"cat\"'                          make a new document\n"
    "\n"
    "Flags:\n"
    "  -i, --inplace                       change the file in place, in YAML, JSON, TOML and INI only what it has to\n"
    "      --reformat                      with -i, print the whole file again\n"
    "  -n, --null-input                    don't read any input\n"
    "  -p, --input-format FORMAT           yaml, json, jsonc, xml, toml, ini, csv or tsv (also --from)\n"
    "  -o, --output-format FORMAT          the same ones (also --to)\n"
    "  -I, --indent N                      spaces for each level (2)\n"
    "  -c, --compact                       JSON on one line; YAML lists not indented below their key\n"
    "  -r, --unwrap-scalar[=false]         print single values without quotes\n"
    "  -N, --no-doc                        don't print --- between documents\n"
    "  -0, --nul-output                    end every result with a NUL character\n"
    "  -e, --exit-status                   exit with 1 when all results are null or false, or there are none\n"
    "      --expression EXPRESSION         for expressions that look like a file\n"
    "      --from-file FILE                read the expression from a file\n"
    "  -h, --help\n"
    "  -V, --version\n"
    "\n"
    "Legacy commands are still accepted:\n"
    "  uq convert --from FMT --to FMT [FILE] [--indent N] [--compact]\n"
    "  uq get PATH [FILE] [--from FMT] [--compact] [--raw]\n"
    "\n"
    "What uq can't do yet ends with exit code 3.\n";

static int is_existing_file(const char *p) {
    struct stat st;
    if (stat(p, &st) != 0) return 0;
    return S_ISREG(st.st_mode) ? 1 : 0;
}

static int uq_fail(int code, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("Error: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    return code;
}

static int fmt_unsupported_flag(const char *name) {
    if (strncmp(name, "xml-", 4) == 0) return 1;
    if (strncmp(name, "lua-", 4) == 0) return 1;
    if (strncmp(name, "properties-", 11) == 0) return 1;
    if (strncmp(name, "security-", 9) == 0) return 1;
    if (strncmp(name, "shell-", 6) == 0) return 1;
    if (strncmp(name, "ini-", 4) == 0) return 1;
    if (strcmp(name, "split-exp") == 0 || strcmp(name, "split-exp-file") == 0) return 1;
    if (strcmp(name, "front-matter") == 0) return 1;
    if (strcmp(name, "yaml-fix-merge-anchor-to-spec") == 0) return 1;
    if (strcmp(name, "csv-auto-parse") == 0 || strcmp(name, "tsv-auto-parse") == 0) return 1;
    if (strcmp(name, "header-preprocess") == 0) return 1;
    if (strcmp(name, "string-interpolation") == 0) return 1;
    if (strcmp(name, "debug-node-info") == 0) return 1;
    return 0;
}

class UqOpts {
    int inplace;
    int null_input;
    int unwrap;
    int unwrap_set;
    int compact;
    int indent;
    int exit_status;
    int no_doc;
    int nul;
    int pretty;
    int reformat;
    int raw;
    Fmt input_fmt;
    Fmt output_fmt;
    const char *expr;
    const char *expr_file;
    std::vector<const char*> files;
    char csv_sep;

    UqOpts() {
        this->inplace = 0;
        this->null_input = 0;
        this->unwrap = 0;
        this->unwrap_set = 0;
        this->compact = 0;
        this->indent = 0;
        this->exit_status = 0;
        this->no_doc = 0;
        this->nul = 0;
        this->pretty = 0;
        this->reformat = 0;
        this->raw = 0;
        this->input_fmt = FMT_NONE;
        this->output_fmt = FMT_NONE;
        this->expr = (const char *)0;
        this->expr_file = (const char *)0;
        this->csv_sep = 0;
    }

    void add_file(const char *path) {
        this->files.push_back(path);
    }

    int nfiles(void) {
        return (int)this->files.size();
    }

    const char *file_at(int i) {
        return this->files.at(i);
    }
};

static int parse_docs(Fmt f, const char *src, size_t len, Node ***out_items, int *out_count) {
    if (f == FMT_YAML) {
        YamlDocs dl = YamlDocs();
        if (dl.parse(src, len) != 0) return -1;
        if (dl.count() == 0) {
            Node **arr = (Node **)doc_alloc(sizeof(Node *));
            arr[0] = node_null();
            *out_items = arr;
            *out_count = 1;
            return 0;
        }
        *out_items = dl.to_arena();
        *out_count = dl.count();
        return 0;
    }
    int save = g_jsonc;
    if (f == FMT_JSON || f == FMT_JSONC) g_jsonc = 1;
    Node *root = parse_any(f, src, len);
    g_jsonc = save;
    if (root == (Node *)0) return -1;
    Node **arr = (Node **)doc_alloc(sizeof(Node *));
    arr[0] = root;
    *out_items = arr;
    *out_count = 1;
    return 0;
}

static void output_result(Buf *out, Fmt fmt, Node *v, int indent, int compact, int raw, int unwrap_set, int unwrap, int nul) {
    size_t start = out->size();
    v = node_deref(v);
    int scalar = v == (Node *)0 || v->type == N_NULL || v->type == N_BOOL || v->type == N_INT || v->type == N_FLOAT || v->type == N_STR;
    if (raw && scalar) {
        node_to_text(out, v);
        out->append_ch('\n');
    } else if (fmt == FMT_YAML && unwrap_set && !unwrap && v != (Node *)0 && v->type == N_STR) {
        yaml_quote(out, v->sval == (char *)0 ? "" : v->sval);
        out->append_ch('\n');
    } else {
        write_any(fmt, v, out, indent > 0 ? indent : 2, compact || indent == 0);
    }
    if (nul) {
        size_t n = out->size();
        if (n > start && out->cstr()[n - 1] == '\n') {
            /* drop the newline and write a NUL terminator */
            char *tmp = doc_dup(out->cstr(), n - 1);
            out->reset();
            out->append_n(tmp, n - 1);
        }
        out->append_ch('\0');
    }
}

static const char *flags_help(void) { return UQ_USAGE; }

static int uq_new_main(int argc, char **argv) {
    UqOpts o = UqOpts();
    o.indent = 2;
    o.unwrap_set = 0;
    o.unwrap = 1;
    o.input_fmt = FMT_NONE;
    o.output_fmt = FMT_NONE;
    o.csv_sep = ',';
    std::vector<const char*> words;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) {
            for (i++; i < argc; i++) words.push_back(argv[i]);
            break;
        }
        if (a[0] == '-' && a[1] != 0) {
            if (a[1] == '-') {
                const char *name = a + 2;
                const char *val = nullptr;
                char namebuf[128];
                const char *eq = strchr(name, '=');
                if (eq != (const char *)0) {
                    size_t nl = (size_t)(eq - name);
                    if (nl >= sizeof(namebuf)) nl = sizeof(namebuf) - 1;
                    memcpy(namebuf, name, nl);
                    namebuf[nl] = 0;
                    name = namebuf;
                    val = eq + 1;
                }
                const char *need = "";
                if (strcmp(name, "help") == 0) { fputs(flags_help(), stdout); return 0; }
                if (strcmp(name, "version") == 0) { printf("uq %s\n", UQ_VERSION); return 0; }
                if (strcmp(name, "inplace") == 0) { o.inplace = 1; continue; }
                if (strcmp(name, "null-input") == 0) { o.null_input = 1; continue; }
                if (strcmp(name, "compact") == 0 || strcmp(name, "yaml-compact-seq-indent") == 0) { o.compact = 1; continue; }
                if (strcmp(name, "raw") == 0) { o.raw = 1; continue; }
                if (strcmp(name, "unwrap-scalar") == 0) {
                    o.unwrap_set = 1;
                    o.unwrap = 1;
                    if (val != (const char *)0 && (strcmp(val, "false") == 0 || strcmp(val, "0") == 0)) o.unwrap = 0;
                    continue;
                }
                if (strcmp(name, "exit-status") == 0) { o.exit_status = 1; continue; }
                if (strcmp(name, "no-doc") == 0) { o.no_doc = 1; continue; }
                if (strcmp(name, "nul-output") == 0) { o.nul = 1; continue; }
                if (strcmp(name, "pretty-print") == 0) { o.pretty = 1; continue; }
                if (strcmp(name, "reformat") == 0) { o.reformat = 1; continue; }
                if (strcmp(name, "output-format") == 0 || strcmp(name, "to") == 0) { need = "output-format"; }
                else if (strcmp(name, "input-format") == 0 || strcmp(name, "from") == 0) { need = "input-format"; }
                else if (strcmp(name, "indent") == 0) { need = "indent"; }
                else if (strcmp(name, "expression") == 0) { need = "expression"; }
                else if (strcmp(name, "from-file") == 0) { need = "from-file"; }
                else if (strcmp(name, "csv-separator") == 0) { need = "csv-separator"; }
                else if (fmt_unsupported_flag(name)) {
                    return uq_fail(3, "uq does not support --%s yet", name);
                } else {
                    return uq_fail(1, "unknown flag: --%s", name);
                }
                if (val == (const char *)0) {
                    if (i + 1 >= argc) return uq_fail(1, "flag needs an argument: --%s", name);
                    val = argv[++i];
                }
                if (strcmp(need, "output-format") == 0) {
                    Fmt f = fmt_from_name(val);
                    if (f == FMT_NONE) { if (fmt_is_supported_name(val)) return uq_fail(3, "uq does not support %s yet", val); return uq_fail(1, "unknown format '%s'", val); }
                    o.output_fmt = f;
                } else if (strcmp(need, "input-format") == 0) {
                    Fmt f = fmt_from_name(val);
                    if (f == FMT_NONE) { if (fmt_is_supported_name(val)) return uq_fail(3, "uq does not support %s yet", val); return uq_fail(1, "unknown format '%s'", val); }
                    o.input_fmt = f;
                } else if (strcmp(need, "indent") == 0) {
                    o.indent = atoi(val);
                    if (o.indent < 0) o.indent = 0;
                    o.reformat = 1;
                } else if (strcmp(need, "expression") == 0) {
                    o.expr = doc_dup_str(val);
                } else if (strcmp(need, "from-file") == 0) {
                    o.expr_file = doc_dup_str(val);
                } else if (strcmp(need, "csv-separator") == 0) {
                    o.csv_sep = val[0];
                }
                continue;
            }
            /* short flags, possibly clustered */
            for (int k = 1; a[k] != 0; k++) {
                char ch = a[k];
                if (ch == 'i') { o.inplace = 1; continue; }
                if (ch == 'n') { o.null_input = 1; continue; }
                if (ch == 'c') { o.compact = 1; continue; }
                if (ch == 'r') { o.raw = 1; o.unwrap_set = 1; o.unwrap = 1; continue; }
                if (ch == 'e') { o.exit_status = 1; continue; }
                if (ch == 'N') { o.no_doc = 1; continue; }
                if (ch == '0') { o.nul = 1; continue; }
                if (ch == 'P') { o.pretty = 1; continue; }
                if (ch == 'h') { fputs(flags_help(), stdout); return 0; }
                if (ch == 'V') { printf("uq %s\n", UQ_VERSION); return 0; }
                if (ch == 'o' || ch == 'p' || ch == 'I') {
                    const char *val = nullptr;
                    if (a[k + 1] != 0) { val = a + k + 1; k = (int)strlen(a) - 1; }
                    else {
                        if (i + 1 >= argc) return uq_fail(1, "flag needs an argument: -%c", ch);
                        val = argv[++i];
                    }
                    if (ch == 'o' || ch == 'p') {
                        Fmt f = fmt_from_name(val);
                        if (f == FMT_NONE) {
                            if (fmt_is_supported_name(val)) return uq_fail(3, "uq does not support %s yet", val);
                            return uq_fail(1, "unknown format '%s'", val);
                        }
                        if (ch == 'o') o.output_fmt = f; else o.input_fmt = f;
                    } else {
                        o.indent = atoi(val);
                        if (o.indent < 0) o.indent = 0;
                        o.reformat = 1;
                    }
                    break;
                }
                if (ch == 'C' || ch == 'M' || ch == 'f' || ch == 's') {
                    return uq_fail(3, "uq does not support -%c yet", ch);
                }
                return uq_fail(1, "unknown shorthand flag in %s", a);
            }
            continue;
        }
        words.push_back(a);
    }

    /* expression and files */
    const char *expr_src = nullptr;
    if (o.expr_file != (const char *)0) {
        size_t el = 0;
        char *es = read_all(o.expr_file, &el);
        if (es == (char *)0) return uq_fail(1, "open %s: cannot read", o.expr_file);
        expr_src = es;
    } else if (o.expr != (const char *)0) {
        expr_src = o.expr;
    }
    int wstart = 0;
    if (expr_src == (const char *)0 && (int)words.size() > 0 && strcmp(words.at(0), "-") != 0 && !is_existing_file(words.at(0))) {
        expr_src = doc_dup_str(words.at(0));
        wstart = 1;
    }
    if (expr_src == (const char *)0) expr_src = ".";
    for (int i = wstart; i < (int)words.size(); i++) {
        o.add_file(words.at(i));
    }
    if (o.null_input && o.nfiles() > 0) return uq_fail(1, "-n starts with nothing, it can't have files");
    if (o.inplace && o.nfiles() == 0) return uq_fail(1, "-i needs an expression and a file");
    if (!o.null_input && o.nfiles() == 0 && isatty(0)) {
        fputs(flags_help(), stdout);
        return 0;
    }

    /* formats */
    Fmt infmt = o.input_fmt;
    if (infmt == FMT_NONE) {
        if (o.nfiles() > 0) infmt = fmt_from_ext(o.file_at(0));
        if (infmt == FMT_NONE) infmt = FMT_YAML;
    }
    Fmt outfmt = o.output_fmt == FMT_NONE ? infmt : o.output_fmt;
    g_yaml_compact_seq = (o.compact && outfmt == FMT_YAML && !o.inplace) ? 1 : 0;

    /* expression parse */
    g_err[0] = 0;
    Expr *expr = expr_parse(expr_src, strlen(expr_src));
    if (expr == (Expr *)0) return uq_fail(1, "%s", g_err);

    int self_stdin_done = 0;
    int printed = 0, matched = 0;
    int last_printed_doc = -1;
    int seq_doc = 0;
    Buf out = Buf();
    int write_failed_parse = 0;

    int niter = o.null_input ? 1 : (o.nfiles() > 0 ? o.nfiles() : 1);
    for (int fi = 0; fi < niter; fi++) {
        const char *path = o.null_input ? "-" : (o.nfiles() > 0 ? o.file_at(fi) : "-");
        CPLUS_NULLABLE char *src = nullptr;
        size_t srclen = 0;
        const char *save_src = "";
        if (o.null_input) {
            src = doc_dup_str("");
            srclen = 0;
        } else {
            if (strcmp(path, "-") == 0) {
                if (self_stdin_done) { src = doc_dup_str(""); srclen = 0; }
                else { src = read_all("-", &srclen); self_stdin_done = 1; }
            } else {
                src = read_all(path, &srclen);
            }
            if (src == (char *)0) return uq_fail(1, "open %s: %s", path, g_err);
            save_src = src;
        }
        Node **docs = nullptr;
        int ndocs = 0;
        if (o.null_input) {
            docs = (Node **)doc_alloc(sizeof(Node *));
            docs[0] = node_null();
            ndocs = 1;
        } else {
            g_err[0] = 0;
                if (parse_docs(infmt, src, srclen, &docs, &ndocs) != 0) {
                return uq_fail(1, "%s: %s", path, g_err);
            }
        }
        if (docs == nullptr) return uq_fail(1, "%s: no documents", path);
        int exact_fmt = (infmt == FMT_YAML || infmt == FMT_JSON || infmt == FMT_JSONC || infmt == FMT_TOML || infmt == FMT_INI);
        if (o.inplace) {
            /* one document, one result -> exact edit when possible */
            if (ndocs == 1 && exact_fmt && !o.reformat && !o.pretty && !o.compact && o.indent == 2 && outfmt == infmt && o.unwrap == 1) {
                Node *orig = docs[0];
                Node *work = node_clone(orig);
                Env env;
                env.root = work;
                env.doc_index = 0;
                env.file_index = fi;
                g_err[0] = 0;
                Res r = ev(expr, &env, rval(work, nullptr));
                if (g_err[0] != 0 && r.count == 0) return uq_fail(1, "%s", g_err);
                if (r.count == 1 && patch_document(save_src, srclen, orig, r.items[0].v, infmt, &out)) {
                    FILE *f1 = fopen(path, "wb");
                    if (f1 == (FILE *)0) return uq_fail(1, "open %s: cannot write", path);
                    size_t nw1 = fwrite(out.cstr(), 1, out.size(), f1);
                    (void)nw1;
                    fclose(f1);
                    continue;
                }
                /* fall through to whole-file rewrite */
            }
            Buf whole = Buf();
            for (int di = 0; di < ndocs; di++) {
                Node *orig = docs[di];
                Node *work = node_clone(orig);
                Env env;
                env.root = work;
                env.doc_index = di;
                env.file_index = fi;
                g_err[0] = 0;
                Res r = ev(expr, &env, rval(work, nullptr));
                if (g_err[0] != 0 && r.count == 0) return uq_fail(1, "%s", g_err);
                for (int k = 0; k < r.count; k++) {
                    if (di > 0 || k > 0) {
                        if (outfmt == FMT_YAML && !o.no_doc) whole.append("---\n");
                    }
                    output_result(&whole, outfmt, r.items[k].v, o.indent, o.compact, o.raw, o.unwrap_set, o.unwrap, 0);
                }
            }
            FILE *f2 = fopen(path, "wb");
            if (f2 == (FILE *)0) return uq_fail(1, "open %s: cannot write", path);
            size_t nw2 = fwrite(whole.cstr(), 1, whole.size(), f2);
            (void)nw2;
            fclose(f2);
            continue;
        }
        for (int di = 0; di < ndocs; di++) {
            Node *orig = docs[di];
            Node *work = node_clone(orig);
            Env env;
            env.root = work;
            env.doc_index = di;
            env.file_index = fi;
            g_err[0] = 0;
            Res r = ev(expr, &env, rval(work, nullptr));
            if (g_err[0] != 0 && r.count == 0) {
                if (!o.inplace) fwrite(out.cstr(), 1, out.size(), stdout);
                return uq_fail(1, "%s", g_err);
            }
            for (int k = 0; k < r.count; k++) {
                if (outfmt == FMT_YAML && printed && seq_doc != last_printed_doc && !o.no_doc) out.append("---\n");
                output_result(&out, outfmt, r.items[k].v, o.indent, o.compact, o.raw, o.unwrap_set, o.unwrap, o.nul);
                printed++;
                last_printed_doc = seq_doc;
                if (node_truthy(r.items[k].v)) matched = 1;
            }
            seq_doc++;
        }
    }
    if (!o.inplace) {
        if (out.size() > 0) fwrite(out.cstr(), 1, out.size(), stdout);
        if (o.exit_status && !matched) return uq_fail(1, "no matches found");
    }
    return 0;
}

int main(int argc, char **argv) {
    g_doc_storage.init();
    g_doc = &g_doc_storage;
    if (argc < 2) {
        fputs(UQ_USAGE, stderr);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        fputs(UQ_USAGE, stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        printf("uq %s\n", UQ_VERSION);
        return 0;
    }
    if (strcmp(cmd, "mcp") == 0 || strcmp(cmd, "completion") == 0 || strcmp(cmd, "__complete") == 0) {
        return uq_fail(3, "uq does not support %s yet", cmd);
    }
    if (strcmp(cmd, "convert") == 0 || strcmp(cmd, "get") == 0) {
        int is_get = strcmp(cmd, "get") == 0;
        Fmt from = FMT_NONE, to = FMT_NONE;
        CPLUS_NULLABLE const char *file = nullptr;
        CPLUS_NULLABLE const char *path = nullptr;
        int indent = 2, compact = 0, raw = 0;
        for (int i = 2; i < argc; i++) {
            const char *a = argv[i];
            if (a == nullptr) continue;
            if ((strcmp(a, "--from") == 0 || strcmp(a, "-p") == 0) && i + 1 < argc) {
                from = fmt_from_name(argv[++i]);
                if (from == FMT_NONE) {
                    fprintf(stderr, "uq: error: unknown format '%s'\n", argv[i]);
                    return 2;
                }
            } else if ((strcmp(a, "--to") == 0 || strcmp(a, "-o") == 0) && i + 1 < argc) {
                to = fmt_from_name(argv[++i]);
                if (to == FMT_NONE) {
                    fprintf(stderr, "uq: error: unknown format '%s'\n", argv[i]);
                    return 2;
                }
            } else if (strcmp(a, "--indent") == 0 && i + 1 < argc) {
                indent = atoi(argv[++i]);
                if (indent < 0 || indent > 8) {
                    fprintf(stderr, "uq: error: --indent must be 0..8\n");
                    return 2;
                }
            } else if (strcmp(a, "--compact") == 0 || strcmp(a, "-c") == 0) {
                compact = 1;
                indent = 0;
            } else if (strcmp(a, "--raw") == 0 || strcmp(a, "-r") == 0) {
                raw = 1;
            } else if (a[0] == '-' && a[1] != 0 && strcmp(a, "-") != 0) {
                fprintf(stderr, "uq: error: unknown option '%s'\n", a);
                return 2;
            } else {
                if (is_get && path == (const char *)0) path = a;
                else if (file == (const char *)0) file = a;
                else {
                    fprintf(stderr, "uq: error: too many arguments ('%s')\n", a);
                    return 2;
                }
            }
        }
        if (is_get && path == (const char *)0) {
            fprintf(stderr, "uq: error: get requires a PATH\n");
            return 2;
        }
        if (strcmp(cmd, "convert") == 0 && to == FMT_NONE) {
            fprintf(stderr, "uq: error: convert requires --to FORMAT\n");
            return 2;
        }
        if (file == (const char *)0) file = "-";
        if (from == FMT_NONE) {
            from = strcmp(file, "-") == 0 ? FMT_JSON : fmt_from_ext(file);
            if (from == FMT_NONE) {
                fprintf(stderr, "uq: error: cannot infer input format from '%s'; pass --from\n", file);
                return 2;
            }
        }
        size_t len = 0;
        char *src = read_all(file, &len);
        if (src == (char *)0) {
            fprintf(stderr, "uq: error: %s\n", g_err);
            return 1;
        }
        Node *root = parse_any(from, src, len);
        if (root == (Node *)0) {
            fprintf(stderr, "uq: parse error: %s\n", g_err);
            return 1;
        }
        if (is_get) {
            Node *v = query_path(root, path);
            if (v == (Node *)0) {
                fprintf(stderr, "uq: %s\n", g_err);
                return 1;
            }
            Buf out = Buf();
            Fmt outfmt = to == FMT_NONE ? FMT_JSON : to;
            if (raw && v->type == N_STR) {
                out.append(v->sval == (char *)0 ? "" : v->sval);
                out.append_ch('\n');
            } else if (raw && v->type != N_STR && v->type != N_ARR && v->type != N_OBJ) {
                json_write(v, &out, 0, 0, 1);
                out.append_ch('\n');
            } else {
                write_any(outfmt, v, &out, indent > 0 ? indent : 2, compact || indent == 0);
            }
            size_t nw = fwrite(out.cstr(), 1, out.size(), stdout);
            (void)nw;
            return 0;
        }
        Buf out = Buf();
        write_any(to, root, &out, indent > 0 ? indent : 2, compact || indent == 0);
        size_t nw = fwrite(out.cstr(), 1, out.size(), stdout);
        (void)nw;
        return 0;
    }
    return uq_new_main(argc, argv);
}
