/* cb_css_token.cp — CSS tokenizer and low-level text/number helpers.
 *
 * The tokenizer follows the CSS Syntax Level 3 token model closely enough for
 * the selector engine, declaration parser and media query evaluator:
 * ident/function/hash/at-keyword/string/number/percentage/dimension tokens,
 * comments and strings, escapes in identifiers. Tokens are stored with byte
 * offsets into the source text (no allocation per token).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_css_internal.hp"

int cb_css__is_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int is_ident_start(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

static int is_ident_char(unsigned char c) {
    return is_ident_start(c) || (c >= '0' && c <= '9') || c == '-';
}

static int is_digit(unsigned char c) { return c >= '0' && c <= '9'; }

static int tok_push(CbCssTokVec *v, CbCssToken *t) {
    if (v->count == v->capacity) {
        uint32_t cap = v->capacity ? v->capacity * 2 : 64;
        CbCssToken *grown = (CbCssToken *)realloc(v->items, (size_t)cap * sizeof(CbCssToken));
        if (!grown) return -1;
        v->items = grown;
        v->capacity = cap;
    }
    v->items[v->count++] = *t;
    return 0;
}

void cb_css__tokvec_drop(CbCssTokVec *v) {
    if (!v) return;
    free(v->items);
    v->items = NULL;
    v->count = 0;
    v->capacity = 0;
}

/* Scans a number at s[off..len). Returns bytes consumed (0 when no number). */
static size_t scan_number_at(const char *s, size_t off, size_t len, float *out, int *is_integer) {
    size_t i = off;
    size_t start;
    int digits = 0;
    int integer = 1;
    double value = 0.0;
    int negative = 0;
    int exp10 = 0;
    int exp_neg = 0;

    if (i < len && (s[i] == '+' || s[i] == '-')) {
        negative = s[i] == '-';
        i++;
    }
    start = i;
    while (i < len && is_digit((unsigned char)s[i])) {
        value = value * 10.0 + (double)(s[i] - '0');
        i++;
        digits++;
    }
    if (i < len && s[i] == '.' && i + 1 < len && is_digit((unsigned char)s[i + 1])) {
        integer = 0;
        i++;
        while (i < len && is_digit((unsigned char)s[i])) {
            value = value * 10.0 + (double)(s[i] - '0');
            i++;
            digits++;
            exp10--;
        }
    }
    if (!digits) return 0;
    if (i < len && (s[i] == 'e' || s[i] == 'E')) {
        size_t j = i + 1;
        if (j < len && (s[j] == '+' || s[j] == '-')) {
            exp_neg = s[j] == '-';
            j++;
        }
        if (j < len && is_digit((unsigned char)s[j])) {
            int e = 0;
            while (j < len && is_digit((unsigned char)s[j])) {
                if (e < 1000) e = e * 10 + (s[j] - '0');
                j++;
            }
            exp10 += exp_neg ? -e : e;
            i = j;
            integer = 0;
        }
    }
    (void)start;
    value = value * pow(10.0, (double)exp10);
    if (negative) value = -value;
    if (out) *out = (float)value;
    if (is_integer) *is_integer = integer;
    return i - off;
}

static int cb_css__scan_number_at(const char *s, size_t off, size_t len, float *out, size_t *used) {
    int integer = 0;
    size_t n = scan_number_at(s, off, len, out, &integer);
    if (used) *used = n;
    return n > 0;
}

int cb_css__scan_number(const char *s, size_t len, float *out, size_t *used) {
    int integer = 0;
    size_t n = scan_number_at(s, 0, len, out, &integer);
    if (used) *used = n;
    return n > 0;
}

static size_t scan_ident_raw(const char *s, size_t off, size_t len) {
    size_t i = off;
    if (i < len && s[i] == '-') {
        if (i + 1 < len && (is_ident_start((unsigned char)s[i + 1]) || s[i + 1] == '-' || s[i + 1] == '\\')) {
            i++;
        } else if (i + 1 < len && is_digit((unsigned char)s[i + 1])) {
            return 0;
        } else {
            return 0;
        }
    }
    if (i >= len) return 0;
    if (!(is_ident_start((unsigned char)s[i]) || s[i] == '\\')) return 0;
    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\\') {
            if (i + 1 >= len || s[i + 1] == '\n' || s[i + 1] == '\r') return 0;
            i += 2;
            continue;
        }
        if (!is_ident_char(c)) break;
        i++;
    }
    return i - off;
}

int cb_css__tokenize(const char *text, size_t len, CbCssTokVec *out) {
    size_t i = 0;
    CbCssToken t;
    if (!out) return -1;
    out->items = NULL;
    out->count = 0;
    out->capacity = 0;
    if (!text) len = 0;
    while (i < len) {
        unsigned char c = (unsigned char)text[i];
        memset(&t, 0, sizeof(t));
        if (cb_css__is_ws(c)) {
            size_t j = i + 1;
            while (j < len && cb_css__is_ws((unsigned char)text[j])) j++;
            t.kind = CB_TOK_WS;
            t.start = (uint32_t)i;
            t.len = (uint32_t)(j - i);
            i = j;
        } else if (c == '/' && i + 1 < len && text[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(text[j] == '*' && text[j + 1] == '/')) j++;
            i = (j + 1 < len) ? j + 2 : len;
            continue;
        } else if (c == '"' || c == '\'') {
            size_t j = i + 1;
            while (j < len) {
                if (text[j] == '\\' && j + 1 < len) {
                    j += 2;
                    continue;
                }
                if (text[j] == (char)c) {
                    j++;
                    break;
                }
                if (text[j] == '\n' || text[j] == '\r') break;
                j++;
            }
            t.kind = CB_TOK_STRING;
            t.start = (uint32_t)i;
            t.len = (uint32_t)(j - i);
            i = j;
        } else if (c == '#' && i + 1 < len &&
                   (is_ident_char((unsigned char)text[i + 1]) || text[i + 1] == '\\')) {
            size_t n = scan_ident_raw(text, i + 1, len);
            if (n > 0) {
                t.kind = CB_TOK_HASH;
                t.start = (uint32_t)(i + 1);
                t.len = (uint32_t)n;
                i += 1 + n;
            } else {
                t.kind = CB_TOK_DELIM;
                t.start = (uint32_t)i;
                t.len = 1;
                t.ch = c;
                i++;
            }
        } else if (c == '@' && i + 1 < len) {
            size_t n = scan_ident_raw(text, i + 1, len);
            if (n > 0) {
                t.kind = CB_TOK_AT_KEYWORD;
                t.start = (uint32_t)(i + 1);
                t.len = (uint32_t)n;
                i += 1 + n;
            } else {
                t.kind = CB_TOK_DELIM;
                t.start = (uint32_t)i;
                t.len = 1;
                t.ch = c;
                i++;
            }
        } else if (is_digit(c) ||
                   (c == '.' && i + 1 < len && is_digit((unsigned char)text[i + 1])) ||
                   ((c == '+' || c == '-') && i + 1 < len &&
                    (is_digit((unsigned char)text[i + 1]) ||
                     (text[i + 1] == '.' && i + 2 < len && is_digit((unsigned char)text[i + 2]))))) {
            float num = 0.0f;
            int integer = 0;
            size_t n = scan_number_at(text, i, len, &num, &integer);
            t.start = (uint32_t)i;
            t.len = (uint32_t)n;
            t.number = num;
            t.is_integer = (unsigned char)integer;
            i += n;
            if (i < len && text[i] == '%') {
                t.kind = CB_TOK_PERCENT;
                i++;
                t.len = (uint32_t)(i - t.start);
            } else if (i < len && (is_ident_start((unsigned char)text[i]) || text[i] == '\\')) {
                size_t un = scan_ident_raw(text, i, len);
                t.kind = CB_TOK_DIMENSION;
                t.unit_start = (uint32_t)i;
                t.unit_len = (uint32_t)un;
                i += un;
                t.len = (uint32_t)(i - t.start);
            } else {
                t.kind = CB_TOK_NUMBER;
            }
        } else if (is_ident_start(c) || c == '\\' || (c == '-' && i + 1 < len &&
                   (is_ident_start((unsigned char)text[i + 1]) || text[i + 1] == '-' ||
                    text[i + 1] == '\\'))) {
            size_t n = scan_ident_raw(text, i, len);
            if (n == 0) {
                t.kind = CB_TOK_DELIM;
                t.start = (uint32_t)i;
                t.len = 1;
                t.ch = c;
                i++;
            } else {
                t.kind = CB_TOK_IDENT;
                t.start = (uint32_t)i;
                t.len = (uint32_t)n;
                i += n;
                if (i < len && text[i] == '(') {
                    t.kind = CB_TOK_FUNCTION;
                    i++;
                }
            }
        } else if (c == '(') {
            t.kind = CB_TOK_LPAREN;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else if (c == ')') {
            t.kind = CB_TOK_RPAREN;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else if (c == '[') {
            t.kind = CB_TOK_LBRACKET;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else if (c == ']') {
            t.kind = CB_TOK_RBRACKET;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else if (c == '{') {
            t.kind = CB_TOK_LBRACE;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else if (c == '}') {
            t.kind = CB_TOK_RBRACE;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else if (c == ':') {
            t.kind = CB_TOK_COLON;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else if (c == ';') {
            t.kind = CB_TOK_SEMICOLON;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else if (c == ',') {
            t.kind = CB_TOK_COMMA;
            t.start = (uint32_t)i;
            t.len = 1;
            i++;
        } else {
            t.kind = CB_TOK_DELIM;
            t.start = (uint32_t)i;
            t.len = 1;
            t.ch = c;
            i++;
        }
        if (tok_push(out, &t) != 0) {
            cb_css__tokvec_drop(out);
            return -1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Text helpers                                                        */
/* ------------------------------------------------------------------ */

int cb_css__ieqn(const char *a, size_t alen, const char *b, size_t blen) {
    size_t i;
    if (alen != blen) return 0;
    for (i = 0; i < alen; i++) {
        unsigned char x = (unsigned char)a[i];
        unsigned char y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x = (unsigned char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (unsigned char)(y - 'A' + 'a');
        if (x != y) return 0;
    }
    return 1;
}

int cb_css__ieq(const char *a, size_t alen, const char *b) {
    return cb_css__ieqn(a, alen, b, strlen(b));
}

int cb_css__slice_ieq(const char *base, uint32_t off, uint32_t len, const char *lit) {
    return cb_css__ieqn(base + off, len, lit, strlen(lit));
}

void cb_css__trim_range(const char *s, size_t len, uint32_t *out_start, uint32_t *out_len) {
    size_t a = 0;
    size_t b = len;
    while (a < b && cb_css__is_ws((unsigned char)s[a])) a++;
    while (b > a && cb_css__is_ws((unsigned char)s[b - 1])) b--;
    *out_start = (uint32_t)a;
    *out_len = (uint32_t)(b - a);
}

int cb_css__keyword_eq(const char *s, size_t len, const char *kw) {
    size_t klen = strlen(kw);
    return cb_css__ieqn(s, len, kw, klen);
}

int cb_css__split_components(const char *s, size_t len, CbCssSlice *out, int max_out) {
    size_t i = 0;
    int count = 0;
    while (i < len) {
        int depth = 0;
        int quote = 0;
        size_t start;
        size_t end;
        while (i < len && cb_css__is_ws((unsigned char)s[i])) i++;
        if (i >= len) break;
        start = i;
        while (i < len) {
            unsigned char c = (unsigned char)s[i];
            if (c == '/' && i + 1 < len && s[i + 1] == '*') {
                size_t j = i + 2;
                while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '/')) j++;
                if (depth == 0) break;
                i = (j + 1 < len) ? j + 2 : len;
                continue;
            }
            if (quote) {
                if (c == '\\' && i + 1 < len) {
                    i += 2;
                    continue;
                }
                if (c == (unsigned char)quote) quote = 0;
                i++;
                continue;
            }
            if (c == '"' || c == '\'') {
                quote = c;
                i++;
                continue;
            }
            if (c == '\\' && i + 1 < len) {
                i += 2;
                continue;
            }
            if (c == '(' || c == '[') depth++;
            else if (c == ')' || c == ']') {
                if (depth > 0) depth--;
            } else if (depth == 0 && cb_css__is_ws(c)) {
                break;
            }
            i++;
        }
        end = i;
        if (end > start && count < max_out) {
            out[count].start = (uint32_t)start;
            out[count].len = (uint32_t)(end - start);
            count++;
        }
        if (count >= max_out) break;
    }
    return count;
}

int cb_css__split_commas(const char *s, size_t len, CbCssSlice *out, int max_out) {
    size_t i = 0;
    size_t start = 0;
    int depth = 0;
    int quote = 0;
    int count = 0;
    while (i <= len) {
        unsigned char c = (i < len) ? (unsigned char)s[i] : 0;
        if (i < len && c == '/' && i + 1 < len && s[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '/')) j++;
            i = (j + 1 < len) ? j + 2 : len;
            continue;
        }
        if (quote) {
            if (c == '\\' && i + 1 < len) {
                i += 2;
                continue;
            }
            if (c == (unsigned char)quote) quote = 0;
            i++;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            i++;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') depth++;
        else if (c == ')' || c == ']' || c == '}') {
            if (depth > 0) depth--;
        }
        if (i == len || (c == ',' && depth == 0)) {
            if (count < max_out) {
                out[count].start = (uint32_t)start;
                out[count].len = (uint32_t)(i - start);
                count++;
            }
            start = i + 1;
        }
        i++;
    }
    return count;
}

/* ------------------------------------------------------------------ */
/* Length / number parsing                                             */
/* ------------------------------------------------------------------ */

static int unit_to_px(const char *u, size_t ulen, float num, float em, float root_em, float vw,
                      float vh, float *out) {
    if (ulen == 2 && cb_css__ieqn(u, ulen, "px", 2)) *out = num;
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "em", 2)) *out = num * em;
    else if (ulen == 3 && cb_css__ieqn(u, ulen, "rem", 3)) *out = num * root_em;
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "ex", 2)) *out = num * em * 0.5f;
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "ch", 2)) *out = num * em * 0.5f;
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "pt", 2)) *out = num * (96.0f / 72.0f);
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "pc", 2)) *out = num * 16.0f;
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "in", 2)) *out = num * 96.0f;
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "cm", 2)) *out = num * (96.0f / 2.54f);
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "mm", 2)) *out = num * (96.0f / 25.4f);
    else if (ulen == 1 && cb_css__ieqn(u, ulen, "q", 1)) *out = num * (96.0f / 101.6f);
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "vw", 2)) *out = num * vw / 100.0f;
    else if (ulen == 2 && cb_css__ieqn(u, ulen, "vh", 2)) *out = num * vh / 100.0f;
    else if (ulen == 4 && cb_css__ieqn(u, ulen, "vmin", 4)) *out = num * (vw < vh ? vw : vh) / 100.0f;
    else if (ulen == 4 && cb_css__ieqn(u, ulen, "vmax", 4)) *out = num * (vw > vh ? vw : vh) / 100.0f;
    else return 0;
    return 1;
}

/* unit_to_px at an offset into s (units are at most 4 bytes). */
static int unit_to_px_at(const char *s, size_t off, size_t ulen, float num, float em,
                         float root_em, float vw, float vh, float *out) {
    char u[16];
    size_t k;
    if (ulen >= sizeof(u)) return 0;
    for (k = 0; k < ulen; k++) u[k] = s[off + k];
    u[ulen] = 0;
    return unit_to_px(u, ulen, num, em, root_em, vw, vh, out);
}

static size_t trim_ws_l(const char *s, size_t len, size_t i) {
    while (i < len && cb_css__is_ws((unsigned char)s[i])) i++;
    return i;
}

static size_t trim_ws_r(const char *s, size_t len) {
    while (len > 0 && cb_css__is_ws((unsigned char)s[len - 1])) len--;
    return len;
}

/* A linear length: px + pct percent + optional unitless number. */
typedef struct CalcVal {
    float px;
    float pct;
    float num;
    int has_len;
    int has_pct;
    int has_num;
    int is_pct;
} CalcVal;

static int calc_expr(const char *s, size_t len, size_t *pos, float em, float root_em, float vw,
                     float vh, CalcVal *out, int depth);

static int calc_atom(const char *s, size_t len, size_t *pos, float em, float root_em, float vw,
                     float vh, CalcVal *out, int depth) {
    size_t i = trim_ws_l(s, len, *pos);
    size_t used = 0;
    float num = 0.0f;
    CalcVal v;
    if (depth > 16) return 0;
    memset(&v, 0, sizeof(v));
    if (i >= len) return 0;
    if (s[i] == '(') {
        i++;
        *pos = i;
        if (!calc_expr(s, len, pos, em, root_em, vw, vh, out, depth + 1)) return 0;
        i = trim_ws_l(s, len, *pos);
        if (i >= len || s[i] != ')') return 0;
        *pos = i + 1;
        return 1;
    }
    if (!cb_css__scan_number_at(s, i, len, &num, &used)) return 0;
    i += used;
    if (i < len && (is_ident_start((unsigned char)s[i]) || s[i] == '%')) {
        if (s[i] == '%') {
            v.pct = num;
            v.has_pct = 1;
            v.is_pct = 1;
            i++;
        } else {
            size_t ulen = scan_ident_raw(s, i, len);
            float px = 0.0f;
            if (ulen == 0 || !unit_to_px_at(s, i, ulen, num, em, root_em, vw, vh, &px)) return 0;
            v.px = px;
            v.has_len = 1;
            i += ulen;
        }
    } else {
        v.num = num;
        v.has_num = 1;
        if (num == 0.0f) {
            v.px = 0.0f;
            v.has_len = 1;
        }
    }
    *pos = i;
    *out = v;
    return 1;
}

static int calc_term(const char *s, size_t len, size_t *pos, float em, float root_em, float vw,
                     float vh, CalcVal *out, int depth) {
    CalcVal left;
    if (!calc_atom(s, len, pos, em, root_em, vw, vh, &left, depth)) return 0;
    for (;;) {
        size_t i = trim_ws_l(s, len, *pos);
        char op;
        CalcVal right;
        if (i >= len || (s[i] != '*' && s[i] != '/')) break;
        op = s[i];
        *pos = i + 1;
        if (!calc_atom(s, len, pos, em, root_em, vw, vh, &right, depth)) return 0;
        if (op == '*') {
            if (left.has_num && !left.has_len && !left.has_pct && (right.has_len || right.has_pct)) {
                float k = left.num;
                left.px = right.px * k;
                left.pct = right.pct * k;
                left.has_len = right.has_len;
                left.has_pct = right.has_pct;
                left.has_num = 0;
            } else if (right.has_num && !right.has_len && !right.has_pct) {
                left.px *= right.num;
                left.pct *= right.num;
                left.num *= right.num;
            } else if (left.has_num && !left.has_len && !left.has_pct && right.has_num) {
                left.num *= right.num;
            } else {
                return 0;
            }
        } else {
            if (!(right.has_num && !right.has_len && !right.has_pct) || right.num == 0.0f) return 0;
            left.px /= right.num;
            left.pct /= right.num;
            if (left.has_num) left.num /= right.num;
        }
    }
    *out = left;
    return 1;
}

static int calc_expr(const char *s, size_t len, size_t *pos, float em, float root_em, float vw,
                     float vh, CalcVal *out, int depth) {
    CalcVal left;
    if (depth > 16) return 0;
    if (!calc_term(s, len, pos, em, root_em, vw, vh, &left, depth)) return 0;
    for (;;) {
        size_t i = trim_ws_l(s, len, *pos);
        char op;
        CalcVal right;
        if (i >= len || (s[i] != '+' && s[i] != '-')) break;
        op = s[i];
        *pos = i + 1;
        if (!calc_term(s, len, pos, em, root_em, vw, vh, &right, depth)) return 0;
        if ((left.has_pct && right.has_num && !right.has_len && !right.has_pct) ||
            (right.has_pct && left.has_num && !left.has_len && !left.has_pct)) {
            return 0;
        }
        if (op == '+') {
            left.px += right.px;
            left.pct += right.pct;
            left.num += right.num;
        } else {
            left.px -= right.px;
            left.pct -= right.pct;
            left.num -= right.num;
        }
        left.has_len = left.has_len || right.has_len;
        left.has_pct = left.has_pct || right.has_pct;
        left.has_num = left.has_num && right.has_num;
    }
    *out = left;
    return 1;
}

int cb_css__parse_len(const char *s, size_t len, float em, float root_em, float vw, float vh,
                      float *px_out, float *pct_out, float *num_out) {
    size_t a;
    size_t b;
    size_t used = 0;
    float num = 0.0f;
    if (px_out) *px_out = 0.0f;
    if (pct_out) *pct_out = 0.0f;
    if (num_out) *num_out = 0.0f;
    if (!s) return 0;
    a = 0;
    while (a < len && cb_css__is_ws((unsigned char)s[a])) a++;
    b = trim_ws_r(s, len);
    if (a >= b) return 0;
    s += a;
    len = b - a;
    if (len >= 5 && cb_css__ieqn(s, 4, "calc", 4) && s[4] == '(') {
        size_t end = len;
        size_t pos = 5;
        CalcVal v;
        if (s[end - 1] != ')') return 0;
        memset(&v, 0, sizeof(v));
        if (!calc_expr(s, end - 1, &pos, em, root_em, vw, vh, &v, 0)) return 0;
        while (pos < end - 1 && cb_css__is_ws((unsigned char)s[pos])) pos++;
        if (pos != end - 1) return 0;
        if (!v.has_len && !v.has_pct) {
            if (v.has_num) {
                if (num_out) *num_out = v.num;
                if (v.num == 0.0f) {
                    if (px_out) *px_out = 0.0f;
                    return 1;
                }
            }
            return 0;
        }
        if (px_out) *px_out = v.px;
        if (pct_out) *pct_out = v.pct;
        return 1;
    }
    if (cb_css__scan_number(s, len, &num, &used)) {
        size_t i = used;
        if (i == len) {
            if (num_out) *num_out = num;
            if (num == 0.0f) {
                if (px_out) *px_out = 0.0f;
                return 1;
            }
            return 0;
        }
        if (s[i] == '%') {
            if (i + 1 != len) return 0;
            if (pct_out) *pct_out = num;
            return 1;
        }
        {
            size_t ulen = scan_ident_raw(s, i, len);
            float px = 0.0f;
            if (ulen == 0 || i + ulen != len) return 0;
            if (!unit_to_px_at(s, i, ulen, num, em, root_em, vw, vh, &px)) return 0;
            if (px_out) *px_out = px;
            if (num_out) *num_out = num;
            return 1;
        }
    }
    return 0;
}
