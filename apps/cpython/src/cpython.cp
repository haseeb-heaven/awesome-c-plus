/*
 * cpython — a zero-copy Python 3 lexer + parser written in C+.
 *
 * Every token and every AST literal/name is a Slice {ptr, len} pointing into
 * the source buffer that is read once and never copied. AST nodes come from a
 * chunked bump arena, so a parse does a handful of malloc() calls in total.
 *
 * CLI:  cpython [--json|--sexp|--tokens|--stats] [file.py|-]
 */
#include <cplus/cplus.h>

#include "stdlib/arena.hp"
#include "stdlib/error.hp"
#include "stdlib/ctl/string.hp"
#include "stdlib/string.hp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* safe slices (Slice), arena, text buffer                       */
/* ------------------------------------------------------------------ */

#define AST_ARENA_BYTES ((size_t)16u * 1024u * 1024u)
#define SRC_ARENA_BYTES ((size_t)4u * 1024u * 1024u)

/* borrowed view over source bytes (ptr + len; no copy, no owner) */
class Slice {
    const char *p;
    int len;

    Slice(void) { this->p = nullptr; this->len = 0; }
    Slice(const char *ptr, int n) { this->p = ptr; this->len = n; }

    int eq(const char *lit) {
        int n = (int)strlen(lit);
        if (this->len != n) return 0;
        return memcmp(this->p, lit, (size_t)n) == 0 ? 1 : 0;
    }
};

static Slice slice_cstr(const char *p) { return Slice(p, (int)strlen(p)); }

/* bump arena over the stdlib arena: every AST node and lookup array lives here */
class AstArena {
    stdlib_arena mem;
    int ready;

    AstArena(size_t bytes) {
        error e = error();
        this->ready = 0;
        if (stdlib_arena_init(&this->mem, bytes, &e) == STDLIB_OK) this->ready = 1;
    }

    int is_ready(void) { return this->ready; }

    char *read_all(FILE *fp, int *out_len);

    void *alloc(size_t n) {
        error e = error();
        void *p = stdlib_arena_alloc(&this->mem, n, 16, &e);
        if (p == nullptr) { fprintf(stderr, "cpython: out of memory\n"); exit(2); }
        return p;
    }

    void reset(void) {
        error e = error();
        stdlib_arena_do_reset(&this->mem, &e);
    }

    void drop(void) {
        error e = error();
        stdlib_arena_destroy(&this->mem, &e);
    }
};

static AstArena *g_ast = nullptr;
static AstArena g_ast_storage;

static void *arena_alloc(size_t n) { return g_ast->alloc(n); }
static void arena_reset(void) { g_ast->reset(); }

/* growable output text: arena-backed CTL string<arena> */
static void buf_putn(string<arena> *b, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) b->push(s[i]);
}
static void buf_puts(string<arena> *b, const char *s) { b->append(s); }
static void buf_putc(string<arena> *b, char c) { b->push(c); }
static void buf_putint(string<arena> *b, long v) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%ld", v);
    b->append(tmp);
}

/* ------------------------------------------------------------------ */
/* diagnostics                                                         */
/* ------------------------------------------------------------------ */

static const char *g_file = "<stdin>";
static int g_line_shift = 0;   /* offsets applied to f-string sub-parse errors */
static int g_col_shift = 0;

static void syntax_die(int line, int col, const char *fmt, ...) {
    va_list ap;
    if (line == 1) col += g_col_shift;
    line += g_line_shift;
    fprintf(stderr, "%s:%d:%d: SyntaxError: ", g_file, line, col);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

/* ------------------------------------------------------------------ */
/* lexer                                                               */
/* ------------------------------------------------------------------ */

typedef enum {
    T_EOF = 0, T_NAME, T_NUMBER, T_STRING, T_OP, T_KEYWORD,
    T_NEWLINE, T_INDENT, T_DEDENT
} TokKind;

class Token {
    TokKind kind;
    Slice text;
    int line;
    int col;

    Token(void) {
        this->kind = T_EOF;
        this->line = 0;
        this->col = 0;
    }

    Token(TokKind k, Slice s, int l, int c) {
        this->kind = k;
        this->text = s;
        this->line = l;
        this->col = c;
    }

    void text_pos(int offset, int *out_line, int *out_col);
};

class TokVec {
    Token *v;
    int n;
    int cap;

    TokVec(void) {
        this->v = nullptr;
        this->n = 0;
        this->cap = 0;
    }

    void drop(void) { }

    int size(void) { return this->n; }

    Token at(int i) { return this->v[i]; }

    Token *ptr(int i) { return &this->v[i]; }

    Token *data(void) { return this->v; }

    void push(TokKind k, Slice s, int line, int col) {
        if (this->n == this->cap) {
            int nc = this->cap ? this->cap * 2 : 256;
            Token *nv = (Token *)arena_alloc(sizeof(Token) * (size_t)nc);
            for (int i = 0; i < this->n; i++) nv[i] = this->v[i];
            this->v = nv;
            this->cap = nc;
        }
        Token *t = &this->v[this->n++];
        t->kind = k; t->text = s; t->line = line; t->col = col;
    }

    void print(void);
};

static const char *const KEYWORDS[] = {
    "False", "None", "True", "and", "as", "assert", "async", "await", "break",
    "class", "continue", "def", "del", "elif", "else", "except", "finally",
    "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal",
    "not", "or", "pass", "raise", "return", "try", "while", "with", "yield", nullptr
};

static int is_keyword(Slice s) {
    for (int i = 0; KEYWORDS[i]; i++)
        if (s.eq(KEYWORDS[i])) return 1;
    return 0;
}

static const char *const OPS3[] = { "**=", "//=", ">>=", "<<=", "...", nullptr };
static const char *const OPS2[] = {
    "**", "//", "==", "!=", "<=", ">=", "<<", ">>", "+=", "-=", "*=", "/=",
    "%=", "&=", "|=", "^=", "@=", "->", ":=", nullptr
};
static const char *const OPS1 = "()[]{}:,.;=+-*/%|&^~<>@";

class Lex {
    const char *src;
    int len, pos;
    int line, line_start;
    int nindent;
    int indents[1024];
    int depth;       /* bracket nesting; newlines inside brackets are ignored */
    int at_bol;      /* next token starts a logical line */

    Lex(const char *src, int len) {
        this->src = src;
        this->len = len;
        this->pos = 0;
        this->line = 1;
        this->line_start = 0;
        this->nindent = 0;
        this->depth = 0;
        this->at_bol = 1;
    }

    void drop(void) { }

    int lex_string(int line, int col, int start);
    int lex_number(int line, int col);
    void run(TokVec *tv);
};

static int is_ident_start(unsigned char c) { return isalpha(c) || c == '_' || c >= 0x80; }
static int is_ident_cont(unsigned char c) { return isalnum(c) || c == '_' || c >= 0x80; }

static int string_prefix_len(const char *s, int i, int n) {
    /* returns length of a valid string prefix starting at i (0 if none) */
    int j = i, k = 0;
    while (j < n && k < 2) {
        char c = (char)tolower((unsigned char)s[j]);
        if (c == 'r' || c == 'b' || c == 'f' || c == 'u' || c == 't') { j++; k++; }
        else break;
    }
    if (j < n && (s[j] == '\'' || s[j] == '"')) return j - i;
    return -1;
}

/* Scan a replacement field expression: starts just after '{' and returns the
   index just past the matching '}'.  Handles nested brackets, nested strings
   (including same-quote f-strings, PEP 701) and comments.  Returns -1 when the
   input ends first. */
static int scan_fexpr(const char *src, int n, int i);

static int scan_string(const char *src, int n, int qpos, int is_fmt, int *pline) {
    char q = src[qpos];
    int triple = (qpos + 2 < n && src[qpos + 1] == q && src[qpos + 2] == q);
    int i = qpos + (triple ? 3 : 1);
    while (i < n) {
        char c = src[i];
        if (c == '\\') {
            if (i + 1 < n && src[i + 1] == '\n') (*pline)++;
            i += 2;
            continue;
        }
        if (is_fmt && c == '{') {
            if (i + 1 < n && src[i + 1] == '{') { i += 2; continue; }
            i = scan_fexpr(src, n, i + 1);
            if (i < 0) return -1;
            continue;
        }
        if (is_fmt && c == '}' && i + 1 < n && src[i + 1] == '}') { i += 2; continue; }
        if (c == q) {
            if (!triple) return i + 1;
            if (i + 2 < n && src[i + 1] == q && src[i + 2] == q) return i + 3;
        }
        if (c == '\n') (*pline)++;
        i++;
    }
    return -1;
}

static int expr_string_prefix(const char *src, int j, int start) {
    int len = j - start;
    if (len < 1 || len > 2) return 0;
    for (int k = start; k < j; k++) {
        char c = (char)tolower((unsigned char)src[k]);
        if (!(c == 'r' || c == 'b' || c == 'f' || c == 'u' || c == 't')) return 0;
    }
    for (int k = start; k < j; k++) {
        char c = (char)tolower((unsigned char)src[k]);
        if (c == 'f' || c == 't') return 1;
    }
    return 2;
}

static int scan_fexpr(const char *src, int n, int i) {
    int depth = 1;
    while (i < n) {
        char c = src[i];
        if (c == '\\') { i += 2; continue; }
        if (c == '\'' || c == '"') {
            int l = 0;
            i = scan_string(src, n, i, 0, &l);
            if (i < 0) return -1;
            continue;
        }
        if (is_ident_start((unsigned char)c)) {
            int j = i;
            while (j < n && is_ident_cont((unsigned char)src[j])) j++;
            if (j < n && (src[j] == '\'' || src[j] == '"')) {
                int pfx = expr_string_prefix(src, j, i);
                if (pfx > 0) {
                    int l = 0;
                    i = scan_string(src, n, j, pfx == 1, &l);
                    if (i < 0) return -1;
                    continue;
                }
            }
            i = j;
            continue;
        }
        if (c == '{' || c == '(' || c == '[') { depth++; i++; continue; }
        if (c == '}' || c == ')' || c == ']') {
            if (c == '}' && depth == 1) return i + 1;
            depth--;
            i++;
            continue;
        }
        i++;
    }
    return -1;
}

int Lex::lex_string(int line, int col, int start) {
    const char *src = this->src;
    int n = this->len;
    int p = start;
    while (p < n && src[p] != '\'' && src[p] != '"') p++;
    if (p >= n) syntax_die(line, col, "unterminated string literal");
    int is_fmt = 0;
    for (int k = start; k < p; k++) {
        char c = (char)tolower((unsigned char)src[k]);
        if (c == 'f' || c == 't') is_fmt = 1;
    }
    if (is_fmt) {
        int l = this->line;
        int end = scan_string(src, n, p, 1, &l);
        if (end < 0) syntax_die(line, col, "unterminated string literal");
        /* re-scan the prefix up to p for newlines (never any, but keep exact) */
        this->line = l;
        int ls = end - 1;
        while (ls > p && src[ls] != '\n') ls--;
        this->line_start = (src[ls] == '\n') ? ls + 1 : this->line_start;
        this->pos = end;
        return end - start;
    }
    char q = src[p];
    int triple = (p + 2 < n && src[p + 1] == q && src[p + 2] == q);
    int i = p + (triple ? 3 : 1);
    if (i > n) syntax_die(line, col, "unterminated string literal");
    while (i < n) {
        char c = src[i];
        if (c == '\\') {
            if (i + 1 < n && src[i + 1] == '\n') { this->line++; this->line_start = i + 2; }
            i += 2;
            continue;
        }
        if (c == q) {
            if (!triple) { i++; this->pos = i; return i - start; }
            if (i + 2 < n && src[i + 1] == q && src[i + 2] == q) { i += 3; this->pos = i; return i - start; }
            i++;
            continue;
        }
        if (c == '\n') {
            if (!triple) syntax_die(line, col, "unterminated string literal");
            this->line++; this->line_start = i + 1;
            i++;
            continue;
        }
        i++;
    }
    syntax_die(line, col, "unterminated string literal");
    return 0;
}

int Lex::lex_number(int line, int col) {
    const char *src = this->src;
    int n = this->len, s = this->pos, i = s;
    if (src[i] == '0' && i + 1 < n &&
        (src[i + 1] == 'x' || src[i + 1] == 'X' || src[i + 1] == 'b' ||
         src[i + 1] == 'B' || src[i + 1] == 'o' || src[i + 1] == 'O')) {
        i += 2;
        int digits = 0;
        while (i < n) {
            if (isxdigit((unsigned char)src[i])) { digits++; i++; }
            else if (src[i] == '_') i++;
            else break;
        }
        if (digits == 0) syntax_die(line, col, "invalid number literal");
    } else {
        while (i < n && (isdigit((unsigned char)src[i]) || src[i] == '_')) i++;
        if (i < n && src[i] == '.' && !(i + 1 < n && src[i + 1] == '.')) {
            i++;
            while (i < n && (isdigit((unsigned char)src[i]) || src[i] == '_')) i++;
        }
        if (i < n && (src[i] == 'e' || src[i] == 'E')) {
            int j = i + 1;
            if (j < n && (src[j] == '+' || src[j] == '-')) j++;
            if (j < n && isdigit((unsigned char)src[j])) {
                i = j;
                while (i < n && (isdigit((unsigned char)src[i]) || src[i] == '_')) i++;
            } else syntax_die(line, col, "invalid number literal");
        }
        if (i < n && (src[i] == 'j' || src[i] == 'J')) i++;
    }
    if (i < n && (is_ident_start((unsigned char)src[i]))) syntax_die(line, col, "invalid number literal");
    this->pos = i;
    return i - s;
}

void Lex::run(TokVec *tv) {
    const char *src = this->src;
    int n = this->len;
    this->indents[0] = 0;
    this->nindent = 1;
    this->at_bol = 1;

    for (;;) {
        if (this->at_bol) {
            int col = 0, p = this->pos;
            while (p < n) {
                if (src[p] == ' ') { col++; p++; }
                else if (src[p] == '\t') { col = (col / 8 + 1) * 8; p++; }
                else if (src[p] == '\f') { col = 0; p++; }
                else break;
            }
            if (p >= n) { this->pos = p; break; }
            if (src[p] == '\n' || src[p] == '\r') {
                p++; if (p < n && src[p - 1] == '\r' && src[p] == '\n') p++;
                this->pos = p; this->line++; this->line_start = p;
                continue;
            }
            if (src[p] == '#') {
                while (p < n && src[p] != '\n' && src[p] != '\r') p++;
                if (p < n) { if (src[p] == '\r' && p + 1 < n && src[p + 1] == '\n') p++; p++; }
                this->pos = p; this->line++; this->line_start = p;
                continue;
            }
            int top = this->indents[this->nindent - 1];
            if (col > top) {
                this->indents[this->nindent++] = col;
                tv->push(T_INDENT, Slice(src + p, 0), this->line, p - this->line_start + 1);
            } else if (col < top) {
                while (this->nindent > 1 && this->indents[this->nindent - 1] > col) {
                    this->nindent--;
                    tv->push(T_DEDENT, Slice(src + p, 0), this->line, p - this->line_start + 1);
                }
                if (this->indents[this->nindent - 1] != col)
                    syntax_die(this->line, p - this->line_start + 1,
                               "unindent does not match any outer indentation level");
            }
            this->pos = p;
            this->at_bol = 0;
        }

        /* skip blanks */
        while (this->pos < n && (src[this->pos] == ' ' || src[this->pos] == '\t' || src[this->pos] == '\f'))
            this->pos++;
        if (this->pos >= n) break;

        char c = src[this->pos];
        int line = this->line;
        int col = this->pos - this->line_start + 1;

        if (c == '#') {
            while (this->pos < n && src[this->pos] != '\n' && src[this->pos] != '\r') this->pos++;
            continue;
        }
        if (c == '\\') {
            int q = this->pos + 1;
            if (q < n && src[q] == '\r') q++;
            if (q < n && src[q] == '\n') {
                this->pos = q + 1;
                this->line++;
                this->line_start = this->pos;
                continue;
            }
            syntax_die(line, col, "unexpected character after line continuation character");
        }
        if (c == '\n' || c == '\r') {
            int p = this->pos;
            if (c == '\r' && p + 1 < n && src[p + 1] == '\n') p += 2; else p++;
            this->pos = p;
            this->line++;
            this->line_start = p;
            if (this->depth == 0) {
                if (tv->size() > 0) {
                    TokKind lk = tv->at(tv->size() - 1).kind;
                    if (lk != T_NEWLINE && lk != T_INDENT && lk != T_DEDENT)
                        tv->push(T_NEWLINE, Slice(src + (p - 1), 1), line, col);
                }
                this->at_bol = 1;
            }
            continue;
        }

        /* string with prefix, or identifier */
        int pref = string_prefix_len(src, this->pos, n);
        if (pref >= 0) {
            int start = this->pos;
            int len = this->lex_string(line, col, this->pos);
            tv->push(T_STRING, Slice(src + start, len), line, col);
            continue;
        }
        if (is_ident_start((unsigned char)c)) {
            int start = this->pos, i = this->pos;
            while (i < n && is_ident_cont((unsigned char)src[i])) i++;
            Slice s = Slice(src + start, i - start);
            this->pos = i;
            tv->push(is_keyword(s) ? T_KEYWORD : T_NAME, s, line, col);
            continue;
        }
        if (isdigit((unsigned char)c) || (c == '.' && this->pos + 1 < n && isdigit((unsigned char)src[this->pos + 1]))) {
            int start = this->pos;
            int len = this->lex_number(line, col);
            tv->push(T_NUMBER, Slice(src + start, len), line, col);
            continue;
        }

        /* operators */
        int matched = 0;
        for (int k = 0; OPS3[k] && !matched; k++) {
            if (this->pos + 3 <= n && memcmp(src + this->pos, OPS3[k], 3) == 0) {
                tv->push(T_OP, Slice(src + this->pos, 3), line, col);
                this->pos += 3; matched = 1;
            }
        }
        for (int k = 0; OPS2[k] && !matched; k++) {
            if (this->pos + 2 <= n && memcmp(src + this->pos, OPS2[k], 2) == 0) {
                tv->push(T_OP, Slice(src + this->pos, 2), line, col);
                this->pos += 2; matched = 1;
            }
        }
        if (!matched && strchr(OPS1, c)) {
            tv->push(T_OP, Slice(src + this->pos, 1), line, col);
            this->pos += 1;
            if (c == '(' || c == '[' || c == '{') this->depth++;
            else if (c == ')' || c == ']' || c == '}') { if (this->depth > 0) this->depth--; }
            matched = 1;
        }
        if (!matched) syntax_die(line, col, "invalid character '%c' (0x%02x)", c, (unsigned char)c);
    }

    /* end of input */
    if (tv->size() > 0) {
        TokKind lk = tv->at(tv->size() - 1).kind;
        if (lk != T_NEWLINE && lk != T_INDENT && lk != T_DEDENT)
            tv->push(T_NEWLINE, Slice(src + n, 0), this->line, 1);
    }
    while (this->nindent > 1) {
        this->nindent--;
        tv->push(T_DEDENT, Slice(src + n, 0), this->line, 1);
    }
    tv->push(T_EOF, Slice(src + n, 0), this->line, 1);
}

/* ------------------------------------------------------------------ */
/* AST                                                                 */
/* ------------------------------------------------------------------ */

typedef struct Node Node;

class Field {
    const char *key;
    int kind;            /* 0 str, 1 node, 2 list, 3 bool, 4 list of strings */
    Slice str;
    Node *node;
    Node **items;
    int n, cap;
    int b;
    Slice *strs;
    int sn, scap;

    void add_str(Slice s);
    void add_node(Node *child);
};

class Node {
    const char *type;
    int line, col;
    int nf;
    Field f[10];

    Field *fget(const char *key, int kind);
    void set_str(const char *key, Slice s);
    void set_cstr(const char *key, const char *s);
    void set_bool(const char *key, int v);
    void add_str(const char *key, Slice s);
    void set_node(const char *key, Node *child);
    void add_node(const char *key, Node *child);
    int is_assignable(void);
    void shift_positions(int base_line, int base_col);
    void fs_add_const(Slice lit);
    void count_nodes(int *total, int *depth, int d);
    void emit_json(string<arena> *b);
    void emit_sexp(string<arena> *b);
};

static CPLUS_NULLABLE Node *nd(const char *type, int line, int col) {
    Node *n = (Node *)arena_alloc(sizeof(Node));
    memset(n, 0, sizeof(Node));
    n->type = type;
    n->line = line;
    n->col = col;
    return n;
}

Field * Node::fget(const char *key, int kind) {
    for (int i = 0; i < this->nf; i++)
        if (strcmp(this->f[i].key, key) == 0) return &this->f[i];
    if (this->nf >= 10) { fprintf(stderr, "cpython: too many fields on %s\n", this->type); exit(2); }
    Field *f = &this->f[this->nf++];
    memset(f, 0, sizeof(*f));
    f->key = key;
    f->kind = kind;
    return f;
}

void Node::set_str(const char *key, Slice s) { this->fget(key, 0)->str = s; }
void Node::set_cstr(const char *key, const char *s) { this->fget(key, 0)->str = slice_cstr(s); }
void Node::set_bool(const char *key, int v) { this->fget(key, 3)->b = v; }
void Field::add_str(Slice s) {
    if (this->sn == this->scap) {
        int nc = this->scap ? this->scap * 2 : 8;
        Slice *ns = (Slice *)arena_alloc(sizeof(Slice) * (size_t)nc);
        if (this->sn) memcpy(ns, this->strs, sizeof(Slice) * (size_t)this->sn);
        this->strs = ns;
        this->scap = nc;
    }
    this->strs[this->sn++] = s;
}
void Node::add_str(const char *key, Slice s) {
    Field *f = this->fget(key, 4);
    f->add_str(s);
}
void Node::set_node(const char *key, Node *child) { this->fget(key, 1)->node = child; }
void Field::add_node(Node *child) {
    if (this->n == this->cap) {
        int nc = this->cap ? this->cap * 2 : 8;
        Node **ni = (Node **)arena_alloc(sizeof(Node *) * (size_t)nc);
        if (this->n) memcpy(ni, this->items, sizeof(Node *) * (size_t)this->n);
        this->items = ni;
        this->cap = nc;
    }
    this->items[this->n++] = child;
}
void Node::add_node(const char *key, Node *child) {
    Field *f = this->fget(key, 2);
    if (child == nullptr) return;
    f->add_node(child);
}

/* ------------------------------------------------------------------ */
/* parser                                                              */
/* ------------------------------------------------------------------ */

class Parser {
    Token *t;
    int n;
    int i;

    Parser(TokVec *tokens) {
        this->t = tokens->data();
        this->n = tokens->size();
        this->i = 0;
    }

    Token *cur(void);
    Token *peek(int k);
    void advance(void);
    int is_op(const char *s);
    int is_kw(const char *s);
    int peek_kw(int k, const char *s);
    void parse_die(const char *fmt, ...);
    Token *expect_op(const char *s);
    void expect_kw(const char *s);
    Token *expect_name(void);
    int is_augassign(void);
    Node * parse_expr(void);
    Node * parse_namedexpr(void);
    Node * parse_or(void);
    Node * parse_and(void);
    Node * parse_not(void);
    int comp_op_at(const char **out);
    Node * parse_comparison(void);
    Node * binop(const char *type, Node *left, Node *right, Slice op);
    Node * parse_bitor(void);
    Node * parse_bitxor(void);
    Node * parse_bitand(void);
    Node * parse_shift(void);
    Node * parse_arith(void);
    Node * parse_term(void);
    Node * parse_factor(void);
    Node * parse_power(void);
    Node * parse_await_primary(void);
    int at_keyword_arg(void);
    Node * parse_call_args(Node *call);
    Node * make_slice_item(void);
    void parse_comprehensions(Node *owner);
    Node * parse_primary(void);
    Node * parse_star_item(int allow_star);
    Node * parse_exprlist(int allow_star);
    Node * parse_star_item_target(void);
    Node * parse_star_targets(int allow_comma);
    Node * parse_yield(void);
    Node * parse_sub_expr(const char *text, int len, int base_line, int base_col);
    void parse_fstring_field(Node *joined, const char *s, int fs, int fe, Token *t, int is_raw, int is_template);
    void parse_fstring_body(Node *joined, const char *s, int start, int end, Token *t, int is_raw, int is_template);
    void parse_fstring_token(Node *joined, Token *t, int kind);
    Node * parse_atom(void);
    Node * parse_param(void);
    void parse_params(Node *args);
    Node * parse_lambda(void);
    void parse_suite(Node *owner, const char *field);
    Node * parse_if(void);
    Node * parse_if_from_elif(void);
    void parse_type_params_into(Node *owner);
    Node * parse_funcdef(int is_async);
    Node * parse_classdef(void);
    Node * parse_for(int is_async);
    Node * parse_while(void);
    int with_paren_items(void);
    Node * parse_with(int is_async);
    Node * parse_try(void);
    void parse_dotted_name(string<arena> *b);
    Node * parse_import(void);
    Node * parse_import_from(void);
    Node * parse_small(void);
    void parse_decorated(Node *owner, const char *field);
    Node * parse_pattern_literal(void);
    Node * pat_maybe_star(void);
    Node * pat_closed(void);
    Node * parse_pattern_or(void);
    Node * parse_pattern_as(void);
    Node * parse_pattern(void);
    Node * parse_match(void);
    int at_match_stmt(void);
    void parse_stmt(Node *owner, const char *field);
    void parse_simple_line(Node *owner, const char *field);
    Node * parse_module(void);
};

Token * Parser::cur(void) { return &this->t[this->i]; }
Token * Parser::peek(int k) {
    int j = this->i + k;
    if (j >= this->n) j = this->n - 1;
    return &this->t[j];
}
void Parser::advance(void) {
    if (this->t[this->i].kind != T_EOF) this->i++;
}

int Parser::is_op(const char *s) {
    Token *t = this->cur();
    return t->kind == T_OP && t->text.eq(s);
}
int Parser::is_kw(const char *s) {
    Token *t = this->cur();
    return t->kind == T_KEYWORD && t->text.eq(s);
}
int Parser::peek_kw(int k, const char *s) {
    Token *t = this->peek(k);
    return t->kind == T_KEYWORD && t->text.eq(s);
}

void Parser::parse_die(const char *fmt, ...) {
    Token *t = this->cur();
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (t->kind == T_EOF) syntax_die(t->line, t->col, "unexpected EOF while parsing (%s)", msg);
    if (t->kind == T_NEWLINE) syntax_die(t->line, t->col, "invalid syntax (%s)", msg);
    syntax_die(t->line, t->col, "invalid syntax (%s: '%.*s')", msg, t->text.len, t->text.p);
}

Token * Parser::expect_op(const char *s) {
    if (!this->is_op(s)) this->parse_die("expected '%s'", s);
    Token *t = this->cur();
    this->advance();
    return t;
}
void Parser::expect_kw(const char *s) {
    if (!this->is_kw(s)) this->parse_die("expected '%s'", s);
    this->advance();
}
Token * Parser::expect_name(void) {
    if (this->cur()->kind != T_NAME) this->parse_die("expected a name");
    Token *t = this->cur();
    this->advance();
    return t;
}

























int Parser::is_augassign(void) {
    Token *t = this->cur();
    if (t->kind != T_OP) return 0;
    static const char *const ops[] = { "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
                                       "**=", "//=", "<<=", ">>=", "@=", nullptr };
    for (int i = 0; ops[i]; i++) if (t->text.eq(ops[i])) return 1;
    return 0;
}

int Node::is_assignable(void) {
    if (strcmp(this->type, "Name") == 0 || strcmp(this->type, "Attribute") == 0 ||
        strcmp(this->type, "Subscript") == 0) return 1;
    if (strcmp(this->type, "Tuple") == 0 || strcmp(this->type, "List") == 0) {
        for (int i = 0; i < this->nf; i++) {
            if (strcmp(this->f[i].key, "elts") != 0) continue;
            for (int k = 0; k < this->f[i].n; k++)
                if (this->f[i].items[k] == nullptr || !this->f[i].items[k]->is_assignable()) return 0;
        }
        return 1;
    }
    if (strcmp(this->type, "Starred") == 0) {
        for (int i = 0; i < this->nf; i++)
            if (strcmp(this->f[i].key, "value") == 0)
                return this->f[i].node != nullptr && this->f[i].node->is_assignable();
    }
    return 0;
}

/* -------- expressions -------- */



Node * Parser::parse_expr(void) {
    if (this->is_kw("lambda")) return this->parse_lambda();
    Node *body = this->parse_or();
    if (this->is_kw("if")) {
        this->advance();
        Node *test = this->parse_or();
        this->expect_kw("else");
        Node *orelse = this->parse_expr();
        Node *n = nd("IfExp", body->line, body->col);
        n->set_node("test", test);
        n->set_node("body", body);
        n->set_node("orelse", orelse);
        return n;
    }
    return body;
}

Node * Parser::parse_namedexpr(void) {
    Node *t = this->parse_expr();
    if (this->is_op(":=")) {
        this->advance();
        Node *v = this->parse_expr();
        Node *n = nd("NamedExpr", t->line, t->col);
        n->set_node("target", t);
        n->set_node("value", v);
        return n;
    }
    return t;
}

Node * Parser::parse_or(void) {
    Node *first = this->parse_and();
    if (!this->is_kw("or")) return first;
    Node *n = nd("BoolOp", first->line, first->col);
    n->set_cstr("op", "or");
    n->add_node("values", first);
    while (this->is_kw("or")) { this->advance(); n->add_node("values", this->parse_and()); }
    return n;
}

Node * Parser::parse_and(void) {
    Node *first = this->parse_not();
    if (!this->is_kw("and")) return first;
    Node *n = nd("BoolOp", first->line, first->col);
    n->set_cstr("op", "and");
    n->add_node("values", first);
    while (this->is_kw("and")) { this->advance(); n->add_node("values", this->parse_not()); }
    return n;
}

Node * Parser::parse_not(void) {
    if (this->is_kw("not")) {
        Token *t = this->cur();
        this->advance();
        Node *n = nd("UnaryOp", t->line, t->col);
        n->set_cstr("op", "not");
        n->set_node("operand", this->parse_not());
        return n;
    }
    return this->parse_comparison();
}

int Parser::comp_op_at(const char **out) {
    Token *t = this->cur();
    if (t->kind == T_OP) {
        static const char *const ops[] = { "==", "!=", "<=", ">=", "<", ">", nullptr };
        for (int i = 0; ops[i]; i++) if (t->text.eq(ops[i])) { *out = ops[i]; return 1; }
        return 0;
    }
    if (t->kind == T_KEYWORD) {
        if (t->text.eq("in")) { *out = "in"; return 1; }
        if (t->text.eq("is")) {
            if (this->peek_kw(1, "not")) { *out = "is not"; return 2; }
            *out = "is"; return 1;
        }
        if (t->text.eq("not") && this->peek_kw(1, "in")) { *out = "not in"; return 2; }
    }
    return 0;
}

Node * Parser::parse_comparison(void) {
    Node *left = this->parse_bitor();
    const char *op = "";
    int k = this->comp_op_at(&op);
    if (!k) return left;
    /* chained comparisons are one Compare node: ops[i] compares comparators[i-1]
       with comparators[i] (CPython ast shape: left, ops, comparators). */
    Node *n = nd("Compare", left->line, left->col);
    n->set_node("left", left);
    n->fget("ops", 4);
    n->fget("comparators", 2);
    while (k) {
        this->advance();
        if (k == 2) this->advance();
        Slice os;
        os.p = op;
        os.len = (int)strlen(op);
        n->add_str("ops", os);
        n->add_node("comparators", this->parse_bitor());
        k = this->comp_op_at(&op);
    }
    return n;
}

Node * Parser::binop(const char *type, Node *left, Node *right, Slice op) {
    Node *n = nd(type, left->line, left->col);
    n->set_node("left", left);
    n->set_str("op", op);
    n->set_node("right", right);
    return n;
}

Node * Parser::parse_bitor(void) {
    Node *left = this->parse_bitxor();
    while (this->is_op("|")) {
        Token *t = this->cur();
        this->advance();
        left = this->binop("BinOp", left, this->parse_bitxor(), t->text);
    }
    return left;
}
Node * Parser::parse_bitxor(void) {
    Node *left = this->parse_bitand();
    while (this->is_op("^")) {
        Token *t = this->cur();
        this->advance();
        left = this->binop("BinOp", left, this->parse_bitand(), t->text);
    }
    return left;
}
Node * Parser::parse_bitand(void) {
    Node *left = this->parse_shift();
    while (this->is_op("&")) {
        Token *t = this->cur();
        this->advance();
        left = this->binop("BinOp", left, this->parse_shift(), t->text);
    }
    return left;
}
Node * Parser::parse_shift(void) {
    Node *left = this->parse_arith();
    while (this->is_op("<<") || this->is_op(">>")) {
        Token *t = this->cur();
        this->advance();
        left = this->binop("BinOp", left, this->parse_arith(), t->text);
    }
    return left;
}
Node * Parser::parse_arith(void) {
    Node *left = this->parse_term();
    while (this->is_op("+") || this->is_op("-")) {
        Token *t = this->cur();
        this->advance();
        left = this->binop("BinOp", left, this->parse_term(), t->text);
    }
    return left;
}
Node * Parser::parse_term(void) {
    Node *left = this->parse_factor();
    while (this->is_op("*") || this->is_op("/") || this->is_op("//") || this->is_op("%") || this->is_op("@")) {
        Token *t = this->cur();
        this->advance();
        left = this->binop("BinOp", left, this->parse_factor(), t->text);
    }
    return left;
}
Node * Parser::parse_factor(void) {
    if (this->is_op("+") || this->is_op("-") || this->is_op("~")) {
        Token *t = this->cur();
        this->advance();
        Node *n = nd("UnaryOp", t->line, t->col);
        n->set_str("op", t->text);
        n->set_node("operand", this->parse_factor());
        return n;
    }
    return this->parse_power();
}
Node * Parser::parse_power(void) {
    Node *left = this->parse_await_primary();
    if (this->is_op("**")) {
        Token *t = this->cur();
        this->advance();
        return this->binop("BinOp", left, this->parse_factor(), t->text);
    }
    return left;
}
Node * Parser::parse_await_primary(void) {
    if (this->is_kw("await")) {
        Token *t = this->cur();
        this->advance();
        Node *n = nd("Await", t->line, t->col);
        n->set_node("value", this->parse_await_primary());
        return n;
    }
    return this->parse_primary();
}

/* is current token a NAME followed by '=' (but not '==')? */
int Parser::at_keyword_arg(void) {
    if (this->cur()->kind != T_NAME) return 0;
    Token *t = this->peek(1);
    return t->kind == T_OP && t->text.eq("=");
}

Node * Parser::parse_call_args(Node *call) {
    this->expect_op("(");
    if (this->is_op(")")) { this->advance(); return call; }
    while (1) {
        if (this->is_op("*")) {
            Token *t = this->cur();
            this->advance();
            Node *s = nd("Starred", t->line, t->col);
            s->set_node("value", this->parse_expr());
            call->add_node("args", s);
        } else if (this->is_op("**")) {
            Token *t = this->cur();
            this->advance();
            Node *kw = nd("keyword", t->line, t->col);
            kw->set_node("arg", nullptr);
            kw->set_node("value", this->parse_expr());
            call->add_node("keywords", kw);
        } else if (this->at_keyword_arg()) {
            Token *name = this->cur();
            this->advance();
            this->advance(); /* '=' */
            Node *kw = nd("keyword", name->line, name->col);
            kw->set_str("arg", name->text);
            kw->set_node("value", this->parse_expr());
            call->add_node("keywords", kw);
        } else {
            Node *e = this->parse_namedexpr();
            if (this->is_kw("for") || (this->is_kw("async") && this->peek_kw(1, "for"))) {
                Node *g = nd("GeneratorExp", e->line, e->col);
                g->set_node("elt", e);
                this->parse_comprehensions(g);
                e = g;
            }
            call->add_node("args", e);
        }
        if (this->is_op(",")) { this->advance(); if (this->is_op(")")) break; continue; }
        break;
    }
    this->expect_op(")");
    return call;
}

Node * Parser::make_slice_item(void) {
    Node *lower = nullptr, *upper = nullptr, *step = nullptr;
    Token *t = this->cur();
    int had_colon = 0;
    if (!this->is_op(":")) lower = this->parse_namedexpr();
    if (this->is_op(":")) {
        had_colon = 1;
        this->advance();
        if (!this->is_op(":") && !this->is_op("]") && !this->is_op(",")) upper = this->parse_expr();
        if (this->is_op(":")) {
            this->advance();
            if (!this->is_op("]") && !this->is_op(",")) step = this->parse_expr();
        }
    }
    if (!had_colon) return lower;
    Node *n = nd("Slice", t->line, t->col);
    n->set_node("lower", lower);
    n->set_node("upper", upper);
    n->set_node("step", step);
    return n;
}

void Parser::parse_comprehensions(Node *owner) {
    while (this->is_kw("for") || (this->is_kw("async") && this->peek_kw(1, "for"))) {
        Node *gen = nd("comprehension", this->cur()->line, this->cur()->col);
        if (this->is_kw("async")) { this->advance(); gen->set_bool("is_async", 1); }
        this->expect_kw("for");
        gen->set_node("target", this->parse_star_targets(1));
        this->expect_kw("in");
        gen->set_node("iter", this->parse_or());
        while (this->is_kw("if")) {
            this->advance();
            gen->add_node("ifs", this->parse_or());
        }
        owner->add_node("generators", gen);
    }
}

Node * Parser::parse_primary(void) {
    Node *n = this->parse_atom();
    for (;;) {
        if (this->is_op(".")) {
            this->advance();
            Token *name = this->expect_name();
            Node *a = nd("Attribute", n->line, n->col);
            a->set_node("value", n);
            a->set_str("attr", name->text);
            n = a;
        } else if (this->is_op("(")) {
            Node *c = nd("Call", n->line, n->col);
            c->set_node("func", n);
            this->parse_call_args(c);
            n = c;
        } else if (this->is_op("[")) {
            this->advance();
            Node *s = nd("Subscript", n->line, n->col);
            s->set_node("value", n);
            int count = 0;
            Node *first = nullptr;
            Node *tup = nullptr;
            for (;;) {
                Node *item = this->make_slice_item();
                if (count == 0) { first = item; count = 1; }
                else {
                    if (!tup) {
                        tup = nd("Tuple", first->line, first->col);
                        tup->add_node("elts", first);
                    }
                    tup->add_node("elts", item);
                }
                if (this->is_op(",")) { this->advance(); if (this->is_op("]")) break; continue; }
                break;
            }
            this->expect_op("]");
            s->set_node("slice", tup ? tup : first);
            n = s;
        } else break;
    }
    return n;
}

Node * Parser::parse_star_item(int allow_star) {
    if (allow_star && this->is_op("*")) {
        Token *t = this->cur();
        this->advance();
        Node *s = nd("Starred", t->line, t->col);
        s->set_node("value", this->parse_expr());
        return s;
    }
    return this->parse_namedexpr();
}

/* comma-separated expressions; returns Tuple if more than one (or trailing comma) */
Node * Parser::parse_exprlist(int allow_star) {
    Node *first = this->parse_star_item(allow_star);
    if (!this->is_op(",")) return first;
    Node *tup = nd("Tuple", first->line, first->col);
    tup->add_node("elts", first);
    while (this->is_op(",")) {
        this->advance();
        if (this->is_op("=") || this->is_op(":") || this->is_op(")") || this->is_op("]") ||
            this->is_op("}") || this->cur()->kind == T_NEWLINE || this->cur()->kind == T_EOF ||
            this->is_op(";")) break;
        tup->add_node("elts", this->parse_star_item(allow_star));
    }
    return tup;
}

/* assignment targets: bitwise-or level (no comparisons, so 'in' stays a keyword) */
Node * Parser::parse_star_item_target(void) {
    if (this->is_op("*")) {
        Token *t = this->cur();
        this->advance();
        Node *s = nd("Starred", t->line, t->col);
        s->set_node("value", this->parse_star_item_target());
        return s;
    }
    return this->parse_bitor();
}

Node * Parser::parse_star_targets(int allow_comma) {
    Node *first = this->parse_star_item_target();
    if (!allow_comma || !this->is_op(",")) return first;
    Node *tup = nd("Tuple", first->line, first->col);
    tup->add_node("elts", first);
    while (this->is_op(",")) {
        this->advance();
        if (this->is_kw("in") || this->is_op("=") || this->is_op(":") || this->cur()->kind == T_NEWLINE ||
            this->cur()->kind == T_EOF || this->is_op(")"))
            break;
        tup->add_node("elts", this->parse_star_item_target());
    }
    return tup;
}

Node * Parser::parse_yield(void) {
    Token *t = this->cur();
    this->expect_kw("yield");
    if (this->is_kw("from")) {
        this->advance();
        Node *n = nd("YieldFrom", t->line, t->col);
        n->set_node("value", this->parse_expr());
        return n;
    }
    Node *n = nd("Yield", t->line, t->col);
    if (this->cur()->kind == T_NEWLINE || this->is_op(")") || this->is_op("]") || this->is_op("}") ||
        this->is_op(";") || this->is_op(",") || this->cur()->kind == T_EOF) {
        n->set_node("value", nullptr);
    } else {
        n->set_node("value", this->parse_exprlist(1));
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* f-strings and t-strings (PEP 701 parsing, PEP 750 templates)       */
/* ------------------------------------------------------------------ */

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void utf8_push(string<arena> *out, unsigned int cp) {
    if (cp < 0x80) out->push((char)cp);
    else if (cp < 0x800) {
        out->push((char)(0xC0 | (cp >> 6)));
        out->push((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push((char)(0xE0 | (cp >> 12)));
        out->push((char)(0x80 | ((cp >> 6) & 0x3F)));
        out->push((char)(0x80 | (cp & 0x3F)));
    } else {
        out->push((char)(0xF0 | (cp >> 18)));
        out->push((char)(0x80 | ((cp >> 12) & 0x3F)));
        out->push((char)(0x80 | ((cp >> 6) & 0x3F)));
        out->push((char)(0x80 | (cp & 0x3F)));
    }
}

/* Decode Python string escapes.  Raw strings are copied verbatim. */
static Slice decode_py_escapes(const char *src, int n, int is_raw) {
    string<arena> out = "";
    int i = 0;
    while (i < n) {
        char c = src[i];
        if (c != '\\' || is_raw) { out.push(c); i++; continue; }
        if (i + 1 >= n) { out.push('\\'); i++; continue; }
        char e = src[i + 1];
        i += 2;
        switch (e) {
            case 'n': out.push('\n'); break;
            case 't': out.push('\t'); break;
            case 'r': out.push('\r'); break;
            case '\\': out.push('\\'); break;
            case '\'': out.push('\''); break;
            case '"': out.push('"'); break;
            case 'a': out.push('\a'); break;
            case 'b': out.push('\b'); break;
            case 'f': out.push('\f'); break;
            case 'v': out.push('\v'); break;
            case '0': out.push('\0'); break;
            case '\n': break;
            case 'x': {
                int h1 = (i < n) ? hex_val(src[i]) : -1;
                int h2 = (i + 1 < n) ? hex_val(src[i + 1]) : -1;
                if (h1 >= 0 && h2 >= 0) { out.push((char)(h1 * 16 + h2)); i += 2; }
                else { out.push('\\'); out.push(e); }
                break;
            }
            case 'u':
            case 'U': {
                int digits = (e == 'u') ? 4 : 8;
                unsigned int cp = 0;
                int ok = (i + digits <= n);
                for (int k = 0; ok && k < digits; k++) {
                    int h = hex_val(src[i + k]);
                    if (h < 0) ok = 0;
                    else cp = cp * 16 + (unsigned int)h;
                }
                if (ok) { utf8_push(&out, cp); i += digits; }
                else { out.push('\\'); out.push(e); }
                break;
            }
            case 'N': {
                if (i < n && src[i] == '{') {
                    int j = i + 1;
                    while (j < n && src[j] != '}') j++;
                    if (j < n) { i = j + 1; out.push('?'); break; }
                }
                out.push('\\'); out.push(e);
                break;
            }
            default: out.push('\\'); out.push(e); break;
        }
    }
    int olen = (int)out.length();
    char *obuf = (char *)arena_alloc((size_t)olen + 1);
    for (int k = 0; k < olen; k++) obuf[k] = out.c_str()[k];
    obuf[olen] = 0;
    Slice res;
    res.p = obuf;
    res.len = olen;
    return res;
}

void Node::shift_positions(int base_line, int base_col) {
    if (this->line == 1) { this->col += base_col - 1; this->line = base_line; }
    else this->line += base_line - 1;
    for (int i = 0; i < this->nf; i++) {
        Field *f = &this->f[i];
        if (f->kind == 1) {
            if (f->node != nullptr) f->node->shift_positions(base_line, base_col);
        } else if (f->kind == 2) {
            for (int k = 0; k < f->n; k++)
                if (f->items[k] != nullptr) f->items[k]->shift_positions(base_line, base_col);
        }
    }
}

/* Parse one replacement-field expression (a fresh sub-lex over a copy). */
Node * Parser::parse_sub_expr(const char *text, int len, int base_line, int base_col) {
    while (len > 0 && (text[0] == ' ' || text[0] == '\t' || text[0] == '\n' || text[0] == '\r')) {
        text++; len--; base_col++;
    }
    while (len > 0) {
        char c = text[len - 1];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') len--;
        else break;
    }
    if (len == 0) syntax_die(base_line, base_col, "empty expression in f-string");
    char *copy = (char *)arena_alloc((size_t)len + 1);
    memcpy(copy, text, (size_t)len);
    copy[len] = 0;
    TokVec tv = TokVec();
    Lex lx = Lex(copy, len);
    lx.run(&tv);
    Parser sub = Parser(&tv);
    int sl = g_line_shift, sc = g_col_shift;
    g_line_shift = base_line - 1;
    g_col_shift = base_col - 1;
    Node *e = sub.parse_exprlist(1);
    g_line_shift = sl;
    g_col_shift = sc;
    e->shift_positions(base_line, base_col);
    return e;
}

/* Position of byte `offset` inside a token text, as file line/col. */
void Token::text_pos(int offset, int *out_line, int *out_col) {
    int line = this->line, col = this->col, last = 0;
    for (int i = 0; i < offset && i < this->text.len; i++) {
        if (this->text.p[i] == '\n') { line++; last = i + 1; }
    }
    *out_line = line;
    *out_col = (last > 0) ? (offset - last + 1) : (col + offset);
}

void Node::fs_add_const(Slice lit) {
    Field *f = this->fget("values", 2);
    if (f->n > 0) {
        Node *last = f->items[f->n - 1];
        if (strcmp(last->type, "Constant") == 0) {
            Slice prev = last->fget("value", 0)->str;
            int mlen = prev.len + lit.len;
            char *mbuf = (char *)arena_alloc((size_t)mlen + 1);
            memcpy(mbuf, prev.p, (size_t)prev.len);
            memcpy(mbuf + prev.len, lit.p, (size_t)lit.len);
            mbuf[mlen] = 0;
            Slice mv;
            mv.p = mbuf;
            mv.len = mlen;
            last->set_str("value", mv);
            return;
        }
    }
    Node *c = nd("Constant", this->line, this->col);
    c->set_cstr("kind", "str");
    c->set_str("value", lit);
    this->add_node("values", c);
}



void Parser::parse_fstring_field(Node *joined, const char *s, int fs, int fe, Token *t, int is_raw, int is_template) {
    int depth = 0, colon = -1, bang = -1, i = fs;
    while (i < fe) {
        char c = s[i];
        if (c == '\'' || c == '"') {
            int l = 0;
            i = scan_string(s, fe, i, 0, &l);
            if (i < 0) break;
            continue;
        }
        if (is_ident_start((unsigned char)c)) {
            int j = i;
            while (j < fe && is_ident_cont((unsigned char)s[j])) j++;
            if (j < fe && (s[j] == '\'' || s[j] == '"')) {
                int pfx = expr_string_prefix(s, j, i);
                if (pfx > 0) {
                    int l = 0;
                    i = scan_string(s, fe, j, pfx == 1, &l);
                    if (i < 0) break;
                    continue;
                }
            }
            i = j;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') { depth++; i++; continue; }
        if (c == ')' || c == ']' || c == '}') { depth--; i++; continue; }
        if (depth == 0 && bang < 0 && c == '!' && !(i + 1 < fe && s[i + 1] == '=')) { bang = i; i += 2; continue; }
        if (depth == 0 && c == ':') { colon = i; break; }
        i++;
    }
    int expr_end = (bang >= 0) ? bang : (colon >= 0 ? colon : fe);
    int conv = -1;
    if (bang >= 0 && bang + 1 < fe) {
        char cc = s[bang + 1];
        if (cc == 'r') conv = 114;
        else if (cc == 's') conv = 115;
        else if (cc == 'a') conv = 97;
        else syntax_die(t->line, t->col, "f-string: invalid conversion character: expected 's', 'r', or 'a'");
    }
    if (bang >= 0 && colon < 0) expr_end = bang;
    int debug = 0;
    int eq_pos = -1;
    int k = expr_end - 1;
    while (k >= fs && (s[k] == ' ' || s[k] == '\t' || s[k] == '\n' || s[k] == '\r')) k--;
    if (k >= fs && s[k] == '=') {
        int pk = k - 1;
        while (pk >= fs && (s[pk] == ' ' || s[pk] == '\t' || s[pk] == '\n' || s[pk] == '\r')) pk--;
        char pc = (pk >= fs) ? s[pk] : 0;
        if (!(pc == '=' || pc == '!' || pc == '<' || pc == '>' || pc == ':' || pc == '+' || pc == '-' ||
              pc == '*' || pc == '/' || pc == '%' || pc == '&' || pc == '|' || pc == '^' || pc == '@')) {
            debug = 1;
            eq_pos = k;
            if (conv < 0) conv = 114;
        }
    }
    int eline = 0, ecol = 0;
    t->text_pos((debug ? fs : fs), &eline, &ecol);
    if (debug) {
        Slice ds = decode_py_escapes(&s[fs], expr_end - fs, is_raw);
        joined->fs_add_const(ds);
    }
    int expr_stop = debug ? eq_pos : expr_end;
    Node *expr = this->parse_sub_expr(&s[fs], expr_stop - fs, eline, ecol);

    Node *fv = nd(is_template ? "Interpolation" : "FormattedValue", eline, ecol);
    fv->set_node("value", expr);
    if (is_template) {
        int tlen = expr_stop - fs;
        while (tlen > 0 && (s[fs + tlen - 1] == ' ' || s[fs + tlen - 1] == '\t')) tlen--;
        int tstart = 0;
        while (tstart < tlen && (s[fs + tstart] == ' ' || s[fs + tstart] == '\t')) tstart++;
        Slice src_expr;
        src_expr.p = &s[fs + tstart];
        src_expr.len = tlen - tstart;
        fv->set_str("str", src_expr);
    }
    char *cb = (char *)arena_alloc(8);
    snprintf(cb, 8, "%d", conv);
    fv->set_str("conversion", slice_cstr(cb));
    if (colon >= 0) {
        Node *spec = nd("JoinedStr", eline, ecol);
        spec->fget("values", 2);
        this->parse_fstring_body(spec, s, colon + 1, fe, t, is_raw, is_template);
        fv->set_node("format_spec", spec);
    } else {
        fv->fget("format_spec", 1)->node = nullptr;
    }
    joined->add_node("values", fv);
}

void Parser::parse_fstring_body(Node *joined, const char *s, int start, int end, Token *t, int is_raw, int is_template) {
    int chunk = start;
    int i = start;
    while (i < end) {
        char c = s[i];
        if (c == '{') {
            if (i + 1 < end && s[i + 1] == '{') {
                if (i > chunk) {
                    Slice ls = decode_py_escapes(&s[chunk], i - chunk, is_raw);
                    if (ls.len) joined->fs_add_const(ls);
                }
                Slice one;
                one.p = "{";
                one.len = 1;
                joined->fs_add_const(one);
                i += 2;
                chunk = i;
                continue;
            }
            if (i > chunk) {
                Slice ls = decode_py_escapes(&s[chunk], i - chunk, is_raw);
                if (ls.len) joined->fs_add_const(ls);
            }
            int fend = scan_fexpr(s, end, i + 1);
            if (fend < 0) syntax_die(t->line, t->col, "f-string: expecting '}'");
            this->parse_fstring_field(joined, s, i + 1, fend - 1, t, is_raw, is_template);
            i = fend;
            chunk = i;
            continue;
        }
        if (c == '}' && i + 1 < end && s[i + 1] == '}') {
            if (i > chunk) {
                Slice ls = decode_py_escapes(&s[chunk], i - chunk, is_raw);
                if (ls.len) joined->fs_add_const(ls);
            }
            Slice one;
            one.p = "}";
            one.len = 1;
            joined->fs_add_const(one);
            i += 2;
            chunk = i;
            continue;
        }
        if (c == '\\') { i += 2; continue; }
        i++;
    }
    if (end > chunk) {
        Slice ls = decode_py_escapes(&s[chunk], end - chunk, is_raw);
        if (ls.len) joined->fs_add_const(ls);
    }
}

class StrPrefix {
    int kind;
    int plen;
    int is_raw;

    StrPrefix(Slice text) {
        this->kind = 0;
        this->plen = 0;
        this->is_raw = 0;
        const char *tp = text.p;
        if (tp != nullptr) {
            int p = 0;
            while (p < text.len && tp[p] != '\'' && tp[p] != '"') {
                char c = (char)tolower((unsigned char)tp[p]);
                if (c == 'r') this->is_raw = 1;
                p++;
            }
            this->plen = p;
            for (int k = 0; k < p; k++) {
                char c = (char)tolower((unsigned char)tp[k]);
                if (c == 'f' && this->kind == 0) this->kind = 1;
                if (c == 't') this->kind = 2;
            }
        }
    }
};

void Parser::parse_fstring_token(Node *joined, Token *t, int kind) {
    Slice text = t->text;
    StrPrefix pf = StrPrefix(text);
    int plen = pf.plen;
    int is_raw = pf.is_raw;
    if (plen >= text.len) syntax_die(t->line, t->col, "unterminated string literal");
    char q = text.p[plen];
    int triple = (plen + 2 < text.len && text.p[plen + 1] == q && text.p[plen + 2] == q);
    int start = plen + (triple ? 3 : 1);
    int end = text.len - (triple ? 3 : 1);
    this->parse_fstring_body(joined, text.p, start, end, t, is_raw, kind == 2);
}

Node * Parser::parse_atom(void) {
    Token *t = this->cur();
    if (t->kind == T_NAME) {
        this->advance();
        Node *n = nd("Name", t->line, t->col);
        n->set_str("id", t->text);
        return n;
    }
    if (t->kind == T_NUMBER) {
        this->advance();
        Node *n = nd("Constant", t->line, t->col);
        n->set_cstr("kind", "number");
        n->set_str("value", t->text);
        return n;
    }
    if (t->kind == T_STRING) {
        int nstr = 0;
        Token *toks[512];
        int has_f = 0, has_t = 0;
        while (this->cur()->kind == T_STRING && nstr < 512) {
            Token *tk = this->cur();
            toks[nstr++] = tk;
            StrPrefix pf = StrPrefix(tk->text);
            if (pf.kind == 1) has_f = 1;
            if (pf.kind == 2) has_t = 1;
            this->advance();
        }
        if (has_f || has_t) {
            Node *joined = nd(has_t && !has_f ? "TemplateStr" : "JoinedStr", t->line, t->col);
            joined->fget("values", 2);
            for (int k = 0; k < nstr; k++) {
                Token *tk = toks[k];
                StrPrefix pf = StrPrefix(tk->text);
                int plen = pf.plen;
                int is_raw = pf.is_raw;
                int kind = pf.kind;
                if (kind == 1 || kind == 2) {
                    this->parse_fstring_token(joined, tk, kind);
                } else {
                    char q = tk->text.p[plen];
                    int triple = (plen + 2 < tk->text.len && tk->text.p[plen + 1] == q && tk->text.p[plen + 2] == q);
                    int start = plen + (triple ? 3 : 1);
                    int end = tk->text.len - (triple ? 3 : 1);
                    if (end < start) end = start;
                    Slice ls = decode_py_escapes(tk->text.p + start, end - start, is_raw);
                    joined->fs_add_const(ls);
                }
            }
            return joined;
        }
        Node *n = nd("Constant", t->line, t->col);
        n->set_cstr("kind", "str");
        n->set_str("value", t->text);
        if (nstr > 1) n->set_bool("implicit_concat", 1);
        return n;
    }
    if (t->kind == T_KEYWORD) {
        if (t->text.eq("True") || t->text.eq("False")) {
            this->advance();
            Node *n = nd("Constant", t->line, t->col);
            n->set_cstr("kind", "bool");
            n->set_str("value", t->text);
            return n;
        }
        if (t->text.eq("None")) {
            this->advance();
            Node *n = nd("Constant", t->line, t->col);
            n->set_cstr("kind", "none");
            n->set_str("value", t->text);
            return n;
        }
        if (t->text.eq("yield")) return this->parse_yield();
        if (t->text.eq("lambda")) return this->parse_lambda();
        if (t->text.eq("await")) {
            this->advance();
            Node *n = nd("Await", t->line, t->col);
            n->set_node("value", this->parse_await_primary());
            return n;
        }
        this->parse_die("unexpected keyword");
    }
    if (this->is_op("...")) {
        this->advance();
        Node *n = nd("Constant", t->line, t->col);
        n->set_cstr("kind", "ellipsis");
        n->set_cstr("value", "...");
        return n;
    }
    if (this->is_op("(")) {
        this->advance();
        if (this->is_op(")")) {
            this->advance();
            Node *n = nd("Tuple", t->line, t->col);
            n->fget("elts", 2);
            return n;
        }
        if (this->is_kw("yield")) {
            Node *y = this->parse_yield();
            this->expect_op(")");
            return y;
        }
        Node *first = this->parse_star_item(1);
        if (this->is_kw("for") || (this->is_kw("async") && this->peek_kw(1, "for"))) {
            Node *g = nd("GeneratorExp", first->line, first->col);
            g->set_node("elt", first);
            this->parse_comprehensions(g);
            this->expect_op(")");
            return g;
        }
        if (this->is_op(",")) {
            Node *tup = nd("Tuple", first->line, first->col);
            tup->add_node("elts", first);
            while (this->is_op(",")) {
                this->advance();
                if (this->is_op(")")) break;
                tup->add_node("elts", this->parse_star_item(1));
            }
            this->expect_op(")");
            return tup;
        }
        this->expect_op(")");
        return first;
    }
    if (this->is_op("[")) {
        this->advance();
        if (this->is_op("]")) {
            this->advance();
            Node *ln = nd("List", t->line, t->col);
            ln->fget("elts", 2);
            return ln;
        }
        Node *first = this->parse_star_item(1);
        if (this->is_kw("for") || (this->is_kw("async") && this->peek_kw(1, "for"))) {
            Node *c = nd("ListComp", t->line, t->col);
            c->set_node("elt", first);
            this->parse_comprehensions(c);
            this->expect_op("]");
            return c;
        }
        Node *lst = nd("List", t->line, t->col);
        lst->add_node("elts", first);
        while (this->is_op(",")) {
            this->advance();
            if (this->is_op("]")) break;
            lst->add_node("elts", this->parse_star_item(1));
        }
        this->expect_op("]");
        return lst;
    }
    if (this->is_op("{")) {
        this->advance();
        if (this->is_op("}")) {
            this->advance();
            Node *dn = nd("Dict", t->line, t->col);
            dn->fget("keys", 2);
            dn->fget("values", 2);
            return dn;
        }
        if (this->is_op("**")) {
            Node *d = nd("Dict", t->line, t->col);
            while (1) {
                if (this->is_op("**")) {
                    this->advance();
                    Node *u = nd("Unpack", this->cur()->line, this->cur()->col);
                    d->add_node("keys", u);
                    d->add_node("values", this->parse_expr());
                } else {
                    Node *k = this->parse_expr();
                    this->expect_op(":");
                    Node *v = this->parse_expr();
                    d->add_node("keys", k);
                    d->add_node("values", v);
                }
                if (this->is_op(",")) { this->advance(); if (this->is_op("}")) break; continue; }
                break;
            }
            this->expect_op("}");
            return d;
        }
        Node *first = this->parse_star_item(1);
        if (this->is_op(":")) {
            this->advance();
            Node *v = this->parse_expr();
            if (this->is_kw("for") || (this->is_kw("async") && this->peek_kw(1, "for"))) {
                Node *c = nd("DictComp", t->line, t->col);
                c->set_node("key", first);
                c->set_node("value", v);
                this->parse_comprehensions(c);
                this->expect_op("}");
                return c;
            }
            Node *d = nd("Dict", t->line, t->col);
            d->add_node("keys", first);
            d->add_node("values", v);
            while (this->is_op(",")) {
                this->advance();
                if (this->is_op("}")) break;
                if (this->is_op("**")) {
                    this->advance();
                    Node *u = nd("Unpack", this->cur()->line, this->cur()->col);
                    d->add_node("keys", u);
                    d->add_node("values", this->parse_expr());
                    continue;
                }
                Node *k = this->parse_expr();
                this->expect_op(":");
                d->add_node("keys", k);
                d->add_node("values", this->parse_expr());
            }
            this->expect_op("}");
            return d;
        }
        if (this->is_kw("for") || (this->is_kw("async") && this->peek_kw(1, "for"))) {
            Node *c = nd("SetComp", t->line, t->col);
            c->set_node("elt", first);
            this->parse_comprehensions(c);
            this->expect_op("}");
            return c;
        }
        Node *s = nd("Set", t->line, t->col);
        s->add_node("elts", first);
        while (this->is_op(",")) {
            this->advance();
            if (this->is_op("}")) break;
            s->add_node("elts", this->parse_star_item(1));
        }
        this->expect_op("}");
        return s;
    }
    this->parse_die("expected an expression");
    return nullptr;
}

Node * Parser::parse_param(void) {
    Node *a = nd("Arg", this->cur()->line, this->cur()->col);
    if (this->is_op("/") || this->is_op("*")) return nullptr; /* handled by caller */
    Token *name = this->expect_name();
    a->set_str("name", name->text);
    if (this->is_op(":")) {
        this->advance();
        a->set_node("annotation", this->parse_expr());
    }
    return a;
}

void Parser::parse_params(Node *args) {
    this->expect_op("(");
    while (!this->is_op(")")) {
        if (this->is_op("/")) { this->advance(); if (this->is_op(",")) this->advance(); continue; }
        if (this->is_op("*")) {
            this->advance();
            if (this->cur()->kind == T_NAME) {
                Node *a = this->parse_param();
                args->set_node("vararg", a);
            } else {
                args->add_node("kwonlyargs", nullptr);
            }
            if (this->is_op(",")) this->advance();
            continue;
        }
        if (this->is_op("**")) {
            this->advance();
            args->set_node("kwarg", this->parse_param());
            if (this->is_op(",")) this->advance();
            continue;
        }
        int kwonly = 0;
        {
            Node *va = nullptr;
            (void)va;
            for (int i = 0; i < args->nf; i++)
                if (strcmp(args->f[i].key, "vararg") == 0 && args->f[i].node) kwonly = 1;
        }
        Node *a = this->parse_param();
        if (this->is_op("=")) {
            this->advance();
            Node *dflt = this->parse_expr();
            args->add_node(kwonly ? "kw_defaults" : "defaults", dflt);
        }
        args->add_node(kwonly ? "kwonlyargs" : "args", a);
        if (this->is_op(",")) { this->advance(); continue; }
        break;
    }
    this->expect_op(")");
}

Node * Parser::parse_lambda(void) {
    Token *t = this->cur();
    this->expect_kw("lambda");
    Node *args = nd("Arguments", t->line, t->col);
    while (!this->is_op(":")) {
        if (this->is_op("*")) {
            this->advance();
            if (this->cur()->kind == T_NAME) {
                Node *a = nd("Arg", this->cur()->line, this->cur()->col);
                a->set_str("name", this->expect_name()->text);
                args->set_node("vararg", a);
            }
            if (this->is_op(",")) this->advance();
            continue;
        }
        if (this->is_op("**")) {
            this->advance();
            Node *a = nd("Arg", this->cur()->line, this->cur()->col);
            a->set_str("name", this->expect_name()->text);
            args->set_node("kwarg", a);
            if (this->is_op(",")) this->advance();
            continue;
        }
        Node *a = nd("Arg", this->cur()->line, this->cur()->col);
        a->set_str("name", this->expect_name()->text);
        if (this->is_op("=")) { this->advance(); args->add_node("defaults", this->parse_expr()); }
        args->add_node("args", a);
        if (this->is_op(",")) { this->advance(); continue; }
        break;
    }
    this->expect_op(":");
    Node *n = nd("Lambda", t->line, t->col);
    n->set_node("args", args);
    n->set_node("body", this->parse_expr());
    return n;
}

/* -------- statements -------- */




void Parser::parse_suite(Node *owner, const char *field) {
    if (this->cur()->kind == T_NEWLINE) {
        this->advance();
        if (this->cur()->kind != T_INDENT) this->parse_die("expected an indented block");
        this->advance();
        while (this->cur()->kind != T_DEDENT && this->cur()->kind != T_EOF) {
            if (this->cur()->kind == T_NEWLINE) { this->advance(); continue; }
            this->parse_stmt(owner, field);
        }
        if (this->cur()->kind == T_DEDENT) this->advance();
    } else {
        this->parse_simple_line(owner, field);
    }
}

Node * Parser::parse_if(void) {
    Token *t = this->cur();
    this->expect_kw("if");
    Node *n = nd("If", t->line, t->col);
    n->set_node("test", this->parse_namedexpr());
    this->expect_op(":");
    this->parse_suite(n, "body");
    if (this->is_kw("elif")) {
        Node *sub = this->parse_if_from_elif();
        n->add_node("orelse", sub);
    } else if (this->is_kw("else")) {
        this->advance();
        this->expect_op(":");
        this->parse_suite(n, "orelse");
    }
    return n;
}

Node * Parser::parse_if_from_elif(void) {
    Token *t = this->cur();
    this->expect_kw("elif");
    Node *n = nd("If", t->line, t->col);
    n->set_node("test", this->parse_namedexpr());
    this->expect_op(":");
    this->parse_suite(n, "body");
    if (this->is_kw("elif")) n->add_node("orelse", this->parse_if_from_elif());
    else if (this->is_kw("else")) { this->advance(); this->expect_op(":"); this->parse_suite(n, "orelse"); }
    return n;
}

void Parser::parse_type_params_into(Node *owner) {
    if (!this->is_op("[")) return;
    this->advance();
    while (!this->is_op("]") && this->cur()->kind != T_EOF) {
        Token *t = this->cur();
        if (this->is_op("*") || this->is_op("**")) {
            int two = (t->text.len == 2);
            this->advance();
            Token *nm = this->expect_name();
            Node *tp = nd(two ? "ParamSpec" : "TypeVarTuple", t->line, t->col);
            tp->set_str("name", nm->text);
            owner->add_node("type_params", tp);
        } else {
            Token *nm = this->expect_name();
            Node *tp = nd("TypeVar", nm->line, nm->col);
            tp->set_str("name", nm->text);
            if (this->is_op(":")) { this->advance(); tp->set_node("bound", this->parse_expr()); }
            if (this->is_op("=")) { this->advance(); tp->set_node("default_value", this->parse_expr()); }
            owner->add_node("type_params", tp);
        }
        if (this->is_op(",")) this->advance();
        else break;
    }
    this->expect_op("]");
}

Node * Parser::parse_funcdef(int is_async) {
    Token *t = this->cur();
    this->expect_kw("def");
    Token *name = this->expect_name();
    Node *n = nd("FunctionDef", t->line, t->col);
    n->set_str("name", name->text);
    if (is_async) n->set_bool("is_async", 1);
    this->parse_type_params_into(n);
    Node *args = nd("Arguments", this->cur()->line, this->cur()->col);
    this->parse_params(args);
    n->set_node("args", args);
    if (this->is_op("->")) {
        this->advance();
        n->set_node("returns", this->parse_expr());
    }
    this->expect_op(":");
    this->parse_suite(n, "body");
    return n;
}

Node * Parser::parse_classdef(void) {
    Token *t = this->cur();
    this->expect_kw("class");
    Token *name = this->expect_name();
    Node *n = nd("ClassDef", t->line, t->col);
    n->set_str("name", name->text);
    this->parse_type_params_into(n);
    if (this->is_op("(")) {
        this->advance();
        while (!this->is_op(")")) {
            if (this->at_keyword_arg()) {
                Token *kw = this->cur();
                this->advance(); this->advance();
                Node *k = nd("keyword", kw->line, kw->col);
                k->set_str("arg", kw->text);
                k->set_node("value", this->parse_expr());
                n->add_node("keywords", k);
            } else {
                n->add_node("bases", this->parse_expr());
            }
            if (this->is_op(",")) { this->advance(); continue; }
            break;
        }
        this->expect_op(")");
    }
    this->expect_op(":");
    this->parse_suite(n, "body");
    return n;
}

Node * Parser::parse_for(int is_async) {
    Token *t = this->cur();
    this->expect_kw("for");
    Node *n = nd("For", t->line, t->col);
    if (is_async) n->set_bool("is_async", 1);
    n->set_node("target", this->parse_star_targets(1));
    this->expect_kw("in");
    n->set_node("iter", this->parse_exprlist(0));
    this->expect_op(":");
    this->parse_suite(n, "body");
    if (this->is_kw("else")) { this->advance(); this->expect_op(":"); this->parse_suite(n, "orelse"); }
    return n;
}

Node * Parser::parse_while(void) {
    Token *t = this->cur();
    this->expect_kw("while");
    Node *n = nd("While", t->line, t->col);
    n->set_node("test", this->parse_namedexpr());
    this->expect_op(":");
    this->parse_suite(n, "body");
    if (this->is_kw("else")) { this->advance(); this->expect_op(":"); this->parse_suite(n, "orelse"); }
    return n;
}

int Parser::with_paren_items(void) {
    /* at '(' after `with`: does a top-level ',' or `as` appear before the
       matching ')'?  If so it is a parenthesized list of with-items. */
    int depth = 0;
    for (int k = 0; k < 256; k++) {
        Token *tk = this->peek(k);
        if (tk->kind == T_EOF) return 0;
        if (tk->kind == T_OP) {
            if (tk->text.eq("(") || tk->text.eq("[") || tk->text.eq("{")) depth++;
            else if (tk->text.eq(")") || tk->text.eq("]") || tk->text.eq("}")) {
                depth--;
                if (depth == 0) return 0;
            } else if (depth == 1 && tk->text.eq(",")) return 1;
        }
        if (depth == 1 && tk->kind == T_KEYWORD && tk->text.eq("as")) return 1;
    }
    return 0;
}

Node * Parser::parse_with(int is_async) {
    Token *t = this->cur();
    this->expect_kw("with");
    Node *n = nd("With", t->line, t->col);
    if (is_async) n->set_bool("is_async", 1);
    int paren = 0;
    if (this->is_op("(") && this->with_paren_items()) {
        paren = 1;
        this->advance();
    }
    while (1) {
        if (paren && this->is_op(")")) break;
        Node *item = nd("WithItem", this->cur()->line, this->cur()->col);
        item->set_node("context_expr", this->parse_expr());
        if (this->is_kw("as")) { this->advance(); item->set_node("optional_vars", this->parse_star_targets(0)); }
        n->add_node("items", item);
        if (this->is_op(",")) { this->advance(); continue; }
        break;
    }
    if (paren) this->expect_op(")");
    this->expect_op(":");
    this->parse_suite(n, "body");
    return n;
}

Node * Parser::parse_try(void) {
    Token *t = this->cur();
    this->expect_kw("try");
    Node *n = nd("Try", t->line, t->col);
    this->expect_op(":");
    this->parse_suite(n, "body");
    while (this->is_kw("except")) {
        Token *et = this->cur();
        this->advance();
        Node *h = nd("ExceptHandler", et->line, et->col);
        if (!this->is_op(":")) {
            Node *exc = this->parse_expr();
            if (this->is_op(",")) {
                Node *tup = nd("Tuple", exc->line, exc->col);
                tup->add_node("elts", exc);
                while (this->is_op(",")) {
                    this->advance();
                    if (this->is_op(":") || this->is_kw("as")) break;
                    tup->add_node("elts", this->parse_expr());
                }
                exc = tup;
            }
            h->set_node("exc_type", exc);
            if (this->is_kw("as")) { this->advance(); h->set_str("name", this->expect_name()->text); }
        }
        this->expect_op(":");
        this->parse_suite(h, "body");
        n->add_node("handlers", h);
    }
    if (this->is_kw("else")) { this->advance(); this->expect_op(":"); this->parse_suite(n, "orelse"); }
    if (this->is_kw("finally")) { this->advance(); this->expect_op(":"); this->parse_suite(n, "finalbody"); }
    return n;
}

void Parser::parse_dotted_name(string<arena> *b) {
    Token *t = this->expect_name();
    buf_putn(b, t->text.p, (size_t)t->text.len);
    while (this->is_op(".")) {
        this->advance();
        buf_putc(b, '.');
        Token *x = this->expect_name();
        buf_putn(b, x->text.p, (size_t)x->text.len);
    }
}

/* the dotted name is copied into the AST arena so the view outlives the builder */
static Slice arena_view(string<arena> *b) {
    int n = (int)b->length();
    char *p = (char *)arena_alloc((size_t)n + 1);
    memcpy(p, b->c_str(), (size_t)n);
    p[n] = 0;
    Slice s = { p, n };
    return s;
}

Node * Parser::parse_import(void) {
    Token *t = this->cur();
    this->expect_kw("import");
    Node *n = nd("Import", t->line, t->col);
    while (1) {
        Node *alias = nd("Alias", this->cur()->line, this->cur()->col);
        string<arena> b = "";
        this->parse_dotted_name(&b);
        alias->set_str("name", arena_view(&b));
        b.drop();
        if (this->is_kw("as")) { this->advance(); alias->set_str("asname", this->expect_name()->text); }
        n->add_node("names", alias);
        if (this->is_op(",")) { this->advance(); continue; }
        break;
    }
    return n;
}

Node * Parser::parse_import_from(void) {
    Token *t = this->cur();
    this->expect_kw("from");
    Node *n = nd("ImportFrom", t->line, t->col);
    int level = 0;
    while (this->is_op(".") || this->is_op("...")) {
        level += (int)this->cur()->text.len;
        this->advance();
    }
    string<arena> b = "";
    if (this->cur()->kind == T_NAME) this->parse_dotted_name(&b);
    n->set_str("module", arena_view(&b));
    b.drop();
    if (level > 0) {
        char *lv = (char *)arena_alloc(32);
        int k = 0;
        while (level > 0 && k < 30) { lv[k++] = (char)('0' + level % 10); level /= 10; }
        for (int a = 0, z = k - 1; a < z; a++, z--) { char tmp = lv[a]; lv[a] = lv[z]; lv[z] = tmp; }
        n->set_str("level", Slice(lv, k));
    }
    this->expect_kw("import");
    int paren = 0;
    if (this->is_op("(")) { paren = 1; this->advance(); }
    while (1) {
        if (paren && this->is_op(")")) break;
        if (this->is_op("*")) {
            this->advance();
            Node *alias = nd("Alias", this->cur()->line, this->cur()->col);
            alias->set_cstr("name", "*");
            n->add_node("names", alias);
        } else {
            Node *alias = nd("Alias", this->cur()->line, this->cur()->col);
            alias->set_str("name", this->expect_name()->text);
            if (this->is_kw("as")) { this->advance(); alias->set_str("asname", this->expect_name()->text); }
            n->add_node("names", alias);
        }
        if (this->is_op(",")) { this->advance(); continue; }
        break;
    }
    if (paren) this->expect_op(")");
    return n;
}

Node * Parser::parse_small(void) {
    Token *t = this->cur();
    if (t->kind == T_NAME && t->text.eq("type") && this->peek(1)->kind == T_NAME) {
        /* PEP 695 type alias statement: `type X[T] = value` */
        Token *kw = this->cur();
        this->advance();
        Token *nm = this->expect_name();
        Node *al = nd("TypeAlias", kw->line, kw->col);
        Node *name_node = nd("Name", nm->line, nm->col);
        name_node->set_str("id", nm->text);
        al->set_node("name", name_node);
        this->parse_type_params_into(al);
        this->expect_op("=");
        al->set_node("value", this->parse_exprlist(0));
        return al;
    }
    Token *pk = this->peek(1);
    if (t->kind == T_NAME && t->text.eq("lazy") && pk->kind == T_KEYWORD &&
        (pk->text.eq("import") || pk->text.eq("from"))) {
        this->advance();
        Node *imp = this->is_kw("import") ? this->parse_import() : this->parse_import_from();
        imp->set_bool("is_lazy", 1);
        return imp;
    }
    if (t->kind == T_KEYWORD) {
        if (t->text.eq("pass")) { this->advance(); return nd("Pass", t->line, t->col); }
        if (t->text.eq("break")) { this->advance(); return nd("Break", t->line, t->col); }
        if (t->text.eq("continue")) { this->advance(); return nd("Continue", t->line, t->col); }
        if (t->text.eq("return")) {
            this->advance();
            Node *n = nd("Return", t->line, t->col);
            if (!(this->cur()->kind == T_NEWLINE || this->cur()->kind == T_EOF || this->is_op(";")))
                n->set_node("value", this->parse_exprlist(1));
            return n;
        }
        if (t->text.eq("raise")) {
            this->advance();
            Node *n = nd("Raise", t->line, t->col);
            if (!(this->cur()->kind == T_NEWLINE || this->cur()->kind == T_EOF || this->is_op(";"))) {
                n->set_node("exc", this->parse_expr());
                if (this->is_kw("from")) { this->advance(); n->set_node("cause", this->parse_expr()); }
            }
            return n;
        }
        if (t->text.eq("del")) {
            this->advance();
            Node *n = nd("Delete", t->line, t->col);
            Node *first = this->parse_star_item(1);
            n->add_node("targets", first);
            while (this->is_op(",")) {
                this->advance();
                if (this->cur()->kind == T_NEWLINE || this->cur()->kind == T_EOF) break;
                n->add_node("targets", this->parse_star_item(1));
            }
            return n;
        }
        if (t->text.eq("assert")) {
            this->advance();
            Node *n = nd("Assert", t->line, t->col);
            n->set_node("test", this->parse_expr());
            if (this->is_op(",")) { this->advance(); n->set_node("msg", this->parse_expr()); }
            return n;
        }
        if (t->text.eq("global") || t->text.eq("nonlocal")) {
            int is_global = t->text.eq("global");
            this->advance();
            Node *n = nd(is_global ? "Global" : "Nonlocal", t->line, t->col);
            while (1) {
                n->set_str("names", this->expect_name()->text);
                if (this->is_op(",")) { this->advance(); continue; }
                break;
            }
            return n;
        }
        if (t->text.eq("import")) return this->parse_import();
        if (t->text.eq("from")) return this->parse_import_from();
    }
    if (this->is_kw("yield")) {
        Node *n = nd("Expr", t->line, t->col);
        n->set_node("value", this->parse_yield());
        return n;
    }

    Node *first = this->parse_exprlist(1);
    if (this->is_op(":")) {
        this->advance();
        Node *n = nd("AnnAssign", t->line, t->col);
        if (!first->is_assignable()) this->parse_die("illegal target for annotation");
        n->set_node("target", first);
        n->set_node("annotation", this->parse_expr());
        if (this->is_op("=")) { this->advance(); n->set_node("value", this->parse_exprlist(1)); }
        return n;
    }
    if (this->is_augassign()) {
        Token *op = this->cur();
        this->advance();
        Node *n = nd("AugAssign", t->line, t->col);
        if (!first->is_assignable()) this->parse_die("illegal expression for augmented assignment");
        n->set_node("target", first);
        n->set_str("op", op->text);
        n->set_node("value", this->is_kw("yield") ? this->parse_yield() : this->parse_exprlist(1));
        return n;
    }
    if (this->is_op("=")) {
        Node *n = nd("Assign", t->line, t->col);
        Node *target = first;
        while (this->is_op("=")) {
            if (!target->is_assignable()) this->parse_die("cannot assign to this expression");
            n->add_node("targets", target);
            this->advance();
            Node *rhs = this->is_kw("yield") ? this->parse_yield() : this->parse_exprlist(1);
            if (this->is_op("=")) { target = rhs; continue; }
            n->set_node("value", rhs);
            break;
        }
        return n;
    }
    Node *n = nd("Expr", t->line, t->col);
    n->set_node("value", first);
    return n;
}

void Parser::parse_decorated(Node *owner, const char *field) {
    Node *decos = (Node *)arena_alloc(sizeof(Node));
    memset(decos, 0, sizeof(Node));
    decos->type = "__deco__";
    decos->nf = 1;
    decos->f[0].key = "items";
    decos->f[0].kind = 2;
    while (this->is_op("@")) {
        this->advance();
        Node *d = this->parse_expr();
        if (this->cur()->kind == T_NEWLINE) this->advance();
        decos->add_node("items", d);
    }
    Node *def = nullptr;
    if (this->is_kw("def")) def = this->parse_funcdef(0);
    else if (this->is_kw("class")) def = this->parse_classdef();
    else if (this->is_kw("async")) { this->advance(); def = this->parse_funcdef(1); }
    else this->parse_die("expected a function or class after decorator");
    for (int k = 0; k < decos->f[0].n; k++) def->add_node("decorators", decos->f[0].items[k]);
    owner->add_node(field, def);
}



Node * Parser::parse_pattern_literal(void) {
    Token *t = this->cur();
    if (this->is_op("-")) {
        this->advance();
        Token *n = this->cur();
        if (n->kind != T_NUMBER) this->parse_die("invalid pattern literal");
        this->advance();
        Node *c = nd("Constant", t->line, t->col);
        c->set_cstr("kind", "number");
        char *nb = (char *)arena_alloc((size_t)n->text.len + 2);
        nb[0] = '-';
        memcpy(nb + 1, n->text.p, (size_t)n->text.len);
        nb[n->text.len + 1] = 0;
        Slice sv;
        sv.p = nb;
        sv.len = n->text.len + 1;
        c->set_str("value", sv);
        return c;
    }
    if (t->kind == T_NUMBER || t->kind == T_STRING) return this->parse_atom();
    if (this->is_kw("None") || this->is_kw("True") || this->is_kw("False") || this->is_op("...")) return this->parse_atom();
    this->parse_die("expected a literal pattern");
    return nullptr;
}

Node * Parser::pat_maybe_star(void) {
    if (this->is_op("*")) {
        Token *t = this->cur();
        this->advance();
        Node *st = nd("MatchStar", t->line, t->col);
        Token *nm = this->expect_name();
        if (!nm->text.eq("_")) st->set_str("name", nm->text);
        return st;
    }
    return this->parse_pattern_or();
}

Node * Parser::pat_closed(void) {
    Token *t = this->cur();
    if (this->is_kw("None") || this->is_kw("True") || this->is_kw("False")) {
        this->advance();
        Node *n = nd("MatchSingleton", t->line, t->col);
        n->set_str("value", t->text);
        return n;
    }
    if (this->is_op("[")) {
        this->advance();
        Node *seq = nd("MatchSequence", t->line, t->col);
        seq->fget("patterns", 2);
        while (!this->is_op("]")) {
            seq->add_node("patterns", this->pat_maybe_star());
            if (this->is_op(",")) this->advance();
            else break;
        }
        this->expect_op("]");
        return seq;
    }
    if (this->is_op("(")) {
        this->advance();
        if (this->is_op(")")) {
            this->advance();
            Node *seq = nd("MatchSequence", t->line, t->col);
            seq->fget("patterns", 2);
            return seq;
        }
        Node *first = this->pat_maybe_star();
        if (this->is_op(",")) {
            Node *seq = nd("MatchSequence", t->line, t->col);
            seq->add_node("patterns", first);
            while (this->is_op(",")) {
                this->advance();
                if (this->is_op(")")) break;
                seq->add_node("patterns", this->pat_maybe_star());
            }
            this->expect_op(")");
            return seq;
        }
        this->expect_op(")");
        return first;
    }
    if (this->is_op("{")) {
        this->advance();
        Node *m = nd("MatchMapping", t->line, t->col);
        m->fget("keys", 2);
        m->fget("patterns", 2);
        while (!this->is_op("}")) {
            if (this->is_op("**")) {
                this->advance();
                Token *nm = this->expect_name();
                if (!nm->text.eq("_")) m->set_str("rest", nm->text);
            } else {
                Node *key = this->parse_pattern_literal();
                m->add_node("keys", key);
                this->expect_op(":");
                m->add_node("patterns", this->parse_pattern_or());
            }
            if (this->is_op(",")) this->advance();
            else break;
        }
        this->expect_op("}");
        return m;
    }
    if (t->kind == T_NUMBER || t->kind == T_STRING || this->is_op("-")) {
        Node *lit = this->parse_pattern_literal();
        Node *v = nd("MatchValue", t->line, t->col);
        v->set_node("value", lit);
        return v;
    }
    if (t->kind == T_NAME) {
        this->advance();
        Node *val = nd("Name", t->line, t->col);
        val->set_str("id", t->text);
        int dotted = 0;
        while (this->is_op(".")) {
            this->advance();
            Token *nm = this->expect_name();
            Node *at = nd("Attribute", val->line, val->col);
            at->set_node("value", val);
            at->set_str("attr", nm->text);
            val = at;
            dotted = 1;
        }
        if (this->is_op("(")) {
            this->advance();
            Node *cls = nd("MatchClass", t->line, t->col);
            cls->set_node("cls", val);
            cls->fget("patterns", 2);
            cls->fget("kwd_attrs", 4);
            cls->fget("kwd_patterns", 2);
            while (!this->is_op(")")) {
                Token *pk = this->peek(1);
                if (this->cur()->kind == T_NAME && pk->kind == T_OP && pk->text.eq("=")) {
                    Token *attr = this->cur();
                    this->advance();
                    this->advance();
                    cls->add_str("kwd_attrs", attr->text);
                    cls->add_node("kwd_patterns", this->pat_maybe_star());
                } else {
                    cls->add_node("patterns", this->pat_maybe_star());
                }
                if (this->is_op(",")) this->advance();
                else break;
            }
            this->expect_op(")");
            return cls;
        }
        if (dotted) {
            Node *v = nd("MatchValue", t->line, t->col);
            v->set_node("value", val);
            return v;
        }
        if (t->text.eq("_")) {
            Node *w = nd("MatchAs", t->line, t->col);
            return w;
        }
        Node *cap = nd("MatchAs", t->line, t->col);
        cap->set_str("name", t->text);
        return cap;
    }
    this->parse_die("invalid pattern");
    return nullptr;
}

Node * Parser::parse_pattern_or(void) {
    Node *first = this->pat_closed();
    if (!this->is_op("|")) return first;
    Node *or_n = nd("MatchOr", first->line, first->col);
    or_n->add_node("patterns", first);
    while (this->is_op("|")) {
        this->advance();
        or_n->add_node("patterns", this->pat_closed());
    }
    return or_n;
}

Node * Parser::parse_pattern_as(void) {
    Node *first = this->parse_pattern_or();
    if (this->is_kw("as")) {
        this->advance();
        Token *nm = this->expect_name();
        Node *a = nd("MatchAs", first->line, first->col);
        a->set_node("pattern", first);
        a->set_str("name", nm->text);
        return a;
    }
    return first;
}

Node * Parser::parse_pattern(void) {
    Node *first = this->parse_pattern_as();
    if (!this->is_op(",")) return first;
    Node *seq = nd("MatchSequence", first->line, first->col);
    seq->add_node("patterns", first);
    while (this->is_op(",")) {
        this->advance();
        if (this->is_op(":") || this->is_kw("if")) break;
        seq->add_node("patterns", this->parse_pattern_as());
    }
    return seq;
}

Node * Parser::parse_match(void) {
    Token *t = this->cur();
    this->advance(); /* 'match' */
    Node *n = nd("Match", t->line, t->col);
    n->set_node("subject", this->parse_exprlist(0));
    this->expect_op(":");
    if (this->cur()->kind == T_NEWLINE) this->advance();
    if (this->cur()->kind != T_INDENT) this->parse_die("expected an indented block");
    this->advance();
    while (this->cur()->kind != T_DEDENT && this->cur()->kind != T_EOF) {
        if (this->cur()->kind == T_NEWLINE) { this->advance(); continue; }
        Token *ct = this->cur();
        if (!(ct->kind == T_NAME && ct->text.eq("case"))) this->parse_die("expected 'case'");
        this->advance();
        Node *c = nd("match_case", ct->line, ct->col);
        c->set_node("pattern", this->parse_pattern());
        if (this->is_kw("if")) { this->advance(); c->set_node("guard", this->parse_namedexpr()); }
        this->expect_op(":");
        this->parse_suite(c, "body");
        n->add_node("cases", c);
    }
    if (this->cur()->kind == T_DEDENT) this->advance();
    return n;
}

int Parser::at_match_stmt(void) {
    Token *t = this->cur();
    if (!(t->kind == T_NAME && t->text.eq("match"))) return 0;
    Token *nx = this->peek(1);
    if (nx->kind == T_NAME || nx->kind == T_NUMBER || nx->kind == T_STRING) return 1;
    if (nx->kind == T_KEYWORD && (nx->text.eq("True") || nx->text.eq("False") || nx->text.eq("None"))) return 1;
    if (nx->kind == T_OP && (nx->text.eq("{") || nx->text.eq("["))) return 1;
    return 0;
}

void Parser::parse_stmt(Node *owner, const char *field) {
    Token *t = this->cur();
    if (this->is_op("@")) {
        this->parse_decorated(owner, field);
        return;
    }
    if (this->at_match_stmt()) { owner->add_node(field, this->parse_match()); return; }
    if (t->kind == T_KEYWORD) {
        if (t->text.eq("if")) { owner->add_node(field, this->parse_if()); return; }
        if (t->text.eq("while")) { owner->add_node(field, this->parse_while()); return; }
        if (t->text.eq("for")) { owner->add_node(field, this->parse_for(0)); return; }
        if (t->text.eq("try")) { owner->add_node(field, this->parse_try()); return; }
        if (t->text.eq("with")) { owner->add_node(field, this->parse_with(0)); return; }
        if (t->text.eq("def")) { owner->add_node(field, this->parse_funcdef(0)); return; }
        if (t->text.eq("class")) { owner->add_node(field, this->parse_classdef()); return; }
        if (t->text.eq("async")) {
            this->advance();
            if (this->is_kw("def")) { owner->add_node(field, this->parse_funcdef(1)); return; }
            if (this->is_kw("for")) { owner->add_node(field, this->parse_for(1)); return; }
            if (this->is_kw("with")) { owner->add_node(field, this->parse_with(1)); return; }
            this->parse_die("expected def/for/with after async");
        }
        if (t->text.eq("elif") || t->text.eq("else") || t->text.eq("except") ||
            t->text.eq("finally"))
            this->parse_die("unexpected clause");
    }
    this->parse_simple_line(owner, field);
}

void Parser::parse_simple_line(Node *owner, const char *field) {
    for (;;) {
        owner->add_node(field, this->parse_small());
        if (this->is_op(";")) {
            this->advance();
            if (this->cur()->kind == T_NEWLINE || this->cur()->kind == T_EOF) break;
            continue;
        }
        break;
    }
    if (this->cur()->kind == T_NEWLINE) this->advance();
    else if (this->cur()->kind == T_EOF) { /* ok: last line */ }
    else this->parse_die("expected a newline");
}

Node * Parser::parse_module(void) {
    Node *mod = nd("Module", 1, 1);
    mod->fget("body", 2);
    while (this->cur()->kind != T_EOF) {
        if (this->cur()->kind == T_NEWLINE) { this->advance(); continue; }
        if (this->cur()->kind == T_DEDENT || this->cur()->kind == T_INDENT) { this->advance(); continue; }
        this->parse_stmt(mod, "body");
    }
    return mod;
}

/* ------------------------------------------------------------------ */
/* emitters                                                            */
/* ------------------------------------------------------------------ */

static void json_str(string<arena> *b, Slice s) {
    buf_putc(b, '"');
    const unsigned char *p = (const unsigned char *)s.p;
    for (int i = 0; i < s.len; i++) {
        unsigned char c = p[i];
        switch (c) {
            case '"': buf_puts(b, "\\\""); break;
            case '\\': buf_puts(b, "\\\\"); break;
            case '\n': buf_puts(b, "\\n"); break;
            case '\r': buf_puts(b, "\\r"); break;
            case '\t': buf_puts(b, "\\t"); break;
            default:
                if (c < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    buf_puts(b, "\\u00");
                    buf_putc(b, hex[(c >> 4) & 15]);
                    buf_putc(b, hex[c & 15]);
                } else buf_putc(b, (char)c);
        }
    }
    buf_putc(b, '"');
}

void Node::emit_json(string<arena> *b) {
    buf_puts(b, "{\"type\":\"");
    buf_puts(b, this->type);
    buf_putc(b, '"');
    buf_puts(b, ",\"line\":");
    buf_putint(b, this->line);
    buf_puts(b, ",\"col\":");
    buf_putint(b, this->col);
    for (int i = 0; i < this->nf; i++) {
        Field *f = &this->f[i];
        buf_puts(b, ",\"");
        buf_puts(b, f->key);
        buf_puts(b, "\":");
        if (f->kind == 0) json_str(b, f->str);
        else if (f->kind == 1) {
            if (f->node == nullptr) buf_puts(b, "null");
            else f->node->emit_json(b);
        }
        else if (f->kind == 3) buf_puts(b, f->b ? "true" : "false");
        else if (f->kind == 4) {
            buf_putc(b, '[');
            for (int k = 0; k < f->sn; k++) {
                if (k) buf_putc(b, ',');
                json_str(b, f->strs[k]);
            }
            buf_putc(b, ']');
        } else {
            buf_putc(b, '[');
            for (int k = 0; k < f->n; k++) {
                if (k) buf_putc(b, ',');
                if (f->items[k] == nullptr) buf_puts(b, "null");
                else f->items[k]->emit_json(b);
            }
            buf_putc(b, ']');
        }
    }
    buf_putc(b, '}');
}

static int sexp_atom_ok(Slice s) {
    if (s.len == 0) return 0;
    for (int i = 0; i < s.len; i++) {
        char c = s.p[i];
        if (c == ' ' || c == '(' || c == ')' || c == '"' || c == '\\' || c == '\n' || c == '\t') return 0;
    }
    return 1;
}

static void sexp_str(string<arena> *b, Slice s) {
    if (sexp_atom_ok(s)) { buf_putn(b, s.p, (size_t)s.len); return; }
    buf_putc(b, '"');
    for (int i = 0; i < s.len; i++) {
        char c = s.p[i];
        if (c == '"' || c == '\\') buf_putc(b, '\\');
        if (c == '\n') { buf_puts(b, "\\n"); continue; }
        if (c == '\t') { buf_puts(b, "\\t"); continue; }
        if (c == '\r') { buf_puts(b, "\\r"); continue; }
        buf_putc(b, c);
    }
    buf_putc(b, '"');
}

void Node::emit_sexp(string<arena> *b) {
    buf_putc(b, '(');
    buf_puts(b, this->type);
    for (int i = 0; i < this->nf; i++) {
        Field *f = &this->f[i];
        buf_puts(b, " :");
        buf_puts(b, f->key);
        buf_putc(b, ' ');
        if (f->kind == 0) sexp_str(b, f->str);
        else if (f->kind == 1) {
            if (f->node == nullptr) buf_puts(b, "nil");
            else f->node->emit_sexp(b);
        }
        else if (f->kind == 3) buf_puts(b, f->b ? "#t" : "#f");
        else if (f->kind == 4) {
            buf_putc(b, '(');
            for (int k = 0; k < f->sn; k++) {
                if (k) buf_putc(b, ' ');
                sexp_str(b, f->strs[k]);
            }
            buf_putc(b, ')');
        } else {
            buf_putc(b, '(');
            for (int k = 0; k < f->n; k++) {
                if (k) buf_putc(b, ' ');
                if (f->items[k] == nullptr) buf_puts(b, "nil");
                else f->items[k]->emit_sexp(b);
            }
            buf_putc(b, ')');
        }
    }
    buf_putc(b, ')');
}

void Node::count_nodes(int *total, int *depth, int d) {
    (*total)++;
    if (d > *depth) *depth = d;
    for (int i = 0; i < this->nf; i++) {
        Field *f = &this->f[i];
        if (f->kind == 1) {
            if (f->node != nullptr) f->node->count_nodes(total, depth, d + 1);
        } else if (f->kind == 2) {
            for (int k = 0; k < f->n; k++)
                if (f->items[k] != nullptr) f->items[k]->count_nodes(total, depth, d + 1);
        }
    }
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

char * AstArena::read_all(FILE *fp, int *out_len) {
    string<arena> buf = "";
    char chunk[65536];
    size_t got;
    while ((got = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
        for (size_t i = 0; i < got; i++) buf.push(chunk[i]);
    }
    int len = (int)buf.length();
    char *out = (char *)this->alloc((size_t)len + 1);
    memcpy(out, buf.c_str(), (size_t)len);
    out[len] = 0;
    buf.drop();
    *out_len = len;
    return out;
}

void TokVec::print(void) {
    static const char *const names[] = { "EOF", "NAME", "NUMBER", "STRING", "OP", "KEYWORD",
                                         "NEWLINE", "INDENT", "DEDENT" };
    int total = this->size();
    for (int i = 0; i < total; i++) {
        Token *t = this->ptr(i);
        printf("%4d:%-3d %-8s ", t->line, t->col, names[t->kind]);
        for (int k = 0; k < t->text.len; k++) {
            char c = t->text.p[k];
            if (c == '\n') printf("\\n");
            else if (c == '\t') printf("\\t");
            else putchar(c);
        }
        putchar('\n');
    }
}

static void usage(FILE *out) {
    fprintf(out,
        "cpython %s - zero-copy Python 3 parser (C+)\n"
        "\n"
        "usage: cpython [options] [file.py | -]\n"
        "  --json      emit the AST as JSON (default)\n"
        "  --sexp      emit the AST as an S-expression\n"
        "  --tokens    print the token stream\n"
        "  --stats     print token/node counts and elapsed time\n"
        "  --bench N   parse the input N times in-process and report the timing\n"
        "  -e CODE     parse CODE instead of a file\n"
        "  -h --help   show this help\n"
        "  --version   print the version\n"
        "\n"
        "With no file (or '-'), the source is read from stdin.\n",
        "0.1.0");
}

int main(int argc, char **argv) {
    const char *path = nullptr;
    const char *code = nullptr;
    int mode = 0; /* 0 json, 1 sexp, 2 tokens, 3 stats */
    int bench = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--json") == 0) mode = 0;
        else if (strcmp(a, "--sexp") == 0) mode = 1;
        else if (strcmp(a, "--tokens") == 0) mode = 2;
        else if (strcmp(a, "--stats") == 0) mode = 3;
        else if (strcmp(a, "--bench") == 0 && i + 1 < argc) bench = atoi(argv[++i]);
        else if (strcmp(a, "-e") == 0 && i + 1 < argc) code = argv[++i];
        else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) { usage(stdout); return 0; }
        else if (strcmp(a, "--version") == 0) { printf("cpython 0.1.0\n"); return 0; }
        else if (strcmp(a, "-") == 0) path = nullptr;
        else if (a[0] == '-') { fprintf(stderr, "cpython: unknown option '%s'\n", a); return 2; }
        else path = a;
    }

    g_ast_storage = AstArena(AST_ARENA_BYTES);
    AstArena src_mem = AstArena(SRC_ARENA_BYTES);
    if (!g_ast_storage.is_ready() || !src_mem.is_ready()) { fprintf(stderr, "cpython: cannot allocate the arena\n"); return 2; }
    g_ast = &g_ast_storage;

    char *src = nullptr;
    int len = 0;
    if (code) {
        len = (int)strlen(code);
        src = (char *)src_mem.alloc((size_t)len + 1);
        memcpy(src, code, (size_t)len + 1);
        g_file = "<string>";
    } else if (path) {
        FILE *fp = fopen(path, "rb");
        if (!fp) { fprintf(stderr, "cpython: cannot open '%s'\n", path != nullptr ? path : "?"); return 2; }
        src = src_mem.read_all(fp, &len);
        fclose(fp);
        g_file = path;
    } else {
        src = src_mem.read_all(stdin, &len);
        g_file = "<stdin>";
    }

    if (bench > 0) {
        struct timespec t0, t1;
        timespec_get(&t0, TIME_UTC);
        int nodes = 0, toks = 0;
        for (int k = 0; k < bench; k++) {
            arena_reset();
            TokVec btv = TokVec();
            Lex blx = Lex(src, len);
            blx.run(&btv);
            Parser bps = Parser(&btv);
            Node *bmod = bps.parse_module();
            int depth = 0;
            nodes = 0;
            bmod->count_nodes(&nodes, &depth, 0);
            toks = btv.size();
        }
        timespec_get(&t1, TIME_UTC);
        double total_ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        string<arena> sb = "";
        buf_puts(&sb, "parses: "); buf_putint(&sb, bench);
        buf_puts(&sb, "\ntotal_us: "); buf_putint(&sb, (long)(total_ms * 1000.0));
        buf_puts(&sb, "\nper_parse_us: "); buf_putint(&sb, (long)(total_ms * 1000.0 / bench));
        buf_puts(&sb, "\nnodes: "); buf_putint(&sb, nodes);
        buf_puts(&sb, "\ntokens: "); buf_putint(&sb, toks);
        buf_putc(&sb, '\n');
        if (fwrite(sb.c_str(), 1, sb.length(), stdout) != sb.length()) return 2;
        sb.drop();
        return 0;
    }

    TokVec tv = TokVec();
    Lex lx = Lex(src, len);
    lx.run(&tv);

    if (mode == 2) { tv.print(); return 0; }

    Parser ps = Parser(&tv);
    Node *mod = ps.parse_module();

    if (mode == 3) {
        int total = 0, depth = 0;
        mod->count_nodes(&total, &depth, 0);
        string<arena> sb = "";
        buf_puts(&sb, "tokens: "); buf_putint(&sb, tv.n);
        buf_puts(&sb, "\nnodes: "); buf_putint(&sb, total);
        buf_puts(&sb, "\ndepth: "); buf_putint(&sb, depth);
        buf_puts(&sb, "\nbytes: "); buf_putint(&sb, len); buf_putc(&sb, '\n');
        if (fwrite(sb.c_str(), 1, sb.length(), stdout) != sb.length()) return 2;
        sb.drop();
        return 0;
    }

    string<arena> out = "";
    if (mode == 0) { mod->emit_json(&out); buf_putc(&out, '\n'); }
    else { mod->emit_sexp(&out); buf_putc(&out, '\n'); }
    if (out.length() && fwrite(out.c_str(), 1, out.length(), stdout) != out.length()) return 2;
    out.drop();
    return 0;
}
