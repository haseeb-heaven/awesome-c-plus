/*
 * python-parser — a zero-copy Python 3 lexer + parser written in C+.
 *
 * Every token and every AST literal/name is a Slice {ptr, len} pointing into
 * the source buffer that is read once and never copied. AST nodes come from a
 * chunked bump arena, so a parse does a handful of malloc() calls in total.
 *
 * CLI:  python-parser [--json|--sexp|--tokens|--stats] [file.py|-]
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
typedef struct Slice { const char *p; int len; } Slice;

static Slice slice(const char *p, int len) { Slice s = { p, len }; return s; }
static Slice slice_cstr(const char *p) { Slice s = { p, (int)strlen(p) }; return s; }
static int slice_eq(Slice s, const char *lit) {
    int n = (int)strlen(lit);
    return s.len == n && memcmp(s.p, lit, (size_t)n) == 0;
}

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

    void *alloc(size_t n) {
        error e = error();
        void *p = stdlib_arena_alloc(&this->mem, n, 16, &e);
        if (p == nullptr) { fprintf(stderr, "python-parser: out of memory\n"); exit(2); }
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

static void syntax_die(int line, int col, const char *fmt, ...) {
    va_list ap;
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

typedef struct { TokKind kind; Slice text; int line, col; } Token;

typedef struct { Token *v; int n, cap; } TokVec;

static void tv_push(TokVec *tv, TokKind k, Slice s, int line, int col) {
    if (tv->n == tv->cap) {
        int nc = tv->cap ? tv->cap * 2 : 256;
        Token *nv = (Token *)arena_alloc(sizeof(Token) * (size_t)nc);
        if (tv->n) memcpy(nv, tv->v, sizeof(Token) * (size_t)tv->n);
        tv->v = nv;
        tv->cap = nc;
    }
    Token *t = &tv->v[tv->n++];
    t->kind = k; t->text = s; t->line = line; t->col = col;
}

static const char *const KEYWORDS[] = {
    "False", "None", "True", "and", "as", "assert", "async", "await", "break",
    "class", "continue", "def", "del", "elif", "else", "except", "finally",
    "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal",
    "not", "or", "pass", "raise", "return", "try", "while", "with", "yield", nullptr
};

static int is_keyword(Slice s) {
    for (int i = 0; KEYWORDS[i]; i++)
        if (slice_eq(s, KEYWORDS[i])) return 1;
    return 0;
}

static const char *const OPS3[] = { "**=", "//=", ">>=", "<<=", "...", nullptr };
static const char *const OPS2[] = {
    "**", "//", "==", "!=", "<=", ">=", "<<", ">>", "+=", "-=", "*=", "/=",
    "%=", "&=", "|=", "^=", "@=", "->", ":=", nullptr
};
static const char *const OPS1 = "()[]{}:,.;=+-*/%|&^~<>@";

typedef struct {
    const char *src;
    int len, pos;
    int line, line_start;
    int nindent;
    int indents[1024];
    int depth;       /* bracket nesting; newlines inside brackets are ignored */
    int at_bol;      /* next token starts a logical line */
} Lex;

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

static int lex_string(Lex *lx, int line, int col, int start) {
    const char *src = lx->src;
    int n = lx->len;
    int p = start;
    while (p < n && src[p] != '\'' && src[p] != '"') p++;
    if (p >= n) syntax_die(line, col, "unterminated string literal");
    char q = src[p];
    int triple = (p + 2 < n && src[p + 1] == q && src[p + 2] == q);
    int i = p + (triple ? 3 : 1);
    if (i > n) syntax_die(line, col, "unterminated string literal");
    while (i < n) {
        char c = src[i];
        if (c == '\\') {
            if (i + 1 < n && src[i + 1] == '\n') { lx->line++; lx->line_start = i + 2; }
            i += 2;
            continue;
        }
        if (c == q) {
            if (!triple) { i++; lx->pos = i; return i - start; }
            if (i + 2 < n && src[i + 1] == q && src[i + 2] == q) { i += 3; lx->pos = i; return i - start; }
            i++;
            continue;
        }
        if (c == '\n') {
            if (!triple) syntax_die(line, col, "unterminated string literal");
            lx->line++; lx->line_start = i + 1;
            i++;
            continue;
        }
        i++;
    }
    syntax_die(line, col, "unterminated string literal");
    return 0;
}

static int lex_number(Lex *lx, int line, int col) {
    const char *src = lx->src;
    int n = lx->len, s = lx->pos, i = s;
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
    lx->pos = i;
    return i - s;
}

static void lex_run(Lex *lx, TokVec *tv) {
    const char *src = lx->src;
    int n = lx->len;
    lx->indents[0] = 0;
    lx->nindent = 1;
    lx->at_bol = 1;

    for (;;) {
        if (lx->at_bol) {
            int col = 0, p = lx->pos;
            while (p < n) {
                if (src[p] == ' ') { col++; p++; }
                else if (src[p] == '\t') { col = (col / 8 + 1) * 8; p++; }
                else if (src[p] == '\f') { col = 0; p++; }
                else break;
            }
            if (p >= n) { lx->pos = p; break; }
            if (src[p] == '\n' || src[p] == '\r') {
                p++; if (p < n && src[p - 1] == '\r' && src[p] == '\n') p++;
                lx->pos = p; lx->line++; lx->line_start = p;
                continue;
            }
            if (src[p] == '#') {
                while (p < n && src[p] != '\n' && src[p] != '\r') p++;
                if (p < n) { if (src[p] == '\r' && p + 1 < n && src[p + 1] == '\n') p++; p++; }
                lx->pos = p; lx->line++; lx->line_start = p;
                continue;
            }
            int top = lx->indents[lx->nindent - 1];
            if (col > top) {
                lx->indents[lx->nindent++] = col;
                tv_push(tv, T_INDENT, slice(src + p, 0), lx->line, p - lx->line_start + 1);
            } else if (col < top) {
                while (lx->nindent > 1 && lx->indents[lx->nindent - 1] > col) {
                    lx->nindent--;
                    tv_push(tv, T_DEDENT, slice(src + p, 0), lx->line, p - lx->line_start + 1);
                }
                if (lx->indents[lx->nindent - 1] != col)
                    syntax_die(lx->line, p - lx->line_start + 1,
                               "unindent does not match any outer indentation level");
            }
            lx->pos = p;
            lx->at_bol = 0;
        }

        /* skip blanks */
        while (lx->pos < n && (src[lx->pos] == ' ' || src[lx->pos] == '\t' || src[lx->pos] == '\f'))
            lx->pos++;
        if (lx->pos >= n) break;

        char c = src[lx->pos];
        int line = lx->line;
        int col = lx->pos - lx->line_start + 1;

        if (c == '#') {
            while (lx->pos < n && src[lx->pos] != '\n' && src[lx->pos] != '\r') lx->pos++;
            continue;
        }
        if (c == '\\') {
            int q = lx->pos + 1;
            if (q < n && src[q] == '\r') q++;
            if (q < n && src[q] == '\n') {
                lx->pos = q + 1;
                lx->line++;
                lx->line_start = lx->pos;
                continue;
            }
            syntax_die(line, col, "unexpected character after line continuation character");
        }
        if (c == '\n' || c == '\r') {
            int p = lx->pos;
            if (c == '\r' && p + 1 < n && src[p + 1] == '\n') p += 2; else p++;
            lx->pos = p;
            lx->line++;
            lx->line_start = p;
            if (lx->depth == 0) {
                if (tv->n > 0) {
                    TokKind lk = tv->v[tv->n - 1].kind;
                    if (lk != T_NEWLINE && lk != T_INDENT && lk != T_DEDENT)
                        tv_push(tv, T_NEWLINE, slice(src + (p - 1), 1), line, col);
                }
                lx->at_bol = 1;
            }
            continue;
        }

        /* string with prefix, or identifier */
        int pref = string_prefix_len(src, lx->pos, n);
        if (pref >= 0) {
            int start = lx->pos;
            int len = lex_string(lx, line, col, lx->pos);
            tv_push(tv, T_STRING, slice(src + start, len), line, col);
            continue;
        }
        if (is_ident_start((unsigned char)c)) {
            int start = lx->pos, i = lx->pos;
            while (i < n && is_ident_cont((unsigned char)src[i])) i++;
            Slice s = slice(src + start, i - start);
            lx->pos = i;
            tv_push(tv, is_keyword(s) ? T_KEYWORD : T_NAME, s, line, col);
            continue;
        }
        if (isdigit((unsigned char)c) || (c == '.' && lx->pos + 1 < n && isdigit((unsigned char)src[lx->pos + 1]))) {
            int start = lx->pos;
            int len = lex_number(lx, line, col);
            tv_push(tv, T_NUMBER, slice(src + start, len), line, col);
            continue;
        }

        /* operators */
        int matched = 0;
        for (int k = 0; OPS3[k] && !matched; k++) {
            if (lx->pos + 3 <= n && memcmp(src + lx->pos, OPS3[k], 3) == 0) {
                tv_push(tv, T_OP, slice(src + lx->pos, 3), line, col);
                lx->pos += 3; matched = 1;
            }
        }
        for (int k = 0; OPS2[k] && !matched; k++) {
            if (lx->pos + 2 <= n && memcmp(src + lx->pos, OPS2[k], 2) == 0) {
                tv_push(tv, T_OP, slice(src + lx->pos, 2), line, col);
                lx->pos += 2; matched = 1;
            }
        }
        if (!matched && strchr(OPS1, c)) {
            tv_push(tv, T_OP, slice(src + lx->pos, 1), line, col);
            lx->pos += 1;
            if (c == '(' || c == '[' || c == '{') lx->depth++;
            else if (c == ')' || c == ']' || c == '}') { if (lx->depth > 0) lx->depth--; }
            matched = 1;
        }
        if (!matched) syntax_die(line, col, "invalid character '%c' (0x%02x)", c, (unsigned char)c);
    }

    /* end of input */
    if (tv->n > 0) {
        TokKind lk = tv->v[tv->n - 1].kind;
        if (lk != T_NEWLINE && lk != T_INDENT && lk != T_DEDENT)
            tv_push(tv, T_NEWLINE, slice(src + n, 0), lx->line, 1);
    }
    while (lx->nindent > 1) {
        lx->nindent--;
        tv_push(tv, T_DEDENT, slice(src + n, 0), lx->line, 1);
    }
    tv_push(tv, T_EOF, slice(src + n, 0), lx->line, 1);
}

/* ------------------------------------------------------------------ */
/* AST                                                                 */
/* ------------------------------------------------------------------ */

typedef struct Node Node;

typedef struct {
    const char *key;
    int kind;            /* 0 str, 1 node, 2 list, 3 bool */
    Slice str;
    Node *node;
    Node **items;
    int n, cap;
    int b;
} Field;

struct Node {
    const char *type;
    int line, col;
    int nf;
    Field f[10];
};

static Node *nd(const char *type, int line, int col) {
    Node *n = (Node *)arena_alloc(sizeof(Node));
    memset(n, 0, sizeof(Node));
    n->type = type;
    n->line = line;
    n->col = col;
    return n;
}

static Field *fget(Node *n, const char *key, int kind) {
    for (int i = 0; i < n->nf; i++)
        if (strcmp(n->f[i].key, key) == 0) return &n->f[i];
    if (n->nf >= 10) { fprintf(stderr, "python-parser: too many fields on %s\n", n->type); exit(2); }
    Field *f = &n->f[n->nf++];
    memset(f, 0, sizeof(*f));
    f->key = key;
    f->kind = kind;
    return f;
}

static void set_str(Node *n, const char *key, Slice s) { fget(n, key, 0)->str = s; }
static void set_cstr(Node *n, const char *key, const char *s) { fget(n, key, 0)->str = slice_cstr(s); }
static void set_bool(Node *n, const char *key, int v) { fget(n, key, 3)->b = v; }
static void set_node(Node *n, const char *key, Node *child) { fget(n, key, 1)->node = child; }
static void add_node(Node *n, const char *key, Node *child) {
    Field *f = fget(n, key, 2);
    if (child == nullptr) return;
    if (f->n == f->cap) {
        int nc = f->cap ? f->cap * 2 : 8;
        Node **ni = (Node **)arena_alloc(sizeof(Node *) * (size_t)nc);
        if (f->n) memcpy(ni, f->items, sizeof(Node *) * (size_t)f->n);
        f->items = ni;
        f->cap = nc;
    }
    f->items[f->n++] = child;
}

/* ------------------------------------------------------------------ */
/* parser                                                              */
/* ------------------------------------------------------------------ */

typedef struct { Token *t; int n; int i; } Parser;

static Token *cur(Parser *p) { return &p->t[p->i]; }
static Token *peek(Parser *p, int k) { int j = p->i + k; if (j >= p->n) j = p->n - 1; return &p->t[j]; }
static void advance(Parser *p) { if (p->t[p->i].kind != T_EOF) p->i++; }

static int is_op(Parser *p, const char *s) {
    Token *t = cur(p);
    return t->kind == T_OP && slice_eq(t->text, s);
}
static int is_kw(Parser *p, const char *s) {
    Token *t = cur(p);
    return t->kind == T_KEYWORD && slice_eq(t->text, s);
}
static int peek_kw(Parser *p, int k, const char *s) {
    Token *t = peek(p, k);
    return t->kind == T_KEYWORD && slice_eq(t->text, s);
}

static void parse_die(Parser *p, const char *fmt, ...) {
    Token *t = cur(p);
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (t->kind == T_EOF) syntax_die(t->line, t->col, "unexpected EOF while parsing (%s)", msg);
    if (t->kind == T_NEWLINE) syntax_die(t->line, t->col, "invalid syntax (%s)", msg);
    syntax_die(t->line, t->col, "invalid syntax (%s: '%.*s')", msg, t->text.len, t->text.p);
}

static Token *expect_op(Parser *p, const char *s) {
    if (!is_op(p, s)) parse_die(p, "expected '%s'", s);
    Token *t = cur(p);
    advance(p);
    return t;
}
static void expect_kw(Parser *p, const char *s) {
    if (!is_kw(p, s)) parse_die(p, "expected '%s'", s);
    advance(p);
}
static Token *expect_name(Parser *p) {
    if (cur(p)->kind != T_NAME) parse_die(p, "expected a name");
    Token *t = cur(p);
    advance(p);
    return t;
}

static Node *parse_expr(Parser *p);
static Node *parse_exprlist(Parser *p, int allow_star);
static Node *parse_namedexpr(Parser *p);
static Node *parse_or(Parser *p);
static Node *parse_and(Parser *p);
static Node *parse_not(Parser *p);
static Node *parse_comparison(Parser *p);
static Node *parse_bitor(Parser *p);
static Node *parse_bitxor(Parser *p);
static Node *parse_bitand(Parser *p);
static Node *parse_shift(Parser *p);
static Node *parse_arith(Parser *p);
static Node *parse_term(Parser *p);
static Node *parse_factor(Parser *p);
static Node *parse_power(Parser *p);
static Node *parse_await_primary(Parser *p);
static Node *parse_atom(Parser *p);
static Node *parse_primary(Parser *p);
static Node *parse_yield(Parser *p);
static Node *parse_lambda(Parser *p);
static Node *parse_star_targets(Parser *p, int allow_comma);
static void parse_comprehensions(Parser *p, Node *owner);
static Node *parse_if_from_elif(Parser *p);

static int is_augassign(Parser *p) {
    Token *t = cur(p);
    if (t->kind != T_OP) return 0;
    static const char *const ops[] = { "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
                                       "**=", "//=", "<<=", ">>=", "@=", nullptr };
    for (int i = 0; ops[i]; i++) if (slice_eq(t->text, ops[i])) return 1;
    return 0;
}

static int is_assignable(Node *n) {
    if (!n) return 0;
    if (strcmp(n->type, "Name") == 0 || strcmp(n->type, "Attribute") == 0 ||
        strcmp(n->type, "Subscript") == 0) return 1;
    if (strcmp(n->type, "Tuple") == 0 || strcmp(n->type, "List") == 0) {
        Node *elts = n;
        for (int i = 0; i < elts->nf; i++) {
            if (strcmp(elts->f[i].key, "elts") != 0) continue;
            for (int k = 0; k < elts->f[i].n; k++)
                if (!is_assignable(elts->f[i].items[k])) return 0;
        }
        return 1;
    }
    if (strcmp(n->type, "Starred") == 0) {
        for (int i = 0; i < n->nf; i++)
            if (strcmp(n->f[i].key, "value") == 0) return is_assignable(n->f[i].node);
    }
    return 0;
}

/* -------- expressions -------- */

static Node *parse_lambda(Parser *p);

static Node *parse_expr(Parser *p) {
    if (is_kw(p, "lambda")) return parse_lambda(p);
    Node *body = parse_or(p);
    if (is_kw(p, "if")) {
        advance(p);
        Node *test = parse_or(p);
        expect_kw(p, "else");
        Node *orelse = parse_expr(p);
        Node *n = nd("IfExp", body->line, body->col);
        set_node(n, "test", test);
        set_node(n, "body", body);
        set_node(n, "orelse", orelse);
        return n;
    }
    return body;
}

static Node *parse_namedexpr(Parser *p) {
    Node *t = parse_expr(p);
    if (is_op(p, ":=")) {
        advance(p);
        Node *v = parse_expr(p);
        Node *n = nd("NamedExpr", t->line, t->col);
        set_node(n, "target", t);
        set_node(n, "value", v);
        return n;
    }
    return t;
}

static Node *parse_or(Parser *p) {
    Node *first = parse_and(p);
    if (!is_kw(p, "or")) return first;
    Node *n = nd("BoolOp", first->line, first->col);
    set_cstr(n, "op", "or");
    add_node(n, "values", first);
    while (is_kw(p, "or")) { advance(p); add_node(n, "values", parse_and(p)); }
    return n;
}

static Node *parse_and(Parser *p) {
    Node *first = parse_not(p);
    if (!is_kw(p, "and")) return first;
    Node *n = nd("BoolOp", first->line, first->col);
    set_cstr(n, "op", "and");
    add_node(n, "values", first);
    while (is_kw(p, "and")) { advance(p); add_node(n, "values", parse_not(p)); }
    return n;
}

static Node *parse_not(Parser *p) {
    if (is_kw(p, "not")) {
        Token *t = cur(p);
        advance(p);
        Node *n = nd("UnaryOp", t->line, t->col);
        set_cstr(n, "op", "not");
        set_node(n, "operand", parse_not(p));
        return n;
    }
    return parse_comparison(p);
}

static int comp_op_at(Parser *p, const char **out) {
    Token *t = cur(p);
    if (t->kind == T_OP) {
        static const char *const ops[] = { "==", "!=", "<=", ">=", "<", ">", nullptr };
        for (int i = 0; ops[i]; i++) if (slice_eq(t->text, ops[i])) { *out = ops[i]; return 1; }
        return 0;
    }
    if (t->kind == T_KEYWORD) {
        if (slice_eq(t->text, "in")) { *out = "in"; return 1; }
        if (slice_eq(t->text, "is")) {
            if (peek_kw(p, 1, "not")) { *out = "is not"; return 2; }
            *out = "is"; return 1;
        }
        if (slice_eq(t->text, "not") && peek_kw(p, 1, "in")) { *out = "not in"; return 2; }
    }
    return 0;
}

static Node *parse_comparison(Parser *p) {
    Node *left = parse_bitor(p);
    const char *op = "";
    int k = comp_op_at(p, &op);
    /* chained comparisons nest: a < b < c  ->  Compare(Compare(a,<,b),<,c) */
    while (k) {
        advance(p);
        if (k == 2) advance(p);
        Node *right = parse_bitor(p);
        Node *n = nd("Compare", left->line, left->col);
        set_node(n, "left", left);
        set_cstr(n, "op", op);
        set_node(n, "right", right);
        left = n;
        k = comp_op_at(p, &op);
    }
    return left;
}

static Node *binop(const char *type, Node *left, Node *right, Slice op) {
    Node *n = nd(type, left->line, left->col);
    set_node(n, "left", left);
    set_str(n, "op", op);
    set_node(n, "right", right);
    return n;
}

static Node *parse_bitor(Parser *p) {
    Node *left = parse_bitxor(p);
    while (is_op(p, "|")) {
        Token *t = cur(p);
        advance(p);
        left = binop("BinOp", left, parse_bitxor(p), t->text);
    }
    return left;
}
static Node *parse_bitxor(Parser *p) {
    Node *left = parse_bitand(p);
    while (is_op(p, "^")) {
        Token *t = cur(p);
        advance(p);
        left = binop("BinOp", left, parse_bitand(p), t->text);
    }
    return left;
}
static Node *parse_bitand(Parser *p) {
    Node *left = parse_shift(p);
    while (is_op(p, "&")) {
        Token *t = cur(p);
        advance(p);
        left = binop("BinOp", left, parse_shift(p), t->text);
    }
    return left;
}
static Node *parse_shift(Parser *p) {
    Node *left = parse_arith(p);
    while (is_op(p, "<<") || is_op(p, ">>")) {
        Token *t = cur(p);
        advance(p);
        left = binop("BinOp", left, parse_arith(p), t->text);
    }
    return left;
}
static Node *parse_arith(Parser *p) {
    Node *left = parse_term(p);
    while (is_op(p, "+") || is_op(p, "-")) {
        Token *t = cur(p);
        advance(p);
        left = binop("BinOp", left, parse_term(p), t->text);
    }
    return left;
}
static Node *parse_term(Parser *p) {
    Node *left = parse_factor(p);
    while (is_op(p, "*") || is_op(p, "/") || is_op(p, "//") || is_op(p, "%") || is_op(p, "@")) {
        Token *t = cur(p);
        advance(p);
        left = binop("BinOp", left, parse_factor(p), t->text);
    }
    return left;
}
static Node *parse_factor(Parser *p) {
    if (is_op(p, "+") || is_op(p, "-") || is_op(p, "~")) {
        Token *t = cur(p);
        advance(p);
        Node *n = nd("UnaryOp", t->line, t->col);
        set_str(n, "op", t->text);
        set_node(n, "operand", parse_factor(p));
        return n;
    }
    return parse_power(p);
}
static Node *parse_power(Parser *p) {
    Node *left = parse_await_primary(p);
    if (is_op(p, "**")) {
        Token *t = cur(p);
        advance(p);
        return binop("BinOp", left, parse_factor(p), t->text);
    }
    return left;
}
static Node *parse_await_primary(Parser *p) {
    if (is_kw(p, "await")) {
        Token *t = cur(p);
        advance(p);
        Node *n = nd("Await", t->line, t->col);
        set_node(n, "value", parse_await_primary(p));
        return n;
    }
    return parse_primary(p);
}

/* is current token a NAME followed by '=' (but not '==')? */
static int at_keyword_arg(Parser *p) {
    if (cur(p)->kind != T_NAME) return 0;
    Token *t = peek(p, 1);
    return t->kind == T_OP && slice_eq(t->text, "=");
}

static Node *parse_call_args(Parser *p, Node *call) {
    expect_op(p, "(");
    if (is_op(p, ")")) { advance(p); return call; }
    while (1) {
        if (is_op(p, "*")) {
            Token *t = cur(p);
            advance(p);
            Node *s = nd("Starred", t->line, t->col);
            set_node(s, "value", parse_expr(p));
            add_node(call, "args", s);
        } else if (is_op(p, "**")) {
            Token *t = cur(p);
            advance(p);
            Node *kw = nd("keyword", t->line, t->col);
            set_node(kw, "arg", nullptr);
            set_node(kw, "value", parse_expr(p));
            add_node(call, "keywords", kw);
        } else if (at_keyword_arg(p)) {
            Token *name = cur(p);
            advance(p);
            advance(p); /* '=' */
            Node *kw = nd("keyword", name->line, name->col);
            set_str(kw, "arg", name->text);
            set_node(kw, "value", parse_expr(p));
            add_node(call, "keywords", kw);
        } else {
            Node *e = parse_namedexpr(p);
            if (is_kw(p, "for") || (is_kw(p, "async") && peek_kw(p, 1, "for"))) {
                Node *g = nd("GeneratorExp", e->line, e->col);
                set_node(g, "elt", e);
                parse_comprehensions(p, g);
                e = g;
            }
            add_node(call, "args", e);
        }
        if (is_op(p, ",")) { advance(p); if (is_op(p, ")")) break; continue; }
        break;
    }
    expect_op(p, ")");
    return call;
}

static Node *make_slice_item(Parser *p) {
    Node *lower = nullptr, *upper = nullptr, *step = nullptr;
    Token *t = cur(p);
    if (!is_op(p, ":")) lower = parse_namedexpr(p);
    if (is_op(p, ":")) {
        advance(p);
        if (!is_op(p, ":") && !is_op(p, "]") && !is_op(p, ",")) upper = parse_expr(p);
        if (is_op(p, ":")) {
            advance(p);
            if (!is_op(p, "]") && !is_op(p, ",")) step = parse_expr(p);
        }
    }
    if (!upper && !step && lower) return lower;
    Node *n = nd("Slice", t->line, t->col);
    set_node(n, "lower", lower);
    set_node(n, "upper", upper);
    set_node(n, "step", step);
    return n;
}

static void parse_comprehensions(Parser *p, Node *owner) {
    while (is_kw(p, "for") || (is_kw(p, "async") && peek_kw(p, 1, "for"))) {
        Node *gen = nd("comprehension", cur(p)->line, cur(p)->col);
        if (is_kw(p, "async")) { advance(p); set_bool(gen, "is_async", 1); }
        expect_kw(p, "for");
        set_node(gen, "target", parse_star_targets(p, 1));
        expect_kw(p, "in");
        set_node(gen, "iter", parse_or(p));
        while (is_kw(p, "if")) {
            advance(p);
            add_node(gen, "ifs", parse_or(p));
        }
        add_node(owner, "generators", gen);
    }
}

static Node *parse_primary(Parser *p) {
    Node *n = parse_atom(p);
    for (;;) {
        if (is_op(p, ".")) {
            advance(p);
            Token *name = expect_name(p);
            Node *a = nd("Attribute", n->line, n->col);
            set_node(a, "value", n);
            set_str(a, "attr", name->text);
            n = a;
        } else if (is_op(p, "(")) {
            Node *c = nd("Call", n->line, n->col);
            set_node(c, "func", n);
            parse_call_args(p, c);
            n = c;
        } else if (is_op(p, "[")) {
            advance(p);
            Node *s = nd("Subscript", n->line, n->col);
            set_node(s, "value", n);
            int count = 0;
            Node *first = nullptr, *tup = nullptr;
            for (;;) {
                Node *item = make_slice_item(p);
                if (count == 0) { first = item; count = 1; }
                else {
                    if (!tup) {
                        tup = nd("Tuple", first->line, first->col);
                        add_node(tup, "elts", first);
                    }
                    add_node(tup, "elts", item);
                }
                if (is_op(p, ",")) { advance(p); if (is_op(p, "]")) break; continue; }
                break;
            }
            expect_op(p, "]");
            set_node(s, "slice", tup ? tup : first);
            n = s;
        } else break;
    }
    return n;
}

static Node *parse_star_item(Parser *p, int allow_star) {
    if (allow_star && is_op(p, "*")) {
        Token *t = cur(p);
        advance(p);
        Node *s = nd("Starred", t->line, t->col);
        set_node(s, "value", parse_expr(p));
        return s;
    }
    return parse_namedexpr(p);
}

/* comma-separated expressions; returns Tuple if more than one (or trailing comma) */
static Node *parse_exprlist(Parser *p, int allow_star) {
    Node *first = parse_star_item(p, allow_star);
    if (!is_op(p, ",")) return first;
    Node *tup = nd("Tuple", first->line, first->col);
    add_node(tup, "elts", first);
    while (is_op(p, ",")) {
        advance(p);
        if (is_op(p, "=") || is_op(p, ":") || is_op(p, ")") || is_op(p, "]") ||
            is_op(p, "}") || cur(p)->kind == T_NEWLINE || cur(p)->kind == T_EOF ||
            is_op(p, ";")) break;
        add_node(tup, "elts", parse_star_item(p, allow_star));
    }
    return tup;
}

/* assignment targets: bitwise-or level (no comparisons, so 'in' stays a keyword) */
static Node *parse_star_item_target(Parser *p) {
    if (is_op(p, "*")) {
        Token *t = cur(p);
        advance(p);
        Node *s = nd("Starred", t->line, t->col);
        set_node(s, "value", parse_star_item_target(p));
        return s;
    }
    return parse_bitor(p);
}

static Node *parse_star_targets(Parser *p, int allow_comma) {
    Node *first = parse_star_item_target(p);
    if (!allow_comma || !is_op(p, ",")) return first;
    Node *tup = nd("Tuple", first->line, first->col);
    add_node(tup, "elts", first);
    while (is_op(p, ",")) {
        advance(p);
        if (is_kw(p, "in") || is_op(p, "=") || is_op(p, ":") || cur(p)->kind == T_NEWLINE ||
            cur(p)->kind == T_EOF || is_op(p, ")"))
            break;
        add_node(tup, "elts", parse_star_item_target(p));
    }
    return tup;
}

static Node *parse_yield(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "yield");
    if (is_kw(p, "from")) {
        advance(p);
        Node *n = nd("YieldFrom", t->line, t->col);
        set_node(n, "value", parse_expr(p));
        return n;
    }
    Node *n = nd("Yield", t->line, t->col);
    if (cur(p)->kind == T_NEWLINE || is_op(p, ")") || is_op(p, "]") || is_op(p, "}") ||
        is_op(p, ";") || is_op(p, ",") || cur(p)->kind == T_EOF) {
        set_node(n, "value", nullptr);
    } else {
        set_node(n, "value", parse_exprlist(p, 1));
    }
    return n;
}

static Node *parse_atom(Parser *p) {
    Token *t = cur(p);
    if (t->kind == T_NAME) {
        advance(p);
        Node *n = nd("Name", t->line, t->col);
        set_str(n, "id", t->text);
        return n;
    }
    if (t->kind == T_NUMBER) {
        advance(p);
        Node *n = nd("Constant", t->line, t->col);
        set_cstr(n, "kind", "number");
        set_str(n, "value", t->text);
        return n;
    }
    if (t->kind == T_STRING) {
        int nstr = 0;
        const char *prefix = t->text.p;
        size_t plen = 0;
        while (plen < (size_t)t->text.len && prefix[plen] != '\'' && prefix[plen] != '"') plen++;
        int is_f = 0;
        for (size_t k = 0; k < plen; k++)
            if (prefix[k] == 'f' || prefix[k] == 'F' || prefix[k] == 't' || prefix[k] == 'T') is_f = 1;
        Token *last = t;
        advance(p);
        nstr = 1;
        while (cur(p)->kind == T_STRING) { advance(p); nstr++; }
        Node *n = nd("Constant", t->line, t->col);
        set_cstr(n, "kind", is_f ? "fstring" : "str");
        set_str(n, "value", t->text);
        if (nstr > 1) set_bool(n, "implicit_concat", 1);
        (void)last;
        return n;
    }
    if (t->kind == T_KEYWORD) {
        if (slice_eq(t->text, "True") || slice_eq(t->text, "False")) {
            advance(p);
            Node *n = nd("Constant", t->line, t->col);
            set_cstr(n, "kind", "bool");
            set_str(n, "value", t->text);
            return n;
        }
        if (slice_eq(t->text, "None")) {
            advance(p);
            Node *n = nd("Constant", t->line, t->col);
            set_cstr(n, "kind", "none");
            set_str(n, "value", t->text);
            return n;
        }
        if (slice_eq(t->text, "yield")) return parse_yield(p);
        if (slice_eq(t->text, "lambda")) return parse_lambda(p);
        if (slice_eq(t->text, "await")) {
            advance(p);
            Node *n = nd("Await", t->line, t->col);
            set_node(n, "value", parse_await_primary(p));
            return n;
        }
        parse_die(p, "unexpected keyword");
    }
    if (is_op(p, "...")) {
        advance(p);
        Node *n = nd("Constant", t->line, t->col);
        set_cstr(n, "kind", "ellipsis");
        set_cstr(n, "value", "...");
        return n;
    }
    if (is_op(p, "(")) {
        advance(p);
        if (is_op(p, ")")) {
            advance(p);
            Node *n = nd("Tuple", t->line, t->col);
            fget(n, "elts", 2);
            return n;
        }
        if (is_kw(p, "yield")) {
            Node *y = parse_yield(p);
            expect_op(p, ")");
            return y;
        }
        Node *first = parse_star_item(p, 1);
        if (is_kw(p, "for") || (is_kw(p, "async") && peek_kw(p, 1, "for"))) {
            Node *g = nd("GeneratorExp", first->line, first->col);
            set_node(g, "elt", first);
            parse_comprehensions(p, g);
            expect_op(p, ")");
            return g;
        }
        if (is_op(p, ",")) {
            Node *tup = nd("Tuple", first->line, first->col);
            add_node(tup, "elts", first);
            while (is_op(p, ",")) {
                advance(p);
                if (is_op(p, ")")) break;
                add_node(tup, "elts", parse_star_item(p, 1));
            }
            expect_op(p, ")");
            return tup;
        }
        expect_op(p, ")");
        return first;
    }
    if (is_op(p, "[")) {
        advance(p);
        if (is_op(p, "]")) {
            advance(p);
            Node *ln = nd("List", t->line, t->col);
            fget(ln, "elts", 2);
            return ln;
        }
        Node *first = parse_star_item(p, 1);
        if (is_kw(p, "for") || (is_kw(p, "async") && peek_kw(p, 1, "for"))) {
            Node *c = nd("ListComp", t->line, t->col);
            set_node(c, "elt", first);
            parse_comprehensions(p, c);
            expect_op(p, "]");
            return c;
        }
        Node *lst = nd("List", t->line, t->col);
        add_node(lst, "elts", first);
        while (is_op(p, ",")) {
            advance(p);
            if (is_op(p, "]")) break;
            add_node(lst, "elts", parse_star_item(p, 1));
        }
        expect_op(p, "]");
        return lst;
    }
    if (is_op(p, "{")) {
        advance(p);
        if (is_op(p, "}")) {
            advance(p);
            Node *dn = nd("Dict", t->line, t->col);
            fget(dn, "keys", 2);
            fget(dn, "values", 2);
            return dn;
        }
        if (is_op(p, "**")) {
            Node *d = nd("Dict", t->line, t->col);
            while (1) {
                if (is_op(p, "**")) {
                    advance(p);
                    Node *u = nd("Unpack", cur(p)->line, cur(p)->col);
                    add_node(d, "keys", u);
                    add_node(d, "values", parse_expr(p));
                } else {
                    Node *k = parse_expr(p);
                    expect_op(p, ":");
                    Node *v = parse_expr(p);
                    add_node(d, "keys", k);
                    add_node(d, "values", v);
                }
                if (is_op(p, ",")) { advance(p); if (is_op(p, "}")) break; continue; }
                break;
            }
            expect_op(p, "}");
            return d;
        }
        Node *first = parse_star_item(p, 1);
        if (is_op(p, ":")) {
            advance(p);
            Node *v = parse_expr(p);
            if (is_kw(p, "for") || (is_kw(p, "async") && peek_kw(p, 1, "for"))) {
                Node *c = nd("DictComp", t->line, t->col);
                set_node(c, "key", first);
                set_node(c, "value", v);
                parse_comprehensions(p, c);
                expect_op(p, "}");
                return c;
            }
            Node *d = nd("Dict", t->line, t->col);
            add_node(d, "keys", first);
            add_node(d, "values", v);
            while (is_op(p, ",")) {
                advance(p);
                if (is_op(p, "}")) break;
                if (is_op(p, "**")) {
                    advance(p);
                    Node *u = nd("Unpack", cur(p)->line, cur(p)->col);
                    add_node(d, "keys", u);
                    add_node(d, "values", parse_expr(p));
                    continue;
                }
                Node *k = parse_expr(p);
                expect_op(p, ":");
                add_node(d, "keys", k);
                add_node(d, "values", parse_expr(p));
            }
            expect_op(p, "}");
            return d;
        }
        if (is_kw(p, "for") || (is_kw(p, "async") && peek_kw(p, 1, "for"))) {
            Node *c = nd("SetComp", t->line, t->col);
            set_node(c, "elt", first);
            parse_comprehensions(p, c);
            expect_op(p, "}");
            return c;
        }
        Node *s = nd("Set", t->line, t->col);
        add_node(s, "elts", first);
        while (is_op(p, ",")) {
            advance(p);
            if (is_op(p, "}")) break;
            add_node(s, "elts", parse_star_item(p, 1));
        }
        expect_op(p, "}");
        return s;
    }
    parse_die(p, "expected an expression");
    return nullptr;
}

static Node *parse_param(Parser *p) {
    Node *a = nd("Arg", cur(p)->line, cur(p)->col);
    if (is_op(p, "/") || is_op(p, "*")) return nullptr; /* handled by caller */
    Token *name = expect_name(p);
    set_str(a, "name", name->text);
    if (is_op(p, ":")) {
        advance(p);
        set_node(a, "annotation", parse_expr(p));
    }
    return a;
}

static void parse_params(Parser *p, Node *args) {
    expect_op(p, "(");
    while (!is_op(p, ")")) {
        if (is_op(p, "/")) { advance(p); if (is_op(p, ",")) advance(p); continue; }
        if (is_op(p, "*")) {
            advance(p);
            if (cur(p)->kind == T_NAME) {
                Node *a = parse_param(p);
                set_node(args, "vararg", a);
            } else {
                add_node(args, "kwonlyargs", nullptr);
            }
            if (is_op(p, ",")) advance(p);
            continue;
        }
        if (is_op(p, "**")) {
            advance(p);
            set_node(args, "kwarg", parse_param(p));
            if (is_op(p, ",")) advance(p);
            continue;
        }
        int kwonly = 0;
        {
            Node *va = nullptr;
            (void)va;
            for (int i = 0; i < args->nf; i++)
                if (strcmp(args->f[i].key, "vararg") == 0 && args->f[i].node) kwonly = 1;
        }
        Node *a = parse_param(p);
        if (is_op(p, "=")) {
            advance(p);
            Node *dflt = parse_expr(p);
            add_node(args, kwonly ? "kw_defaults" : "defaults", dflt);
        }
        add_node(args, kwonly ? "kwonlyargs" : "args", a);
        if (is_op(p, ",")) { advance(p); continue; }
        break;
    }
    expect_op(p, ")");
}

static Node *parse_lambda(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "lambda");
    Node *args = nd("Arguments", t->line, t->col);
    while (!is_op(p, ":")) {
        if (is_op(p, "*")) {
            advance(p);
            if (cur(p)->kind == T_NAME) {
                Node *a = nd("Arg", cur(p)->line, cur(p)->col);
                set_str(a, "name", expect_name(p)->text);
                set_node(args, "vararg", a);
            }
            if (is_op(p, ",")) advance(p);
            continue;
        }
        if (is_op(p, "**")) {
            advance(p);
            Node *a = nd("Arg", cur(p)->line, cur(p)->col);
            set_str(a, "name", expect_name(p)->text);
            set_node(args, "kwarg", a);
            if (is_op(p, ",")) advance(p);
            continue;
        }
        Node *a = nd("Arg", cur(p)->line, cur(p)->col);
        set_str(a, "name", expect_name(p)->text);
        if (is_op(p, "=")) { advance(p); add_node(args, "defaults", parse_expr(p)); }
        add_node(args, "args", a);
        if (is_op(p, ",")) { advance(p); continue; }
        break;
    }
    expect_op(p, ":");
    Node *n = nd("Lambda", t->line, t->col);
    set_node(n, "args", args);
    set_node(n, "body", parse_expr(p));
    return n;
}

/* -------- statements -------- */

static void parse_stmt(Parser *p, Node *owner, const char *field);
static void parse_simple_line(Parser *p, Node *owner, const char *field);

static void parse_suite(Parser *p, Node *owner, const char *field) {
    if (cur(p)->kind == T_NEWLINE) {
        advance(p);
        if (cur(p)->kind != T_INDENT) parse_die(p, "expected an indented block");
        advance(p);
        while (cur(p)->kind != T_DEDENT && cur(p)->kind != T_EOF) {
            if (cur(p)->kind == T_NEWLINE) { advance(p); continue; }
            parse_stmt(p, owner, field);
        }
        if (cur(p)->kind == T_DEDENT) advance(p);
    } else {
        parse_simple_line(p, owner, field);
    }
}

static Node *parse_if(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "if");
    Node *n = nd("If", t->line, t->col);
    set_node(n, "test", parse_namedexpr(p));
    expect_op(p, ":");
    parse_suite(p, n, "body");
    if (is_kw(p, "elif")) {
        Node *sub = parse_if_from_elif(p);
        add_node(n, "orelse", sub);
    } else if (is_kw(p, "else")) {
        advance(p);
        expect_op(p, ":");
        parse_suite(p, n, "orelse");
    }
    return n;
}

static Node *parse_if_from_elif(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "elif");
    Node *n = nd("If", t->line, t->col);
    set_node(n, "test", parse_namedexpr(p));
    expect_op(p, ":");
    parse_suite(p, n, "body");
    if (is_kw(p, "elif")) add_node(n, "orelse", parse_if_from_elif(p));
    else if (is_kw(p, "else")) { advance(p); expect_op(p, ":"); parse_suite(p, n, "orelse"); }
    return n;
}

static Node *parse_funcdef(Parser *p, int is_async) {
    Token *t = cur(p);
    expect_kw(p, "def");
    Token *name = expect_name(p);
    Node *n = nd("FunctionDef", t->line, t->col);
    set_str(n, "name", name->text);
    if (is_async) set_bool(n, "is_async", 1);
    Node *args = nd("Arguments", cur(p)->line, cur(p)->col);
    parse_params(p, args);
    set_node(n, "args", args);
    if (is_op(p, "->")) {
        advance(p);
        set_node(n, "returns", parse_expr(p));
    }
    expect_op(p, ":");
    parse_suite(p, n, "body");
    return n;
}

static Node *parse_classdef(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "class");
    Token *name = expect_name(p);
    Node *n = nd("ClassDef", t->line, t->col);
    set_str(n, "name", name->text);
    if (is_op(p, "(")) {
        advance(p);
        while (!is_op(p, ")")) {
            if (at_keyword_arg(p)) {
                Token *kw = cur(p);
                advance(p); advance(p);
                Node *k = nd("keyword", kw->line, kw->col);
                set_str(k, "arg", kw->text);
                set_node(k, "value", parse_expr(p));
                add_node(n, "keywords", k);
            } else {
                add_node(n, "bases", parse_expr(p));
            }
            if (is_op(p, ",")) { advance(p); continue; }
            break;
        }
        expect_op(p, ")");
    }
    expect_op(p, ":");
    parse_suite(p, n, "body");
    return n;
}

static Node *parse_for(Parser *p, int is_async) {
    Token *t = cur(p);
    expect_kw(p, "for");
    Node *n = nd("For", t->line, t->col);
    if (is_async) set_bool(n, "is_async", 1);
    set_node(n, "target", parse_star_targets(p, 1));
    expect_kw(p, "in");
    set_node(n, "iter", parse_exprlist(p, 0));
    expect_op(p, ":");
    parse_suite(p, n, "body");
    if (is_kw(p, "else")) { advance(p); expect_op(p, ":"); parse_suite(p, n, "orelse"); }
    return n;
}

static Node *parse_while(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "while");
    Node *n = nd("While", t->line, t->col);
    set_node(n, "test", parse_namedexpr(p));
    expect_op(p, ":");
    parse_suite(p, n, "body");
    if (is_kw(p, "else")) { advance(p); expect_op(p, ":"); parse_suite(p, n, "orelse"); }
    return n;
}

static Node *parse_with(Parser *p, int is_async) {
    Token *t = cur(p);
    expect_kw(p, "with");
    Node *n = nd("With", t->line, t->col);
    if (is_async) set_bool(n, "is_async", 1);
    while (1) {
        Node *item = nd("WithItem", cur(p)->line, cur(p)->col);
        set_node(item, "context_expr", parse_expr(p));
        if (is_kw(p, "as")) { advance(p); set_node(item, "optional_vars", parse_star_targets(p, 0)); }
        add_node(n, "items", item);
        if (is_op(p, ",")) { advance(p); continue; }
        break;
    }
    expect_op(p, ":");
    parse_suite(p, n, "body");
    return n;
}

static Node *parse_try(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "try");
    Node *n = nd("Try", t->line, t->col);
    expect_op(p, ":");
    parse_suite(p, n, "body");
    while (is_kw(p, "except")) {
        Token *et = cur(p);
        advance(p);
        Node *h = nd("ExceptHandler", et->line, et->col);
        if (!is_op(p, ":")) {
            set_node(h, "exc_type", parse_expr(p));
            if (is_kw(p, "as")) { advance(p); set_str(h, "name", expect_name(p)->text); }
        }
        expect_op(p, ":");
        parse_suite(p, h, "body");
        add_node(n, "handlers", h);
    }
    if (is_kw(p, "else")) { advance(p); expect_op(p, ":"); parse_suite(p, n, "orelse"); }
    if (is_kw(p, "finally")) { advance(p); expect_op(p, ":"); parse_suite(p, n, "finalbody"); }
    return n;
}

static void parse_dotted_name(Parser *p, string<arena> *b) {
    Token *t = expect_name(p);
    buf_putn(b, t->text.p, (size_t)t->text.len);
    while (is_op(p, ".")) {
        advance(p);
        buf_putc(b, '.');
        Token *x = expect_name(p);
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

static Node *parse_import(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "import");
    Node *n = nd("Import", t->line, t->col);
    while (1) {
        Node *alias = nd("Alias", cur(p)->line, cur(p)->col);
        string<arena> b = "";
        parse_dotted_name(p, &b);
        set_str(alias, "name", arena_view(&b));
        b.drop();
        if (is_kw(p, "as")) { advance(p); set_str(alias, "asname", expect_name(p)->text); }
        add_node(n, "names", alias);
        if (is_op(p, ",")) { advance(p); continue; }
        break;
    }
    return n;
}

static Node *parse_import_from(Parser *p) {
    Token *t = cur(p);
    expect_kw(p, "from");
    Node *n = nd("ImportFrom", t->line, t->col);
    int level = 0;
    while (is_op(p, ".") || is_op(p, "...")) {
        level += (int)cur(p)->text.len;
        advance(p);
    }
    string<arena> b = "";
    if (cur(p)->kind == T_NAME) parse_dotted_name(p, &b);
    set_str(n, "module", arena_view(&b));
    b.drop();
    if (level > 0) {
        char *lv = (char *)arena_alloc(32);
        int k = 0;
        while (level > 0 && k < 30) { lv[k++] = (char)('0' + level % 10); level /= 10; }
        for (int a = 0, z = k - 1; a < z; a++, z--) { char tmp = lv[a]; lv[a] = lv[z]; lv[z] = tmp; }
        set_str(n, "level", slice(lv, k));
    }
    expect_kw(p, "import");
    int paren = 0;
    if (is_op(p, "(")) { paren = 1; advance(p); }
    while (1) {
        if (paren && is_op(p, ")")) break;
        if (is_op(p, "*")) {
            advance(p);
            Node *alias = nd("Alias", cur(p)->line, cur(p)->col);
            set_cstr(alias, "name", "*");
            add_node(n, "names", alias);
        } else {
            Node *alias = nd("Alias", cur(p)->line, cur(p)->col);
            set_str(alias, "name", expect_name(p)->text);
            if (is_kw(p, "as")) { advance(p); set_str(alias, "asname", expect_name(p)->text); }
            add_node(n, "names", alias);
        }
        if (is_op(p, ",")) { advance(p); continue; }
        break;
    }
    if (paren) expect_op(p, ")");
    return n;
}

static Node *parse_small(Parser *p) {
    Token *t = cur(p);
    if (t->kind == T_KEYWORD) {
        if (slice_eq(t->text, "pass")) { advance(p); return nd("Pass", t->line, t->col); }
        if (slice_eq(t->text, "break")) { advance(p); return nd("Break", t->line, t->col); }
        if (slice_eq(t->text, "continue")) { advance(p); return nd("Continue", t->line, t->col); }
        if (slice_eq(t->text, "return")) {
            advance(p);
            Node *n = nd("Return", t->line, t->col);
            if (!(cur(p)->kind == T_NEWLINE || cur(p)->kind == T_EOF || is_op(p, ";")))
                set_node(n, "value", parse_exprlist(p, 1));
            return n;
        }
        if (slice_eq(t->text, "raise")) {
            advance(p);
            Node *n = nd("Raise", t->line, t->col);
            if (!(cur(p)->kind == T_NEWLINE || cur(p)->kind == T_EOF || is_op(p, ";"))) {
                set_node(n, "exc", parse_expr(p));
                if (is_kw(p, "from")) { advance(p); set_node(n, "cause", parse_expr(p)); }
            }
            return n;
        }
        if (slice_eq(t->text, "del")) {
            advance(p);
            Node *n = nd("Delete", t->line, t->col);
            Node *first = parse_star_item(p, 1);
            add_node(n, "targets", first);
            while (is_op(p, ",")) {
                advance(p);
                if (cur(p)->kind == T_NEWLINE || cur(p)->kind == T_EOF) break;
                add_node(n, "targets", parse_star_item(p, 1));
            }
            return n;
        }
        if (slice_eq(t->text, "assert")) {
            advance(p);
            Node *n = nd("Assert", t->line, t->col);
            set_node(n, "test", parse_expr(p));
            if (is_op(p, ",")) { advance(p); set_node(n, "msg", parse_expr(p)); }
            return n;
        }
        if (slice_eq(t->text, "global") || slice_eq(t->text, "nonlocal")) {
            int is_global = slice_eq(t->text, "global");
            advance(p);
            Node *n = nd(is_global ? "Global" : "Nonlocal", t->line, t->col);
            while (1) {
                set_str(n, "names", expect_name(p)->text);
                if (is_op(p, ",")) { advance(p); continue; }
                break;
            }
            return n;
        }
        if (slice_eq(t->text, "import")) return parse_import(p);
        if (slice_eq(t->text, "from")) return parse_import_from(p);
    }
    if (is_kw(p, "yield")) {
        Node *n = nd("Expr", t->line, t->col);
        set_node(n, "value", parse_yield(p));
        return n;
    }

    Node *first = parse_exprlist(p, 1);
    if (is_op(p, ":")) {
        advance(p);
        Node *n = nd("AnnAssign", t->line, t->col);
        if (!is_assignable(first)) parse_die(p, "illegal target for annotation");
        set_node(n, "target", first);
        set_node(n, "annotation", parse_expr(p));
        if (is_op(p, "=")) { advance(p); set_node(n, "value", parse_exprlist(p, 1)); }
        return n;
    }
    if (is_augassign(p)) {
        Token *op = cur(p);
        advance(p);
        Node *n = nd("AugAssign", t->line, t->col);
        if (!is_assignable(first)) parse_die(p, "illegal expression for augmented assignment");
        set_node(n, "target", first);
        set_str(n, "op", op->text);
        set_node(n, "value", is_kw(p, "yield") ? parse_yield(p) : parse_exprlist(p, 1));
        return n;
    }
    if (is_op(p, "=")) {
        Node *n = nd("Assign", t->line, t->col);
        Node *target = first;
        while (is_op(p, "=")) {
            if (!is_assignable(target)) parse_die(p, "cannot assign to this expression");
            add_node(n, "targets", target);
            advance(p);
            Node *rhs = is_kw(p, "yield") ? parse_yield(p) : parse_exprlist(p, 1);
            if (is_op(p, "=")) { target = rhs; continue; }
            set_node(n, "value", rhs);
            break;
        }
        return n;
    }
    Node *n = nd("Expr", t->line, t->col);
    set_node(n, "value", first);
    return n;
}

static void parse_decorated(Parser *p, Node *owner, const char *field) {
    Node *decos = (Node *)arena_alloc(sizeof(Node));
    memset(decos, 0, sizeof(Node));
    decos->type = "__deco__";
    decos->nf = 1;
    decos->f[0].key = "items";
    decos->f[0].kind = 2;
    while (is_op(p, "@")) {
        advance(p);
        Node *d = parse_expr(p);
        if (cur(p)->kind == T_NEWLINE) advance(p);
        add_node(decos, "items", d);
    }
    Node *def = nullptr;
    if (is_kw(p, "def")) def = parse_funcdef(p, 0);
    else if (is_kw(p, "class")) def = parse_classdef(p);
    else if (is_kw(p, "async")) { advance(p); def = parse_funcdef(p, 1); }
    else parse_die(p, "expected a function or class after decorator");
    for (int k = 0; k < decos->f[0].n; k++) add_node(def, "decorators", decos->f[0].items[k]);
    add_node(owner, field, def);
}

static Node *parse_pattern_as(Parser *p) {
    Node *first = parse_or(p);
    if (is_kw(p, "as")) {
        advance(p);
        Node *a = nd("MatchAs", first->line, first->col);
        set_node(a, "pattern", first);
        set_str(a, "name", expect_name(p)->text);
        return a;
    }
    return first;
}

static Node *parse_pattern(Parser *p) {
    Node *first = parse_pattern_as(p);
    if (!is_op(p, ",")) return first;
    Node *seq = nd("MatchSequence", first->line, first->col);
    add_node(seq, "patterns", first);
    while (is_op(p, ",")) {
        advance(p);
        if (is_op(p, ":") || is_kw(p, "if")) break;
        add_node(seq, "patterns", parse_pattern_as(p));
    }
    return seq;
}

static Node *parse_match(Parser *p) {
    Token *t = cur(p);
    advance(p); /* 'match' */
    Node *n = nd("Match", t->line, t->col);
    set_node(n, "subject", parse_exprlist(p, 0));
    expect_op(p, ":");
    if (cur(p)->kind == T_NEWLINE) advance(p);
    if (cur(p)->kind != T_INDENT) parse_die(p, "expected an indented block");
    advance(p);
    while (cur(p)->kind != T_DEDENT && cur(p)->kind != T_EOF) {
        if (cur(p)->kind == T_NEWLINE) { advance(p); continue; }
        if (!(cur(p)->kind == T_NAME && slice_eq(cur(p)->text, "case"))) parse_die(p, "expected 'case'");
        Token *ct = cur(p);
        advance(p);
        Node *c = nd("match_case", ct->line, ct->col);
        set_node(c, "pattern", parse_pattern(p));
        if (is_kw(p, "if")) { advance(p); set_node(c, "guard", parse_namedexpr(p)); }
        expect_op(p, ":");
        parse_suite(p, c, "body");
        add_node(n, "cases", c);
    }
    if (cur(p)->kind == T_DEDENT) advance(p);
    return n;
}

static int at_match_stmt(Parser *p) {
    Token *t = cur(p);
    if (!(t->kind == T_NAME && slice_eq(t->text, "match"))) return 0;
    Token *nx = peek(p, 1);
    if (nx->kind == T_NAME || nx->kind == T_NUMBER || nx->kind == T_STRING) return 1;
    if (nx->kind == T_KEYWORD && (slice_eq(nx->text, "True") || slice_eq(nx->text, "False") || slice_eq(nx->text, "None"))) return 1;
    if (nx->kind == T_OP && (slice_eq(nx->text, "{") || slice_eq(nx->text, "["))) return 1;
    return 0;
}

static void parse_stmt(Parser *p, Node *owner, const char *field) {
    Token *t = cur(p);
    if (is_op(p, "@")) {
        parse_decorated(p, owner, field);
        return;
    }
    if (at_match_stmt(p)) { add_node(owner, field, parse_match(p)); return; }
    if (t->kind == T_KEYWORD) {
        if (slice_eq(t->text, "if")) { add_node(owner, field, parse_if(p)); return; }
        if (slice_eq(t->text, "while")) { add_node(owner, field, parse_while(p)); return; }
        if (slice_eq(t->text, "for")) { add_node(owner, field, parse_for(p, 0)); return; }
        if (slice_eq(t->text, "try")) { add_node(owner, field, parse_try(p)); return; }
        if (slice_eq(t->text, "with")) { add_node(owner, field, parse_with(p, 0)); return; }
        if (slice_eq(t->text, "def")) { add_node(owner, field, parse_funcdef(p, 0)); return; }
        if (slice_eq(t->text, "class")) { add_node(owner, field, parse_classdef(p)); return; }
        if (slice_eq(t->text, "async")) {
            advance(p);
            if (is_kw(p, "def")) { add_node(owner, field, parse_funcdef(p, 1)); return; }
            if (is_kw(p, "for")) { add_node(owner, field, parse_for(p, 1)); return; }
            if (is_kw(p, "with")) { add_node(owner, field, parse_with(p, 1)); return; }
            parse_die(p, "expected def/for/with after async");
        }
        if (slice_eq(t->text, "elif") || slice_eq(t->text, "else") || slice_eq(t->text, "except") ||
            slice_eq(t->text, "finally"))
            parse_die(p, "unexpected clause");
    }
    parse_simple_line(p, owner, field);
}

static void parse_simple_line(Parser *p, Node *owner, const char *field) {
    for (;;) {
        add_node(owner, field, parse_small(p));
        if (is_op(p, ";")) {
            advance(p);
            if (cur(p)->kind == T_NEWLINE || cur(p)->kind == T_EOF) break;
            continue;
        }
        break;
    }
    if (cur(p)->kind == T_NEWLINE) advance(p);
    else if (cur(p)->kind == T_EOF) { /* ok: last line */ }
    else parse_die(p, "expected a newline");
}

static Node *parse_module(Parser *p) {
    Node *mod = nd("Module", 1, 1);
    fget(mod, "body", 2);
    while (cur(p)->kind != T_EOF) {
        if (cur(p)->kind == T_NEWLINE) { advance(p); continue; }
        if (cur(p)->kind == T_DEDENT || cur(p)->kind == T_INDENT) { advance(p); continue; }
        parse_stmt(p, mod, "body");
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

static void emit_json(Node *n, string<arena> *b) {
    if (!n) { buf_puts(b, "null"); return; }
    buf_puts(b, "{\"type\":\"");
    buf_puts(b, n->type);
    buf_putc(b, '"');
    buf_puts(b, ",\"line\":");
    buf_putint(b, n->line);
    buf_puts(b, ",\"col\":");
    buf_putint(b, n->col);
    for (int i = 0; i < n->nf; i++) {
        Field *f = &n->f[i];
        buf_puts(b, ",\"");
        buf_puts(b, f->key);
        buf_puts(b, "\":");
        if (f->kind == 0) json_str(b, f->str);
        else if (f->kind == 1) emit_json(f->node, b);
        else if (f->kind == 3) buf_puts(b, f->b ? "true" : "false");
        else {
            buf_putc(b, '[');
            for (int k = 0; k < f->n; k++) {
                if (k) buf_putc(b, ',');
                emit_json(f->items[k], b);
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

static void emit_sexp(Node *n, string<arena> *b) {
    if (!n) { buf_puts(b, "nil"); return; }
    buf_putc(b, '(');
    buf_puts(b, n->type);
    for (int i = 0; i < n->nf; i++) {
        Field *f = &n->f[i];
        buf_puts(b, " :");
        buf_puts(b, f->key);
        buf_putc(b, ' ');
        if (f->kind == 0) sexp_str(b, f->str);
        else if (f->kind == 1) emit_sexp(f->node, b);
        else if (f->kind == 3) buf_puts(b, f->b ? "#t" : "#f");
        else {
            buf_putc(b, '(');
            for (int k = 0; k < f->n; k++) {
                if (k) buf_putc(b, ' ');
                emit_sexp(f->items[k], b);
            }
            buf_putc(b, ')');
        }
    }
    buf_putc(b, ')');
}

static void count_nodes(Node *n, int *total, int *depth, int d) {
    if (!n) return;
    (*total)++;
    if (d > *depth) *depth = d;
    for (int i = 0; i < n->nf; i++) {
        Field *f = &n->f[i];
        if (f->kind == 1) count_nodes(f->node, total, depth, d + 1);
        else if (f->kind == 2)
            for (int k = 0; k < f->n; k++) count_nodes(f->items[k], total, depth, d + 1);
    }
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

static char *read_all(AstArena *src, FILE *fp, int *out_len) {
    string<arena> buf = "";
    char chunk[65536];
    size_t got;
    while ((got = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
        for (size_t i = 0; i < got; i++) buf.push(chunk[i]);
    }
    int len = (int)buf.length();
    char *out = (char *)src->alloc((size_t)len + 1);
    memcpy(out, buf.c_str(), (size_t)len);
    out[len] = 0;
    buf.drop();
    *out_len = len;
    return out;
}

static void print_tokens(TokVec *tv) {
    static const char *const names[] = { "EOF", "NAME", "NUMBER", "STRING", "OP", "KEYWORD",
                                         "NEWLINE", "INDENT", "DEDENT" };
    for (int i = 0; i < tv->n; i++) {
        Token *t = &tv->v[i];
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
        "python-parser %s - zero-copy Python 3 parser (C+)\n"
        "\n"
        "usage: python-parser [options] [file.py | -]\n"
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
        else if (strcmp(a, "--version") == 0) { printf("python-parser 0.1.0\n"); return 0; }
        else if (strcmp(a, "-") == 0) path = nullptr;
        else if (a[0] == '-') { fprintf(stderr, "python-parser: unknown option '%s'\n", a); return 2; }
        else path = a;
    }

    AstArena ast = AstArena(AST_ARENA_BYTES);
    AstArena src_mem = AstArena(SRC_ARENA_BYTES);
    if (!ast.is_ready() || !src_mem.is_ready()) { fprintf(stderr, "python-parser: cannot allocate the arena\n"); return 2; }
    g_ast = &ast;

    char *src = nullptr;
    int len = 0;
    if (code) {
        len = (int)strlen(code);
        src = (char *)src_mem.alloc((size_t)len + 1);
        memcpy(src, code, (size_t)len + 1);
        g_file = "<string>";
    } else if (path) {
        FILE *fp = fopen(path, "rb");
        if (!fp) { fprintf(stderr, "python-parser: cannot open '%s'\n", path); return 2; }
        src = read_all(&src_mem, fp, &len);
        fclose(fp);
        g_file = path;
    } else {
        src = read_all(&src_mem, stdin, &len);
        g_file = "<stdin>";
    }

    if (bench > 0) {
        struct timespec t0, t1;
        timespec_get(&t0, TIME_UTC);
        int nodes = 0, toks = 0;
        for (int k = 0; k < bench; k++) {
            arena_reset();
            TokVec btv;
            btv.v = nullptr; btv.n = 0; btv.cap = 0;
            Lex blx;
            blx.src = src; blx.len = len; blx.pos = 0; blx.line = 1; blx.line_start = 0;
            blx.nindent = 0; blx.depth = 0; blx.at_bol = 1;
            lex_run(&blx, &btv);
            Parser bps;
            bps.t = btv.v; bps.n = btv.n; bps.i = 0;
            Node *bmod = parse_module(&bps);
            int depth = 0;
            nodes = 0;
            count_nodes(bmod, &nodes, &depth, 0);
            toks = btv.n;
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

    TokVec tv;
    memset(&tv, 0, sizeof(tv));
    Lex lx;
    memset(&lx, 0, sizeof(lx));
    lx.src = src;
    lx.len = len;
    lx.line = 1;
    lx.line_start = 0;
    lex_run(&lx, &tv);

    if (mode == 2) { print_tokens(&tv); return 0; }

    Parser ps;
    ps.t = tv.v;
    ps.n = tv.n;
    ps.i = 0;
    Node *mod = parse_module(&ps);

    if (mode == 3) {
        int total = 0, depth = 0;
        count_nodes(mod, &total, &depth, 0);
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
    if (mode == 0) { emit_json(mod, &out); buf_putc(&out, '\n'); }
    else { emit_sexp(mod, &out); buf_putc(&out, '\n'); }
    if (out.length() && fwrite(out.c_str(), 1, out.length(), stdout) != out.length()) return 2;
    out.drop();
    return 0;
}
