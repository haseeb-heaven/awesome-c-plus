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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include "cplus/cplus.h"
#include "stdlib/arena.hp"
/* Vector element type declared before the CTL include: the compiler emits the
 * vector<...> specialisation right after it. */
typedef struct {
    int indent;
    int line_no;
    char *text; /* trimmed content, no comment */
} YLine;

#include "stdlib/ctl/vector.hp"

#define UQ_VERSION "0.1.0"

/* ------------------------------------------------------------------ */
/* Error state                                                         */
/* ------------------------------------------------------------------ */

static char g_err[512];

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
        char tmp[1024];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        if (n < 0) return;
        size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1u;
        this->append_n(tmp, len);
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

static void *doc_alloc(size_t n) { return g_doc->alloc(n); }
static char *doc_dup(const char *s, size_t n) { return g_doc->dup(s, n); }
static char *doc_dup_str(const char *s) { return g_doc->dup_str(s); }

static void utf8_append(Buf *b, uint32_t cp) {
    if (cp < 0x80u) {
        b->append_ch((char)cp);
    } else if (cp < 0x800u) {
        b->append_ch((char)(0xC0u | (cp >> 6)));
        b->append_ch((char)(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        b->append_ch((char)(0xE0u | (cp >> 12)));
        b->append_ch((char)(0x80u | ((cp >> 6) & 0x3Fu)));
        b->append_ch((char)(0x80u | (cp & 0x3Fu)));
    } else {
        b->append_ch((char)(0xF0u | (cp >> 18)));
        b->append_ch((char)(0x80u | ((cp >> 12) & 0x3Fu)));
        b->append_ch((char)(0x80u | ((cp >> 6) & 0x3Fu)));
        b->append_ch((char)(0x80u | (cp & 0x3Fu)));
    }
}

/* ------------------------------------------------------------------ */
/* Node tree                                                           */
/* ------------------------------------------------------------------ */

typedef enum { N_NULL, N_BOOL, N_INT, N_FLOAT, N_STR, N_ARR, N_OBJ } NType;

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

/* ------------------------------------------------------------------ */
/* JSON parser                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
    int line;
    int col;
} Src;

static Src src_new(const char *s, size_t len) {
    Src p;
    p.s = s;
    p.len = len;
    p.pos = 0;
    p.line = 1;
    p.col = 1;
    return p;
}

static int src_peek(Src *p) {
    return p->pos < p->len ? (unsigned char)p->s[p->pos] : -1;
}

static int src_next(Src *p) {
    if (p->pos >= p->len) return -1;
    int c = (unsigned char)p->s[p->pos++];
    if (c == '\n') {
        p->line++;
        p->col = 1;
    } else {
        p->col++;
    }
    return c;
}

static void src_ws(Src *p) {
    while (p->pos < p->len) {
        int c = src_peek(p);
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') src_next(p);
        else break;
    }
}

static CPLUS_NULLABLE Node *jp_value(Src *p, int depth);

static CPLUS_NULLABLE char *jp_string(Src *p) {
    if (src_peek(p) != '"') {
        set_err("json line %d, col %d: expected string", p->line, p->col);
        return (char *)0;
    }
    src_next(p);
    /* fast path: no escapes, single allocation */
    size_t start = p->pos;
    size_t i = start;
    while (i < p->len) {
        char c = p->s[i];
        if (c == '"' || c == '\\' || c == '\n') break;
        i++;
    }
    if (i < p->len && p->s[i] == '"') {
        size_t n = i - start;
        p->col += (int)(n + 1);
        p->pos = i + 1;
        return doc_dup(p->s + start, n);
    }
    Buf b = Buf();
    b.append_n(p->s + start, i - start);
    p->pos = i;
    p->col += (int)(i - start);
    for (;;) {
        int c = src_next(p);
        if (c < 0) {
            set_err("json line %d, col %d: unterminated string", p->line, p->col);
            return (char *)0;
        }
        if (c == '"') break;
        if (c == '\n') {
            set_err("json line %d, col %d: newline inside string", p->line, p->col);
            return (char *)0;
        }
        if (c == '\\') {
            int e = src_next(p);
            if (e < 0) {
                set_err("json line %d, col %d: unterminated escape", p->line, p->col);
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
                    int h = src_next(p);
                    int d = -1;
                    if (h >= '0' && h <= '9') d = h - '0';
                    else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                    if (d < 0) {
                        set_err("json line %d, col %d: bad unicode escape", p->line, p->col);
                        return (char *)0;
                    }
                    cp = (cp << 4) | (uint32_t)d;
                }
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    if (src_peek(p) == '\\' && p->pos + 1 < p->len && p->s[p->pos + 1] == 'u') {
                        src_next(p);
                        src_next(p);
                        uint32_t lo = 0;
                        for (int k = 0; k < 4; k++) {
                            int h = src_next(p);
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
                set_err("json line %d, col %d: invalid escape '\\%c'", p->line, p->col, e);
                return (char *)0;
            }
        } else {
            b.append_ch((char)c);
        }
    }
    return doc_dup(b.cstr(), b.size());
}

static CPLUS_NULLABLE Node *jp_value(Src *p, int depth) {
    if (depth > 256) {
        set_err("json: nesting too deep");
        return (Node *)0;
    }
    src_ws(p);
    int c = src_peek(p);
    if (c < 0) {
        set_err("json line %d, col %d: unexpected end of input", p->line, p->col);
        return (Node *)0;
    }
    if (c == '{') {
        src_next(p);
        Node *obj = node_new(N_OBJ);
        src_ws(p);
        if (src_peek(p) == '}') {
            src_next(p);
            return obj;
        }
        for (;;) {
            src_ws(p);
            char *key = jp_string(p);
            if (key == (char *)0) return (Node *)0;
            src_ws(p);
            if (src_peek(p) != ':') {
                set_err("json line %d, col %d: expected ':' after key", p->line, p->col);
                return (Node *)0;
            }
            src_next(p);
            Node *val = jp_value(p, depth + 1);
            if (val == (Node *)0) return (Node *)0;
            val->key = key;
            node_add(obj, val);
            src_ws(p);
            int d = src_peek(p);
            if (d == ',') {
                src_next(p);
                src_ws(p);
                if (src_peek(p) == '}') {
                    set_err("json line %d, col %d: trailing comma in object", p->line, p->col);
                    return (Node *)0;
                }
                continue;
            }
            if (d == '}') {
                src_next(p);
                return obj;
            }
            set_err("json line %d, col %d: expected ',' or '}' in object", p->line, p->col);
            return (Node *)0;
        }
    }
    if (c == '[') {
        src_next(p);
        Node *arr = node_new(N_ARR);
        src_ws(p);
        if (src_peek(p) == ']') {
            src_next(p);
            return arr;
        }
        for (;;) {
            Node *val = jp_value(p, depth + 1);
            if (val == (Node *)0) return (Node *)0;
            node_add(arr, val);
            src_ws(p);
            int d = src_peek(p);
            if (d == ',') {
                src_next(p);
                src_ws(p);
                if (src_peek(p) == ']') {
                    set_err("json line %d, col %d: trailing comma in array", p->line, p->col);
                    return (Node *)0;
                }
                continue;
            }
            if (d == ']') {
                src_next(p);
                return arr;
            }
            set_err("json line %d, col %d: expected ',' or ']' in array", p->line, p->col);
            return (Node *)0;
        }
    }
    if (c == '"') {
        char *s = jp_string(p);
        if (s == (char *)0) return (Node *)0;
        Node *n = node_new(N_STR);
        n->sval = s;
        return n;
    }
    if (c == 't') {
        if (p->pos + 4 <= p->len && strncmp(p->s + p->pos, "true", 4) == 0) {
            for (int i = 0; i < 4; i++) src_next(p);
            return node_bool(1);
        }
        set_err("json line %d, col %d: invalid literal", p->line, p->col);
        return (Node *)0;
    }
    if (c == 'f') {
        if (p->pos + 5 <= p->len && strncmp(p->s + p->pos, "false", 5) == 0) {
            for (int i = 0; i < 5; i++) src_next(p);
            return node_bool(0);
        }
        set_err("json line %d, col %d: invalid literal", p->line, p->col);
        return (Node *)0;
    }
    if (c == 'n') {
        if (p->pos + 4 <= p->len && strncmp(p->s + p->pos, "null", 4) == 0) {
            for (int i = 0; i < 4; i++) src_next(p);
            return node_null();
        }
        set_err("json line %d, col %d: invalid literal", p->line, p->col);
        return (Node *)0;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        size_t start = p->pos;
        if (c == '-') src_next(p);
        if (src_peek(p) < '0' || src_peek(p) > '9') {
            set_err("json line %d, col %d: invalid number", p->line, p->col);
            return (Node *)0;
        }
        while (src_peek(p) >= '0' && src_peek(p) <= '9') src_next(p);
        int is_float = 0;
        if (src_peek(p) == '.') {
            is_float = 1;
            src_next(p);
            if (src_peek(p) < '0' || src_peek(p) > '9') {
                set_err("json line %d, col %d: invalid number fraction", p->line, p->col);
                return (Node *)0;
            }
            while (src_peek(p) >= '0' && src_peek(p) <= '9') src_next(p);
        }
        if (src_peek(p) == 'e' || src_peek(p) == 'E') {
            is_float = 1;
            src_next(p);
            if (src_peek(p) == '+' || src_peek(p) == '-') src_next(p);
            if (src_peek(p) < '0' || src_peek(p) > '9') {
                set_err("json line %d, col %d: invalid number exponent", p->line, p->col);
                return (Node *)0;
            }
            while (src_peek(p) >= '0' && src_peek(p) <= '9') src_next(p);
        }
        size_t n = p->pos - start;
        char tmp[128];
        if (n >= sizeof(tmp)) {
            set_err("json: number literal too long");
            return (Node *)0;
        }
        memcpy(tmp, p->s + start, n);
        tmp[n] = 0;
        if (is_float) return node_float(strtod(tmp, (char **)0));
        errno = 0;
        long long iv = strtoll(tmp, (char **)0, 10);
        if (errno == ERANGE) set_err("json line %d: integer overflow in '%s'", p->line, tmp);
        return node_int(iv);
    }
    set_err("json line %d, col %d: unexpected character '%c'", p->line, p->col, c);
    return (Node *)0;
}

static CPLUS_NULLABLE Node *json_parse(const char *src, size_t len) {
    Src p = src_new(src, len);
    Node *root = jp_value(&p, 0);
    if (root == (Node *)0) return (Node *)0;
    src_ws(&p);
    if (p.pos != p.len) {
        set_err("json line %d, col %d: trailing content after top-level value", p.line, p.col);
        return (Node *)0;
    }
    return root;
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

    void add(int indent, int line_no, const char *text, size_t len) {
        YLine yl;
        yl.indent = indent;
        yl.line_no = line_no;
        yl.text = doc_dup(text, len);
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

/* Parse map entries at exactly `indent` into obj. */
static int yaml_parse_map_into(YDoc *d, int *idx, int indent, Node *obj) {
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
        Node *val;
        (*idx)++;
        if (rlen > 0) {
            val = yaml_scalar(rest, rlen);
        } else if (*idx < nlines && d->at(*idx).indent > indent) {
            val = yaml_parse_node(d, idx, d->at(*idx).indent);
            if (val == (Node *)0) return -1;
        } else {
            val = node_null();
        }
        node_set(obj, key, val);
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
            int item_col = (int)(rest - cur.text); /* column of content in the original indentation */
            (*idx)++;
            Node *item;
            if (rlen == 0) {
                if (*idx < nlines && d->at(*idx).indent > indent) {
                    item = yaml_parse_node(d, idx, d->at(*idx).indent);
                    if (item == (Node *)0) return (Node *)0;
                } else {
                    item = node_null();
                }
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
                    Node *val;
                    if (vlen > 0) {
                        val = yaml_scalar(v, vlen);
                    } else if (*idx < nlines && d->at(*idx).indent > indent + 1) {
                        val = yaml_parse_node(d, idx, d->at(*idx).indent);
                        if (val == (Node *)0) return (Node *)0;
                    } else {
                        val = node_null();
                    }
                    node_set(item, key, val);
                    /* continuation lines of this map are indented to the key column */
                    if (*idx < nlines && d->at(*idx).indent > indent) {
                        int cont = d->at(*idx).indent;
                        if (cont >= indent + item_col && yaml_parse_map_into(d, idx, cont, item) != 0)
                            return (Node *)0;
                    }
                } else {
                    item = yaml_scalar(rest, rlen);
                }
            }
            node_add(arr, item);
        }
        return arr;
    }
    /* map */
    Node *obj = node_new(N_OBJ);
    if (yaml_parse_map_into(d, idx, indent, obj) != 0) return (Node *)0;
    return obj;
}

static CPLUS_NULLABLE Node *yaml_parse(const char *src, size_t len) {
    YDoc d = YDoc();
    size_t pos = 0;
    int line_no = 0;
    int doc_started = 0;
    while (pos < len) {
        size_t ls = pos;
        while (pos < len && src[pos] != '\n') pos++;
        size_t le = pos;
        if (pos < len) pos++;
        line_no++;
        if (le > ls && src[le - 1] == '\r') le--;
        size_t cut = yaml_strip_comment(src + ls, le - ls);
        size_t end = ls + cut;
        while (end > ls && (src[end - 1] == ' ' || src[end - 1] == '\t')) end--;
        int indent = 0;
        size_t i = ls;
        while (i < end && src[i] == ' ') { indent++; i++; }
        if (i < end && src[i] == '\t') {
            set_err("yaml line %d: tabs are not allowed for indentation", line_no);
            return (Node *)0;
        }
        if (i >= end) continue;
        size_t text_len = end - i;
        if (text_len == 3 && strncmp(src + i, "---", 3) == 0) {
            if (doc_started && d.count() > 0) {
                set_err("yaml line %d: multiple documents are not supported", line_no);
                return (Node *)0;
            }
            doc_started = 1;
            continue;
        }
        if (text_len == 3 && strncmp(src + i, "...", 3) == 0) continue;
        doc_started = 1;
        d.add(indent, line_no, src + i, text_len);
    }
    if (d.count() == 0) {
        set_err("yaml: empty document");
        return (Node *)0;
    }
    int idx = 0;
    Node *root = yaml_parse_node(&d, &idx, d.at(0).indent);
    if (root == (Node *)0) return (Node *)0;
    if (idx != d.count()) {
        set_err("yaml line %d: trailing content", d.at(idx).line_no);
        return (Node *)0;
    }
    d.drop();
    return root;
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
    case N_STR:
        if (yaml_plain_ok(n->sval)) b->append(n->sval);
        else yaml_quote(b, n->sval == (char *)0 ? "" : n->sval);
        break;
    default: b->append("null"); break;
    }
}

static void yaml_write(Node *n, Buf *b, int level);
static int yaml_is_container(Node *n) {
    return (n->type == N_ARR && n->count > 0) || (n->type == N_OBJ && n->count > 0);
}

static void yaml_write_map(Node *n, Buf *b, int level) {
    for (int i = 0; i < n->count; i++) {
        Node *v = n->items[i];
        b->repeat(' ', level * 2);
        const char *k = v->key == (char *)0 ? "" : v->key;
        if (yaml_plain_ok(k)) b->append(k);
        else yaml_quote(b, k);
        if (yaml_is_container(v)) {
            b->append(":\n");
            yaml_write(v, b, level + 1);
        } else if (v->type == N_ARR) {
            b->append(": []\n");
        } else if (v->type == N_OBJ) {
            b->append(": {}\n");
        } else {
            b->append(": ");
            yaml_scalar_out(b, v);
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
            b->repeat(' ', level * 2);
            if (yaml_is_container(v)) {
                if (v->type == N_OBJ) {
                    /* "- key: value" on the first entry, remaining entries aligned */
                    b->append("- ");
                    for (int k = 0; k < v->count; k++) {
                        Node *m = v->items[k];
                        if (k > 0) b->repeat(' ', level * 2 + 2);
                        const char *key = m->key == (char *)0 ? "" : m->key;
                        if (yaml_plain_ok(key)) b->append(key);
                        else yaml_quote(b, key);
                        if (yaml_is_container(m)) {
                            b->append(":\n");
                            yaml_write(m, b, level + 2);
                        } else if (m->type == N_ARR) {
                            b->append(": []\n");
                        } else if (m->type == N_OBJ) {
                            b->append(": {}\n");
                        } else {
                            b->append(": ");
                            yaml_scalar_out(b, m);
                            b->append_ch('\n');
                        }
                    }
                } else {
                    b->append("-\n");
                    yaml_write(v, b, level + 1);
                }
            } else if (v->type == N_ARR) {
                b->append("- []\n");
            } else if (v->type == N_OBJ) {
                b->append("- {}\n");
            } else {
                b->append("- ");
                yaml_scalar_out(b, v);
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

typedef struct {
    Src p;
} TomlReader;

static void toml_ws(TomlReader *r) {
    for (;;) {
        int c = src_peek(&r->p);
        if (c == ' ' || c == '\t' || c == '\r') src_next(&r->p);
        else break;
    }
}

static void toml_ws_nl(TomlReader *r) {
    for (;;) {
        int c = src_peek(&r->p);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') src_next(&r->p);
        else if (c == '#') {
            while (src_peek(&r->p) >= 0 && src_peek(&r->p) != '\n') src_next(&r->p);
        } else break;
    }
}

static void toml_skip_line(TomlReader *r) {
    while (src_peek(&r->p) >= 0 && src_peek(&r->p) != '\n') src_next(&r->p);
    if (src_peek(&r->p) == '\n') src_next(&r->p);
}

static int toml_bare_key_char(int c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

/* Read a (possibly dotted, possibly quoted) key. Returns an arena-owned dotted string. */
static CPLUS_NULLABLE char *toml_key(TomlReader *r) {
    Buf b = Buf();
    int first = 1;
    for (;;) {
        toml_ws(r);
        int c = src_peek(&r->p);
        if (!first) b.append_ch('.');
        first = 0;
        if (c == '"' || c == '\'') {
            int q = src_next(&r->p);
            Buf kb = Buf();
            while (src_peek(&r->p) >= 0 && src_peek(&r->p) != q) {
                int ch = src_next(&r->p);
                if (ch == '\\' && q == '"') {
                    int e = src_next(&r->p);
                    if (e == 'n') kb.append_ch('\n');
                    else if (e == 't') kb.append_ch('\t');
                    else if (e == 'r') kb.append_ch('\r');
                    else kb.append_ch((char)e);
                } else kb.append_ch((char)ch);
            }
            if (src_peek(&r->p) != q) {
                set_err("toml line %d: unterminated quoted key", r->p.line);
                return (char *)0;
            }
            src_next(&r->p);
            b.append_n(kb.cstr(), kb.size());
        } else {
            size_t s0 = r->p.pos;
            while (toml_bare_key_char(src_peek(&r->p))) src_next(&r->p);
            if (r->p.pos == s0) {
                set_err("toml line %d, col %d: expected key", r->p.line, r->p.col);
                return (char *)0;
            }
            b.append_n(r->p.s + s0, r->p.pos - s0);
        }
        toml_ws(r);
        if (src_peek(&r->p) == '.') {
            src_next(&r->p);
            continue;
        }
        break;
    }
    return doc_dup(b.cstr(), b.size());
}

static CPLUS_NULLABLE Node *toml_value(TomlReader *r, int depth);

static CPLUS_NULLABLE Node *toml_array(TomlReader *r, int depth) {
    Node *arr = node_new(N_ARR);
    src_next(&r->p); /* [ */
    for (;;) {
        toml_ws_nl(r);
        if (src_peek(&r->p) == ']') {
            src_next(&r->p);
            return arr;
        }
        if (src_peek(&r->p) < 0) {
            set_err("toml line %d: unterminated array", r->p.line);
            return (Node *)0;
        }
        Node *v = toml_value(r, depth + 1);
        if (v == (Node *)0) return (Node *)0;
        node_add(arr, v);
        toml_ws_nl(r);
        int c = src_peek(&r->p);
        if (c == ',') {
            src_next(&r->p);
            continue;
        }
        if (c == ']') {
            src_next(&r->p);
            return arr;
        }
        set_err("toml line %d, col %d: expected ',' or ']' in array", r->p.line, r->p.col);
        return (Node *)0;
    }
}

static CPLUS_NULLABLE Node *toml_inline_table(TomlReader *r, int depth) {
    Node *obj = node_new(N_OBJ);
    src_next(&r->p); /* { */
    for (;;) {
        toml_ws(r);
        if (src_peek(&r->p) == '}') {
            src_next(&r->p);
            return obj;
        }
        char *key = toml_key(r);
        if (key == (char *)0) return (Node *)0;
        toml_ws(r);
        if (src_peek(&r->p) != '=') {
            set_err("toml line %d, col %d: expected '=' after key", r->p.line, r->p.col);
            return (Node *)0;
        }
        src_next(&r->p);
        toml_ws(r);
        Node *v = toml_value(r, depth + 1);
        if (v == (Node *)0) return (Node *)0;
        node_set(obj, key, v);
        toml_ws(r);
        int c = src_peek(&r->p);
        if (c == ',') {
            src_next(&r->p);
            continue;
        }
        if (c == '}') {
            src_next(&r->p);
            return obj;
        }
        set_err("toml line %d, col %d: expected ',' or '}' in inline table", r->p.line, r->p.col);
        return (Node *)0;
    }
}

static CPLUS_NULLABLE Node *toml_value(TomlReader *r, int depth) {
    if (depth > 128) {
        set_err("toml: nesting too deep");
        return (Node *)0;
    }
    toml_ws(r);
    int c = src_peek(&r->p);
    if (c == '[') return toml_array(r, depth);
    if (c == '{') return toml_inline_table(r, depth);
    if (c == '"' || c == '\'') {
        int q = src_next(&r->p);
        Buf b = Buf();
        if (q == '"' && src_peek(&r->p) == '"' && r->p.pos + 1 < r->p.len && r->p.s[r->p.pos + 1] == '"') {
            /* multi-line basic string */
            src_next(&r->p);
            src_next(&r->p);
            if (src_peek(&r->p) == '\n') src_next(&r->p);
            for (;;) {
                int ch = src_next(&r->p);
                if (ch < 0) {
                    set_err("toml line %d: unterminated multi-line string", r->p.line);
                    return (Node *)0;
                }
                if (ch == '"' && src_peek(&r->p) == '"' && r->p.pos + 1 < r->p.len && r->p.s[r->p.pos + 1] == '"') {
                    src_next(&r->p);
                    src_next(&r->p);
                    break;
                }
                if (ch == '\\') {
                    int e = src_next(&r->p);
                    if (e == 'n') b.append_ch('\n');
                    else if (e == 't') b.append_ch('\t');
                    else if (e == '\n') { while (src_peek(&r->p) == ' ' || src_peek(&r->p) == '\n' || src_peek(&r->p) == '\t' || src_peek(&r->p) == '\r') src_next(&r->p); }
                    else b.append_ch((char)e);
                } else b.append_ch((char)ch);
            }
        } else {
            while (src_peek(&r->p) >= 0 && src_peek(&r->p) != q) {
                int ch = src_next(&r->p);
                if (ch == '\n') {
                    set_err("toml line %d: newline in string", r->p.line);
                    return (Node *)0;
                }
                if (ch == '\\' && q == '"') {
                    int e = src_next(&r->p);
                    if (e == 'n') b.append_ch('\n');
                    else if (e == 't') b.append_ch('\t');
                    else if (e == 'r') b.append_ch('\r');
                    else if (e == '\\') b.append_ch('\\');
                    else if (e == '"') b.append_ch('"');
                    else b.append_ch((char)e);
                } else b.append_ch((char)ch);
            }
            if (src_peek(&r->p) != q) {
                set_err("toml line %d: unterminated string", r->p.line);
                return (Node *)0;
            }
            src_next(&r->p);
        }
        return node_strn(b.cstr(), b.size());
    }
    if (c == 't' && strncmp(r->p.s + r->p.pos, "true", 4) == 0) {
        for (int i = 0; i < 4; i++) src_next(&r->p);
        return node_bool(1);
    }
    if (c == 'f' && strncmp(r->p.s + r->p.pos, "false", 5) == 0) {
        for (int i = 0; i < 5; i++) src_next(&r->p);
        return node_bool(0);
    }
    if (c == '-' || c == '+' || (c >= '0' && c <= '9')) {
        size_t s0 = r->p.pos;
        while (src_peek(&r->p) >= 0) {
            int d = src_peek(&r->p);
            if ((d >= '0' && d <= '9') || d == '+' || d == '-' || d == '.' || d == 'e' || d == 'E' ||
                d == '_' || d == 'x' || d == 'o' || d == 'b' || (d >= 'a' && d <= 'f') || (d >= 'A' && d <= 'F'))
                src_next(&r->p);
            else break;
        }
        size_t n = r->p.pos - s0;
        char tmp[128];
        if (n >= sizeof(tmp)) {
            set_err("toml line %d: number too long", r->p.line);
            return (Node *)0;
        }
        size_t k = 0;
        for (size_t i = 0; i < n; i++) {
            char ch = r->p.s[s0 + i];
            if (ch != '_') tmp[k++] = ch;
        }
        tmp[k] = 0;
        if (k == 0) {
            set_err("toml line %d: invalid number", r->p.line);
            return (Node *)0;
        }
        if (tmp[0] == '0' && (tmp[1] == 'x' || tmp[1] == 'o' || tmp[1] == 'b')) {
            int base = tmp[1] == 'x' ? 16 : (tmp[1] == 'o' ? 8 : 2);
            char *end = nullptr;
            long long v = strtoll(tmp + 2, &end, base);
            if (end == tmp + 2 || *end != 0) {
                set_err("toml line %d: invalid integer '%s'", r->p.line, tmp);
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
                set_err("toml line %d: invalid float '%s'", r->p.line, tmp);
                return (Node *)0;
            }
            return node_float(d);
        }
        char *end = nullptr;
        long long v = strtoll(tmp, &end, 10);
        if (end == tmp || *end != 0) {
            set_err("toml line %d: invalid integer '%s'", r->p.line, tmp);
            return (Node *)0;
        }
        return node_int(v);
    }
    set_err("toml line %d, col %d: unexpected character in value", r->p.line, r->p.col);
    return (Node *)0;
}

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
    TomlReader r;
    r.p = src_new(src, len);
    Node *root = node_new(N_OBJ);
    Node *cur = root;
    for (;;) {
        toml_ws_nl(&r);
        int c = src_peek(&r.p);
        if (c < 0) break;
        if (c == '[') {
            src_next(&r.p);
            int is_array = 0;
            if (src_peek(&r.p) == '[') {
                is_array = 1;
                src_next(&r.p);
            }
            char *key = toml_key(&r);
            if (key == (char *)0) return (Node *)0;
            toml_ws(&r);
            if (src_peek(&r.p) != ']') {
                set_err("toml line %d, col %d: expected ']' in table header", r.p.line, r.p.col);
                return (Node *)0;
            }
            src_next(&r.p);
            if (is_array) {
                if (src_peek(&r.p) != ']') {
                    set_err("toml line %d: expected ']]' in array-of-tables header", r.p.line);
                    return (Node *)0;
                }
                src_next(&r.p);
            }
            toml_ws(&r);
            if (src_peek(&r.p) == '#') toml_skip_line(&r);
            if (src_peek(&r.p) >= 0 && src_peek(&r.p) != '\n') {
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
        char *key = toml_key(&r);
        if (key == (char *)0) return (Node *)0;
        toml_ws(&r);
        if (src_peek(&r.p) != '=') {
            set_err("toml line %d, col %d: expected '=' after key '%s'", r.p.line, r.p.col, key);
            return (Node *)0;
        }
        src_next(&r.p);
        Node *val = toml_value(&r, 0);
        if (val == (Node *)0) return (Node *)0;
        toml_ws(&r);
        if (src_peek(&r.p) == '#') toml_skip_line(&r);
        else if (src_peek(&r.p) == '\n') src_next(&r.p);
        else if (src_peek(&r.p) >= 0) {
            set_err("toml line %d, col %d: unexpected trailing content", r.p.line, r.p.col);
            return (Node *)0;
        }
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
    if (print_header) {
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

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
    int line;
} XReader;

static int xr_startswith(XReader *x, const char *lit) {
    size_t n = strlen(lit);
    return x->pos + n <= x->len && strncmp(x->s + x->pos, lit, n) == 0;
}

static void xr_skip_ws(XReader *x) {
    while (x->pos < x->len && (x->s[x->pos] == ' ' || x->s[x->pos] == '\t' || x->s[x->pos] == '\n' || x->s[x->pos] == '\r')) {
        if (x->s[x->pos] == '\n') x->line++;
        x->pos++;
    }
}

static int xr_name(XReader *x, char *out, size_t cap) {
    size_t n = 0;
    while (x->pos < x->len && xml_name_char((unsigned char)x->s[x->pos])) {
        if (n + 1 < cap) out[n] = x->s[x->pos];
        n++;
        x->pos++;
    }
    if (n == 0) return -1;
    if (n >= cap) n = cap - 1;
    out[n] = 0;
    return 0;
}

static void xr_skip_misc(XReader *x) {
    for (;;) {
        xr_skip_ws(x);
        if (x->pos + 1 < x->len && x->s[x->pos] == '<' && x->s[x->pos + 1] == '?') {
            while (x->pos + 1 < x->len && !(x->s[x->pos] == '?' && x->s[x->pos + 1] == '>')) x->pos++;
            if (x->pos + 1 < x->len) x->pos += 2;
            continue;
        }
        if (x->pos + 3 < x->len && strncmp(x->s + x->pos, "<!--", 4) == 0) {
            x->pos += 4;
            while (x->pos + 2 < x->len && strncmp(x->s + x->pos, "-->", 3) != 0) {
                if (x->s[x->pos] == '\n') x->line++;
                x->pos++;
            }
            if (x->pos + 2 < x->len) x->pos += 3;
            continue;
        }
        if (x->pos + 8 < x->len && strncmp(x->s + x->pos, "<!DOCTYPE", 9) == 0) {
            while (x->pos < x->len && x->s[x->pos] != '>') x->pos++;
            if (x->pos < x->len) x->pos++;
            continue;
        }
        break;
    }
}

static CPLUS_NULLABLE Node *xml_element(XReader *x, int depth);

/* Wrap element content in the xml2json convention: attributes as @name, text as #text. */
static void xml_attach(XReader *x, Node *obj, const char *name, Node *content) {
    (void)x;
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

static CPLUS_NULLABLE Node *xml_element(XReader *x, int depth) {
    if (depth > 128) {
        set_err("xml line %d: nesting too deep", x->line);
        return (Node *)0;
    }
    if (!(x->pos < x->len && x->s[x->pos] == '<')) {
        set_err("xml line %d: expected '<'", x->line);
        return (Node *)0;
    }
    x->pos++;
    char tag[128];
    if (xr_name(x, tag, sizeof(tag)) != 0) {
        set_err("xml line %d: expected element name", x->line);
        return (Node *)0;
    }
    Node *attrs = node_new(N_OBJ);
    /* attributes */
    for (;;) {
        xr_skip_ws(x);
        if (x->pos >= x->len) {
            set_err("xml line %d: unterminated start tag <%s>", x->line, tag);
            return (Node *)0;
        }
        char c = x->s[x->pos];
        if (c == '>' || c == '/') break;
        char aname[128];
        if (xr_name(x, aname, sizeof(aname)) != 0) {
            set_err("xml line %d: expected attribute name in <%s>", x->line, tag);
            return (Node *)0;
        }
        xr_skip_ws(x);
        if (x->pos >= x->len || x->s[x->pos] != '=') {
            set_err("xml line %d: expected '=' after attribute '%s'", x->line, aname);
            return (Node *)0;
        }
        x->pos++;
        xr_skip_ws(x);
        if (x->pos >= x->len || (x->s[x->pos] != '"' && x->s[x->pos] != '\'')) {
            set_err("xml line %d: expected quoted value for attribute '%s'", x->line, aname);
            return (Node *)0;
        }
        char q = x->s[x->pos++];
        size_t vs = x->pos;
        while (x->pos < x->len && x->s[x->pos] != q) {
            if (x->s[x->pos] == '\n') x->line++;
            x->pos++;
        }
        if (x->pos >= x->len) {
            set_err("xml line %d: unterminated attribute value for '%s'", x->line, aname);
            return (Node *)0;
        }
        Buf ab = Buf();
        xml_unescape(x->s + vs, x->pos - vs, &ab);
        x->pos++;
        char ak[160];
        snprintf(ak, sizeof(ak), "@%s", aname);
        node_set(attrs, ak, node_strn(ab.cstr(), ab.size()));
    }
    int self_closing = 0;
    if (x->s[x->pos] == '/') {
        self_closing = 1;
        x->pos++;
    }
    if (x->pos >= x->len || x->s[x->pos] != '>') {
        set_err("xml line %d: expected '>' closing <%s>", x->line, tag);
        return (Node *)0;
    }
    x->pos++;
    Node *content;
    Buf text = Buf();
    Node *children = node_new(N_OBJ);
    int has_children = 0;
    if (!self_closing) {
        for (;;) {
            if (x->pos >= x->len) {
                set_err("xml line %d: unclosed element <%s>", x->line, tag);
                return (Node *)0;
            }
            if (x->s[x->pos] == '<') {
                if (x->pos + 3 < x->len && strncmp(x->s + x->pos, "<!--", 4) == 0) {
                    x->pos += 4;
                    while (x->pos + 2 < x->len && strncmp(x->s + x->pos, "-->", 3) != 0) {
                        if (x->s[x->pos] == '\n') x->line++;
                        x->pos++;
                    }
                    if (x->pos + 2 < x->len) x->pos += 3;
                    continue;
                }
                if (x->pos + 8 < x->len && strncmp(x->s + x->pos, "<![CDATA[", 9) == 0) {
                    x->pos += 9;
                    size_t cs = x->pos;
                    while (x->pos + 2 < x->len && strncmp(x->s + x->pos, "]]>", 3) != 0) {
                        if (x->s[x->pos] == '\n') x->line++;
                        x->pos++;
                    }
                    if (x->pos + 2 >= x->len) {
                        set_err("xml line %d: unterminated CDATA", x->line);
                        return (Node *)0;
                    }
                    text.append_n(x->s + cs, x->pos - cs);
                    x->pos += 3;
                    continue;
                }
                if (x->pos + 1 < x->len && x->s[x->pos + 1] == '/') {
                    /* closing tag */
                    x->pos += 2;
                    char close[128];
                    if (xr_name(x, close, sizeof(close)) != 0) {
                        set_err("xml line %d: expected closing tag name", x->line);
                        return (Node *)0;
                    }
                    xr_skip_ws(x);
                    if (x->pos >= x->len || x->s[x->pos] != '>') {
                        set_err("xml line %d: expected '>' in </%s>", x->line, close);
                        return (Node *)0;
                    }
                    x->pos++;
                    if (strcmp(close, tag) != 0) {
                        set_err("xml line %d: mismatched closing tag </%s> for <%s>", x->line, close, tag);
                        return (Node *)0;
                    }
                    break;
                }
                Node *child = xml_element(x, depth + 1);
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
            size_t ts = x->pos;
            while (x->pos < x->len && x->s[x->pos] != '<') {
                if (x->s[x->pos] == '\n') x->line++;
                x->pos++;
            }
            xml_unescape(x->s + ts, x->pos - ts, &text);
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

/* The XML root element name is carried in the root node's `key`. */
static CPLUS_NULLABLE Node *xml_parse_root(const char *src, size_t len) {
    XReader x;
    x.s = src;
    x.len = len;
    x.pos = 0;
    x.line = 1;
    xr_skip_misc(&x);
    Node *content = xml_element(&x, 0);
    if (content == (Node *)0) return (Node *)0;
    xr_skip_misc(&x);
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

typedef enum { FMT_NONE, FMT_JSON, FMT_YAML, FMT_TOML, FMT_XML } Fmt;

static Fmt fmt_from_name(const char *s) {
    if (strcmp(s, "json") == 0) return FMT_JSON;
    if (strcmp(s, "yaml") == 0 || strcmp(s, "yml") == 0) return FMT_YAML;
    if (strcmp(s, "toml") == 0) return FMT_TOML;
    if (strcmp(s, "xml") == 0) return FMT_XML;
    return FMT_NONE;
}

static Fmt fmt_from_ext(const char *path) {
    const char *dot = strrchr(path, '.');
    if (dot == (const char *)0) return FMT_NONE;
    dot++;
    if (strcmp(dot, "json") == 0) return FMT_JSON;
    if (strcmp(dot, "yaml") == 0 || strcmp(dot, "yml") == 0) return FMT_YAML;
    if (strcmp(dot, "toml") == 0) return FMT_TOML;
    if (strcmp(dot, "xml") == 0) return FMT_XML;
    return FMT_NONE;
}

static const char *fmt_name(Fmt f) {
    switch (f) {
    case FMT_JSON: return "json";
    case FMT_YAML: return "yaml";
    case FMT_TOML: return "toml";
    case FMT_XML: return "xml";
    default: return "?";
    }
}

static CPLUS_NULLABLE Node *parse_any(Fmt f, const char *src, size_t len) {
    if (f == FMT_JSON) return json_parse(src, len);
    if (f == FMT_YAML) return yaml_parse(src, len);
    if (f == FMT_TOML) return toml_parse(src, len);
    if (f == FMT_XML) return xml_parse_root(src, len);
    set_err("unsupported input format");
    return (Node *)0;
}

static void write_any(Fmt f, Node *root, Buf *out, int indent, int compact) {
    if (f == FMT_JSON) {
        json_write(root, out, indent, 0, compact);
        out->append_ch('\n');
    } else if (f == FMT_YAML) {
        yaml_write(root, out, 0);
    } else if (f == FMT_TOML) {
        toml_write(root, out);
    } else if (f == FMT_XML) {
        xml_write(root, out);
    }
}

static const char *UQ_USAGE =
    "uq - streaming converter and query tool for JSON, YAML, TOML and XML\n"
    "\n"
    "Usage:\n"
    "  uq convert --from FMT --to FMT [FILE] [--indent N] [--compact]\n"
    "  uq get PATH [FILE] [--from FMT] [--compact] [--raw]\n"
    "  uq --version | --help\n"
    "\n"
    "Formats: json, yaml, toml, xml. FILE may be '-' for stdin; when omitted or\n"
    "when --from is absent, the format is inferred from the file extension.\n"
    "Paths use dots and bracketed indexes: 'users[0].name'.\n";

int main(int argc, char **argv) {
    Doc doc = Doc();
    g_doc = &doc;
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
    if (strcmp(cmd, "convert") == 0 || strcmp(cmd, "get") == 0) {
        int is_get = strcmp(cmd, "get") == 0;
        Fmt from = FMT_NONE, to = FMT_NONE;
        CPLUS_NULLABLE const char *file = nullptr;
        CPLUS_NULLABLE const char *path = nullptr;
        int indent = 2, compact = 0, raw = 0;
        for (int i = 2; i < argc; i++) {
            const char *a = argv[i];
            if (strcmp(a, "--from") == 0 && i + 1 < argc) {
                from = fmt_from_name(argv[++i]);
                if (from == FMT_NONE) {
                    fprintf(stderr, "uq: error: unknown format '%s'\n", argv[i]);
                    return 2;
                }
            } else if (strcmp(a, "--to") == 0 && i + 1 < argc) {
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
            } else if (strcmp(a, "--compact") == 0) {
                compact = 1;
                indent = 0;
            } else if (strcmp(a, "--raw") == 0) {
                raw = 1;
            } else if (a[0] == '-' && a[1] != 0 && strcmp(a, "-") != 0) {
                fprintf(stderr, "uq: error: unknown option '%s'\n", a);
                return 2;
            } else {
                /* positional: first is PATH for get, then FILE */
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
    fprintf(stderr, "uq: error: unknown command '%s'\n", cmd);
    fputs(UQ_USAGE, stderr);
    return 2;
}
