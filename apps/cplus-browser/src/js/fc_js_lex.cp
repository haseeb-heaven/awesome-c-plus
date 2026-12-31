/* fc_js_lex.cp — JavaScript lexer for cplus-browser (Wave 2, fc_js).
 *
 * Produces a flat token array consumed by fc_js_parse.cp.  Handles numbers
 * (decimal, hex, binary, octal, exponents), single/double quoted strings with
 * escapes, template literals with nested ${} interpolation, identifiers and
 * all ES5/ES6 punctuators.  Comments and whitespace are skipped while
 * remembering whether a line terminator preceded the next token (for ASI).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_js_internal.hp"

static void *fc_lex_mem_alloc(size_t n) { return malloc(n); }
static void *fc_lex_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_lex_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_lex_mem_free(void *p) { free(p); }

typedef struct fcjs_lexer {
    const char *src;
    uint32_t len;
    uint32_t pos;
    int line;
    int nl;
    char *err;
    uint32_t err_cap;
    int failed;
    fc_js_tokens *out;
    /* template interpolation stack: brace depth of each open ${ */
    int tstack[64];
    int ttop;
    int allow_regex;
} fcjs_lexer;

static void lex_error(fcjs_lexer *lx, const char *msg) {
    if (!lx->failed) {
        lx->failed = 1;
        if (lx->err != (char *)0 && lx->err_cap > 0u)
            snprintf(lx->err, (size_t)lx->err_cap, "%s at line %d", msg, lx->line);
    }
}

static void lex_push(fcjs_lexer *lx, int kind, const char * CPLUS_NULLABLE s, uint32_t slen,
                     double num, int tflag, int line, int nl) {
    fc_js_tokens *t = lx->out;
    if (t->count >= t->cap) {
        uint32_t ncap = t->cap == 0u ? 64u : t->cap * 2u;
        fc_js_token *ni = (fc_js_token *)realloc(t->items, (size_t)ncap * sizeof(fc_js_token));
        if (ni == (fc_js_token *)0) {
            lex_error(lx, "out of memory");
            return;
        }
        t->items = ni;
        t->cap = ncap;
    }
    memset(&t->items[t->count], 0, sizeof(fc_js_token));
    t->items[t->count].kind = kind;
    t->items[t->count].num = num;
    t->items[t->count].tflag = tflag;
    t->items[t->count].line = line;
    t->items[t->count].nl_before = nl;
    if (s != (const char *)0) {
        char *copy = (char *)malloc((size_t)slen + 1u);
        if (copy == (char *)0) {
            lex_error(lx, "out of memory");
            return;
        }
        if (slen > 0u)
            memcpy(copy, s, slen);
        copy[slen] = '\0';
        t->items[t->count].str = copy;
        t->items[t->count].len = slen;
    }
    t->count++;
    if (kind == TK_IDENT && s != (const char *)0) {
        int ok = 0;
        if (slen == 6u && memcmp(s, "return", 6) == 0) ok = 1;
        else if (slen == 5u && memcmp(s, "throw", 5) == 0) ok = 1;
        else if (slen == 4u && memcmp(s, "case", 4) == 0) ok = 1;
        else if (slen == 6u && memcmp(s, "delete", 6) == 0) ok = 1;
        else if (slen == 4u && memcmp(s, "void", 4) == 0) ok = 1;
        else if (slen == 6u && memcmp(s, "typeof", 6) == 0) ok = 1;
        else if (slen == 2u && memcmp(s, "in", 2) == 0) ok = 1;
        else if (slen == 2u && memcmp(s, "of", 2) == 0) ok = 1;
        else if (slen == 10u && memcmp(s, "instanceof", 10) == 0) ok = 1;
        else if (slen == 3u && memcmp(s, "new", 3) == 0) ok = 1;
        else if (slen == 2u && memcmp(s, "do", 2) == 0) ok = 1;
        else if (slen == 4u && memcmp(s, "else", 4) == 0) ok = 1;
        else if (slen == 5u && memcmp(s, "await", 5) == 0) ok = 1;
        else if (slen == 5u && memcmp(s, "yield", 5) == 0) ok = 1;
        lx->allow_regex = ok;
    } else if (kind == TK_PUNC && s != (const char *)0) {
        int no = 0;
        if (slen == 1u && (s[0] == ')' || s[0] == ']' || s[0] == '}')) no = 1;
        if (slen == 2u && ((s[0] == '+' && s[1] == '+') || (s[0] == '-' && s[1] == '-'))) no = 1;
        lx->allow_regex = no ? 0 : 1;
    } else {
        lx->allow_regex = 0;
    }
}

static int is_ident_start(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c >= 0x80u;
}

static int is_ident_part(unsigned char c) {
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static int is_digit(unsigned char c) { return c >= '0' && c <= '9'; }

static int hex_val(unsigned char c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a') + 10;
    if (c >= 'A' && c <= 'F') return (int)(c - 'A') + 10;
    return -1;
}

class LexBuf {
    char *data;
    uint32_t len;
    uint32_t cap;

    LexBuf(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    void drop(void) {
        if (this->data != (char *)0)
            fc_lex_mem_free(this->data);
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    void put(char c) {
        if (this->len + 2u > this->cap) {
            uint32_t ncap = this->cap == 0u ? 32u : this->cap * 2u;
            char *nd = (char *)fc_lex_mem_realloc(this->data, (size_t)ncap);
            if (nd == (char *)0)
                return;
            this->data = nd;
            this->cap = ncap;
        }
        this->data[this->len++] = c;
        this->data[this->len] = '\0';
    }

    void put_utf8(uint32_t cp) {
        char tmp[4];
        uint32_t n = fcjs_utf8_encode(cp, tmp);
        uint32_t i;
        for (i = 0; i < n; i++)
            this->put(tmp[i]);
    }
};

static void skip_space(fcjs_lexer *lx) {
    while (lx->pos < lx->len) {
        unsigned char c = (unsigned char)lx->src[lx->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            lx->pos++;
            continue;
        }
        if (c == '\n') {
            lx->nl = 1;
            lx->line++;
            lx->pos++;
            continue;
        }
        if (c == 0xEFu && lx->pos + 2u < lx->len &&
            (unsigned char)lx->src[lx->pos + 1u] == 0xBBu &&
            (unsigned char)lx->src[lx->pos + 2u] == 0xBFu) {
            lx->pos += 3u;
            continue;
        }
        if (c == '/' && lx->pos + 1u < lx->len) {
            char n = lx->src[lx->pos + 1u];
            if (n == '/') {
                lx->pos += 2u;
                while (lx->pos < lx->len && lx->src[lx->pos] != '\n')
                    lx->pos++;
                continue;
            }
            if (n == '*') {
                lx->pos += 2u;
                while (lx->pos + 1u < lx->len &&
                       !(lx->src[lx->pos] == '*' && lx->src[lx->pos + 1u] == '/')) {
                    if (lx->src[lx->pos] == '\n') {
                        lx->nl = 1;
                        lx->line++;
                    }
                    lx->pos++;
                }
                if (lx->pos + 1u < lx->len)
                    lx->pos += 2u;
                else
                    lx->pos = lx->len;
                continue;
            }
        }
        break;
    }
}

static int lex_escape(fcjs_lexer *lx, LexBuf *b, int in_template) {
    /* lx->pos points at the backslash */
    unsigned char c;
    if (lx->pos >= lx->len) {
        lex_error(lx, "unterminated escape");
        return -1;
    }
    c = (unsigned char)lx->src[lx->pos++];
    switch (c) {
    case 'n': b->put( '\n'); return 0;
    case 't': b->put( '\t'); return 0;
    case 'r': b->put( '\r'); return 0;
    case 'b': b->put( '\b'); return 0;
    case 'f': b->put( '\f'); return 0;
    case 'v': b->put( '\v'); return 0;
    case '0': b->put( '\0'); return 0;
    case '\\': b->put( '\\'); return 0;
    case '\'': b->put( '\''); return 0;
    case '"': b->put( '"'); return 0;
    case '`': b->put( '`'); return 0;
    case '$': b->put( '$'); return 0;
    case '\n': lx->line++; return 0;
    case 'x': {
        int h1, h2;
        if (lx->pos + 1u >= lx->len) { lex_error(lx, "bad \\x escape"); return -1; }
        h1 = hex_val((unsigned char)lx->src[lx->pos]);
        h2 = hex_val((unsigned char)lx->src[lx->pos + 1u]);
        if (h1 < 0 || h2 < 0) { lex_error(lx, "bad \\x escape"); return -1; }
        lx->pos += 2u;
        b->put( (char)(unsigned char)((h1 << 4) | h2));
        return 0;
    }
    case 'u': {
        uint32_t cp = 0;
        int i;
        if (lx->pos < lx->len && lx->src[lx->pos] == '{') {
            lx->pos++;
            while (lx->pos < lx->len && lx->src[lx->pos] != '}') {
                int h = hex_val((unsigned char)lx->src[lx->pos++]);
                if (h < 0) { lex_error(lx, "bad \\u escape"); return -1; }
                cp = cp * 16u + (uint32_t)h;
            }
            if (lx->pos < lx->len) lx->pos++;
            b->put_utf8( cp);
            return 0;
        }
        if (lx->pos + 3u >= lx->len) { lex_error(lx, "bad \\u escape"); return -1; }
        for (i = 0; i < 4; i++) {
            int h = hex_val((unsigned char)lx->src[lx->pos + (uint32_t)i]);
            if (h < 0) { lex_error(lx, "bad \\u escape"); return -1; }
            cp = cp * 16u + (uint32_t)h;
        }
        lx->pos += 4u;
        b->put_utf8( cp);
        return 0;
    }
    default:
        if (c == '\r' && in_template) {
            if (lx->pos < lx->len && lx->src[lx->pos] == '\n')
                lx->pos++;
            return 0;
        }
        b->put( (char)c);
        return 0;
    }
}

static void lex_string(fcjs_lexer *lx, int nl, int line) {
    char quote = lx->src[lx->pos++];
    LexBuf b;
    b.data = (char *)malloc(32u);
    b.len = 0u;
    b.cap = 32u;
    if (b.data != (char *)0)
        b.data[0] = '\0';
    while (lx->pos < lx->len) {
        unsigned char c = (unsigned char)lx->src[lx->pos];
        if (c == (unsigned char)quote) {
            lx->pos++;
            break;
        }
        if (c == '\n') {
            lex_error(lx, "unterminated string literal");
            break;
        }
        if (c == '\\') {
            lx->pos++;
            if (lex_escape(lx, &b, 0) != 0)
                break;
            continue;
        }
        lx->pos++;
        if (b.data != (char *)0)
            b.put( (char)c);
    }
    lex_push(lx, TK_STR, b.data != (char *)0 ? b.data : "", b.len, 0.0, 0, line, nl);
    b.drop();
}

static void lex_regex(fcjs_lexer *lx, int nl, int line) {
    LexBuf b;
    int in_class = 0;
    int flags = 0;
    b.data = (char *)malloc(32u);
    b.len = 0u;
    b.cap = 32u;
    if (b.data != (char *)0)
        b.data[0] = '\0';
    lx->pos++; /* skip opening slash */
    while (lx->pos < lx->len) {
        unsigned char c = (unsigned char)lx->src[lx->pos];
        if (c == '\n' || c == '\r') {
            lex_error(lx, "unterminated regular expression");
            break;
        }
        if (c == '\\') {
            lx->pos++;
            if (b.data != (char *)0) b.put( '\\');
            if (lx->pos < lx->len) {
                if (b.data != (char *)0) b.put( lx->src[lx->pos]);
                lx->pos++;
            }
            continue;
        }
        if (c == '[') in_class = 1;
        else if (c == ']') in_class = 0;
        if (c == '/' && !in_class) {
            lx->pos++;
            break;
        }
        lx->pos++;
        if (b.data != (char *)0) b.put( (char)c);
    }
    while (lx->pos < lx->len) {
        unsigned char c = (unsigned char)lx->src[lx->pos];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break;
        if (c == 'g') flags |= 1;
        else if (c == 'i') flags |= 2;
        else if (c == 'm') flags |= 4;
        else if (c == 's') flags |= 8;
        else if (c == 'u') flags |= 16;
        else if (c == 'y') flags |= 32;
        else if (c == 'd') flags |= 64;
        lx->pos++;
    }
    lex_push(lx, TK_REGEX, b.data != (char *)0 ? b.data : "", b.len, 0.0, flags, line, nl);
    b.drop();
}

/* Scan a template chunk starting at lx->pos.  Emits a TK_TSTR token:
 * tflag 0 = complete `...`, 1 = head/middle ending with ${, 2 = tail ending with `. */
static void lex_template_part(fcjs_lexer *lx, int nl, int line, int is_first) {
    LexBuf b;
    b.data = (char *)malloc(32u);
    b.len = 0u;
    b.cap = 32u;
    if (b.data != (char *)0)
        b.data[0] = '\0';
    while (lx->pos < lx->len) {
        unsigned char c = (unsigned char)lx->src[lx->pos];
        if (c == '`') {
            lx->pos++;
            lex_push(lx, TK_TSTR, b.data != (char *)0 ? b.data : "", b.len, 0.0,
                     is_first ? 0 : 2, line, nl);
            b.drop();
            return;
        }
        if (c == '$' && lx->pos + 1u < lx->len && lx->src[lx->pos + 1u] == '{') {
            lx->pos += 2u;
            if (lx->ttop < 64)
                lx->tstack[lx->ttop++] = 0;
            lex_push(lx, TK_TSTR, b.data != (char *)0 ? b.data : "", b.len, 0.0,
                     1, line, nl);
            b.drop();
            return;
        }
        if (c == '\\') {
            lx->pos++;
            if (lex_escape(lx, &b, 1) != 0)
                break;
            continue;
        }
        if (c == '\n') {
            lx->line++;
            lx->pos++;
            if (b.data != (char *)0) b.put( '\n');
            continue;
        }
        lx->pos++;
        if (b.data != (char *)0) b.put( (char)c);
    }
    lex_error(lx, "unterminated template literal");
    lex_push(lx, TK_TSTR, b.data != (char *)0 ? b.data : "", b.len, 0.0, 0, line, nl);
    b.drop();
}

static void lex_number(fcjs_lexer *lx, int nl, int line) {
    uint32_t start = lx->pos;
    double val = 0.0;
    if (lx->src[lx->pos] == '0' && lx->pos + 1u < lx->len &&
        (lx->src[lx->pos + 1u] == 'x' || lx->src[lx->pos + 1u] == 'X')) {
        uint32_t p = lx->pos + 2u;
        double acc = 0.0;
        int any = 0;
        while (p < lx->len && hex_val((unsigned char)lx->src[p]) >= 0) {
            acc = acc * 16.0 + (double)hex_val((unsigned char)lx->src[p]);
            p++;
            any = 1;
        }
        if (!any) lex_error(lx, "bad hex literal");
        lx->pos = p;
        val = acc;
    } else if (lx->src[lx->pos] == '0' && lx->pos + 1u < lx->len &&
               (lx->src[lx->pos + 1u] == 'b' || lx->src[lx->pos + 1u] == 'B')) {
        uint32_t p = lx->pos + 2u;
        double acc = 0.0;
        while (p < lx->len && (lx->src[p] == '0' || lx->src[p] == '1')) {
            acc = acc * 2.0 + (double)(lx->src[p] - '0');
            p++;
        }
        lx->pos = p;
        val = acc;
    } else if (lx->src[lx->pos] == '0' && lx->pos + 1u < lx->len &&
               (lx->src[lx->pos + 1u] == 'o' || lx->src[lx->pos + 1u] == 'O')) {
        uint32_t p = lx->pos + 2u;
        double acc = 0.0;
        while (p < lx->len && lx->src[p] >= '0' && lx->src[p] <= '7') {
            acc = acc * 8.0 + (double)(lx->src[p] - '0');
            p++;
        }
        lx->pos = p;
        val = acc;
    } else {
        while (lx->pos < lx->len && is_digit((unsigned char)lx->src[lx->pos]))
            lx->pos++;
        if (lx->pos < lx->len && lx->src[lx->pos] == '.') {
            lx->pos++;
            while (lx->pos < lx->len && is_digit((unsigned char)lx->src[lx->pos]))
                lx->pos++;
        }
        if (lx->pos < lx->len && (lx->src[lx->pos] == 'e' || lx->src[lx->pos] == 'E')) {
            uint32_t save = lx->pos;
            uint32_t p = lx->pos + 1u;
            if (p < lx->len && (lx->src[p] == '+' || lx->src[p] == '-'))
                p++;
            if (p < lx->len && is_digit((unsigned char)lx->src[p])) {
                while (p < lx->len && is_digit((unsigned char)lx->src[p]))
                    p++;
                lx->pos = p;
            } else {
                lx->pos = save;
            }
        }
        {
            char tmp[64];
            uint32_t n = lx->pos - start;
            if (n >= sizeof(tmp)) n = sizeof(tmp) - 1u;
            memcpy(tmp, lx->src + start, n);
            tmp[n] = '\0';
            val = strtod(tmp, (char **)0);
        }
    }
    if (lx->pos < lx->len && lx->src[lx->pos] == 'n')
        lx->pos++; /* bigint suffix — carried as an integer number */
    lex_push(lx, TK_NUM, (const char *)0, 0u, val, 0, line, nl);
}

static void lex_ident(fcjs_lexer *lx, int nl, int line) {
    uint32_t start = lx->pos;
    while (lx->pos < lx->len && is_ident_part((unsigned char)lx->src[lx->pos]))
        lx->pos++;
    lex_push(lx, TK_IDENT, lx->src + start, lx->pos - start, 0.0, 0, line, nl);
}

static void lex_punct(fcjs_lexer *lx, int nl, int line) {
    static const char *three[] = { "===", "!==", ">>>", "<<=", ">>=", "**=", "...", (const char *)0 };
    static const char *two[] = { "=>", "==", "!=", "<=", ">=", "&&", "||", "??", "?.",
                                 "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=",
                                 "^=", "<<", ">>", "**", (const char *)0 };
    uint32_t rem = lx->len - lx->pos;
    int i;
    for (i = 0; three[i] != (const char *)0; i++) {
        if (rem >= 3u && memcmp(lx->src + lx->pos, three[i], 3u) == 0) {
            lex_push(lx, TK_PUNC, three[i], 3u, 0.0, 0, line, nl);
            lx->pos += 3u;
            return;
        }
    }
    for (i = 0; two[i] != (const char *)0; i++) {
        if (rem >= 2u && memcmp(lx->src + lx->pos, two[i], 2u) == 0) {
            lex_push(lx, TK_PUNC, two[i], 2u, 0.0, 0, line, nl);
            lx->pos += 2u;
            return;
        }
    }
    {
        char c = lx->src[lx->pos];
        char s[2];
        s[0] = c;
        s[1] = '\0';
        lx->pos++;
        lex_push(lx, TK_PUNC, s, 1u, 0.0, 0, line, nl);
    }
}

int fcjs_lex(const char *src, uint32_t len, fc_js_tokens *out, char *err, uint32_t err_cap) {
    fcjs_lexer lx;
    memset(&lx, 0, sizeof(lx));
    lx.src = src;
    lx.len = len;
    lx.line = 1;
    lx.err = err;
    lx.err_cap = err_cap;
    lx.out = out;
    lx.allow_regex = 1;
    memset(out, 0, sizeof(*out));
    if (err != (char *)0 && err_cap > 0u)
        err[0] = '\0';

    while (!lx.failed) {
        int nl;
        int line;
        unsigned char c;
        skip_space(&lx);
        if (lx.pos >= lx.len)
            break;
        nl = lx.nl;
        lx.nl = 0;
        line = lx.line;
        c = (unsigned char)lx.src[lx.pos];
        if (is_ident_start(c)) {
            lex_ident(&lx, nl, line);
            continue;
        }
        if (is_digit(c) || (c == '.' && lx.pos + 1u < lx.len && is_digit((unsigned char)lx.src[lx.pos + 1u]))) {
            lex_number(&lx, nl, line);
            continue;
        }
        if (c == '"' || c == '\'') {
            lex_string(&lx, nl, line);
            continue;
        }
        if (c == '`') {
            lx.pos++;
            lex_template_part(&lx, nl, line, 1);
            continue;
        }
        if (c == '{') {
            if (lx.ttop > 0)
                lx.tstack[lx.ttop - 1]++;
            lex_punct(&lx, nl, line);
            continue;
        }
        if (c == '}') {
            if (lx.ttop > 0 && lx.tstack[lx.ttop - 1] == 0) {
                lx.ttop--;
                lx.pos++;
                lex_template_part(&lx, nl, line, 0);
                continue;
            }
            if (lx.ttop > 0)
                lx.tstack[lx.ttop - 1]--;
            lex_punct(&lx, nl, line);
            continue;
        }
        if (c == '/' && lx.allow_regex && lx.pos + 1u < lx.len &&
            lx.src[lx.pos + 1u] != '/' && lx.src[lx.pos + 1u] != '*') {
            lex_regex(&lx, nl, line);
            continue;
        }
        if (strchr("()[];,.:?~+-*/%<>=!&|^", (int)c) != (char *)0) {
            lex_punct(&lx, nl, line);
            continue;
        }
        lex_error(&lx, "unexpected character");
        break;
    }
    if (!lx.failed)
        lex_push(&lx, TK_EOF, (const char *)0, 0u, 0.0, 0, lx.line, 1);
    return lx.failed ? -1 : 0;
}

void fcjs_tokens_drop(fc_js_tokens *t) {
    uint32_t i;
    if (t == (fc_js_tokens *)0)
        return;
    for (i = 0; i < t->count; i++) {
        if (t->items[i].str != (char *)0)
            free(t->items[i].str);
    }
    free(t->items);
    t->items = (fc_js_token *)0;
    t->count = 0u;
    t->cap = 0u;
}
