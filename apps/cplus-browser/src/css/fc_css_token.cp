/* fc_css_token.cp — CSS Syntax Level 3 tokenizer + shared text helpers.
 *
 * Tone: every consuming routine matches the CSS Syntax spec naming
 * (consume a token, consume a numeric token, consume an ident-like token).
 * Strings, urls, escapes and comments are handled; escapes are decoded by
 * fc_css_unescape() when a name is stored.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "fc_css_internal.hp"

/* ------------------------------------------------------------------ */
/* shared text helpers                                                */
/* ------------------------------------------------------------------ */

uint32_t fc_css_text_store(fc_arena *text, const char *s, uint32_t len) {
    uint32_t off;
    char *dst;
    if (text == (fc_arena *)0)
        return FC_NONE_ID;
    off = fc_arena_alloc(text, len + 1u);
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    dst = (char *)fc_arena_ptr(text, off);
    if (dst == (char *)0)
        return FC_NONE_ID;
    if (len > 0u && s != (const char *)0)
        memcpy(dst, s, len);
    dst[len] = '\0';
    return off;
}

int fc_css_ieq_n(const char *a, const char *b, uint32_t n) {
    uint32_t i;
    if (a == (const char *)0 || b == (const char *)0)
        return 0;
    for (i = 0u; i < n; i++) {
        int ca = (int)(unsigned char)a[i];
        int cb = (int)(unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z')
            ca += 32;
        if (cb >= 'A' && cb <= 'Z')
            cb += 32;
        if (ca != cb)
            return 0;
    }
    return 1;
}

int fc_css_ieq(const char *a, const char *b) {
    uint32_t la;
    if (a == (const char *)0 || b == (const char *)0)
        return 0;
    la = (uint32_t)strlen(a);
    if (la != (uint32_t)strlen(b))
        return 0;
    return fc_css_ieq_n(a, b, la);
}

/* ------------------------------------------------------------------ */
/* character classes                                                  */
/* ------------------------------------------------------------------ */

static int tok_is_ws(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int tok_is_digit(int c) {
    return c >= '0' && c <= '9';
}

static int tok_is_hex(int c) {
    return tok_is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int tok_is_ident_start(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

static int tok_is_ident_char(int c) {
    return tok_is_ident_start(c) || tok_is_digit(c) || c == '-';
}

static int tok_hex_val(int c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return 0;
}

static int tok_valid_escape(const char *s, uint32_t len, uint32_t pos) {
    if (pos + 1u >= len)
        return 0;
    if (s[pos] != '\\')
        return 0;
    return s[pos + 1u] != '\n';
}

static int tok_starts_ident(const char *s, uint32_t len, uint32_t pos) {
    int c0;
    int c1;
    if (pos >= len)
        return 0;
    c0 = (int)(unsigned char)s[pos];
    if (c0 == '-') {
        if (pos + 1u >= len)
            return 0;
        c1 = (int)(unsigned char)s[pos + 1u];
        if (tok_is_ident_start(c1) || c1 == '-')
            return 1;
        if (c1 == '\\' && tok_valid_escape(s, len, pos + 1u))
            return 1;
        return 0;
    }
    if (tok_is_ident_start(c0))
        return 1;
    if (c0 == '\\')
        return tok_valid_escape(s, len, pos);
    return 0;
}

static int tok_starts_number(const char *s, uint32_t len, uint32_t pos) {
    int c0;
    if (pos >= len)
        return 0;
    c0 = (int)(unsigned char)s[pos];
    if (tok_is_digit(c0))
        return 1;
    if (c0 == '.' && pos + 1u < len && tok_is_digit((int)(unsigned char)s[pos + 1u]))
        return 1;
    if (c0 == '+' || c0 == '-') {
        if (pos + 1u < len && tok_is_digit((int)(unsigned char)s[pos + 1u]))
            return 1;
        if (pos + 2u < len && s[pos + 1u] == '.' &&
            tok_is_digit((int)(unsigned char)s[pos + 2u]))
            return 1;
    }
    return 0;
}

static uint32_t tok_consume_ident_seq(const char *s, uint32_t len, uint32_t pos) {
    while (pos < len) {
        int c = (int)(unsigned char)s[pos];
        if (tok_is_ident_char(c)) {
            pos++;
            continue;
        }
        if (c == '\\' && tok_valid_escape(s, len, pos)) {
            pos += 2u;
            if (tok_is_hex((int)(unsigned char)s[pos - 1u])) {
                uint32_t n = 1u;
                pos--;
                while (pos < len && n < 6u && tok_is_hex((int)(unsigned char)s[pos])) {
                    pos++;
                    n++;
                }
                if (pos < len && tok_is_ws((int)(unsigned char)s[pos])) {
                    if (s[pos] == '\r' && pos + 1u < len && s[pos + 1u] == '\n')
                        pos++;
                    pos++;
                }
            }
            continue;
        }
        break;
    }
    return pos;
}

static uint32_t tok_consume_number(const char *s, uint32_t len, uint32_t pos) {
    int c;
    if (pos < len && (s[pos] == '+' || s[pos] == '-'))
        pos++;
    while (pos < len && tok_is_digit((int)(unsigned char)s[pos]))
        pos++;
    if (pos + 1u < len && s[pos] == '.' && tok_is_digit((int)(unsigned char)s[pos + 1u])) {
        pos++;
        while (pos < len && tok_is_digit((int)(unsigned char)s[pos]))
            pos++;
    }
    if (pos < len && (s[pos] == 'e' || s[pos] == 'E')) {
        uint32_t save = pos;
        uint32_t q = pos + 1u;
        if (q < len && (s[q] == '+' || s[q] == '-'))
            q++;
        if (q < len && tok_is_digit((int)(unsigned char)s[q])) {
            pos = q;
            while (pos < len && tok_is_digit((int)(unsigned char)s[pos]))
                pos++;
        } else {
            pos = save;
        }
        c = 0;
        (void)c;
    }
    return pos;
}

/* ------------------------------------------------------------------ */
/* escape decoding                                                    */
/* ------------------------------------------------------------------ */

int fc_css_unescape(const char *s, uint32_t len, char *out, uint32_t cap) {
    uint32_t i = 0u;
    uint32_t o = 0u;
    if (out == (char *)0 || cap == 0u)
        return 0;
    if (s == (const char *)0)
        len = 0u;
    while (i < len && o + 1u < cap) {
        int c = (int)(unsigned char)s[i];
        if (c != '\\') {
            ((unsigned char *)out)[o] = (unsigned char)c;
            o++;
            i++;
            continue;
        }
        i++;
        if (i >= len)
            break;
        if (tok_is_hex((int)(unsigned char)s[i])) {
            uint32_t cp = 0u;
            uint32_t n = 0u;
            while (i < len && n < 6u && tok_is_hex((int)(unsigned char)s[i])) {
                cp = cp * 16u + (uint32_t)tok_hex_val((int)(unsigned char)s[i]);
                i++;
                n++;
            }
            if (i < len && tok_is_ws((int)(unsigned char)s[i])) {
                if (s[i] == '\r' && i + 1u < len && s[i + 1u] == '\n')
                    i++;
                i++;
            }
            if (cp == 0u || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
                cp = 0xFFFDu;
            if (cp < 0x80u) {
                if (o + 1u < cap)
                    ((unsigned char *)out)[o++] = (unsigned char)cp;
            } else if (cp < 0x800u) {
                if (o + 2u < cap) {
                    ((unsigned char *)out)[o++] = (unsigned char)(0xC0u | (cp >> 6));
                    ((unsigned char *)out)[o++] = (unsigned char)(0x80u | (cp & 0x3Fu));
                }
            } else if (cp < 0x10000u) {
                if (o + 3u < cap) {
                    ((unsigned char *)out)[o++] = (unsigned char)(0xE0u | (cp >> 12));
                    ((unsigned char *)out)[o++] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
                    ((unsigned char *)out)[o++] = (unsigned char)(0x80u | (cp & 0x3Fu));
                }
            } else if (o + 4u < cap) {
                ((unsigned char *)out)[o++] = (unsigned char)(0xF0u | (cp >> 18));
                ((unsigned char *)out)[o++] = (unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
                ((unsigned char *)out)[o++] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
                ((unsigned char *)out)[o++] = (unsigned char)(0x80u | (cp & 0x3Fu));
            }
            continue;
        }
        out[o] = s[i];
        o++;
        i++;
    }
    out[o] = '\0';
    return (int)o;
}

/* ------------------------------------------------------------------ */
/* lexer                                                              */
/* ------------------------------------------------------------------ */

void fc_css_lexer_init(fc_css_lexer *lx, const char *src, uint32_t len) {
    if (lx == (fc_css_lexer *)0)
        return;
    lx->src = src;
    lx->len = (src == (const char *)0) ? 0u : len;
    lx->pos = 0u;
}

static float tok_parse_float(const char *s, uint32_t off, uint32_t end) {
    char tmp[64];
    uint32_t n = end - off;
    uint32_t i;
    if (n >= sizeof(tmp))
        n = (uint32_t)sizeof(tmp) - 1u;
    for (i = 0u; i < n; i++)
        tmp[i] = s[off + i];
    tmp[n] = '\0';
    return (float)strtod(tmp, (char **)0);
}

static void tok_clear(fc_css_tok *out) {
    out->kind = FC_TOK_EOF;
    out->off = 0u;
    out->len = 0u;
    out->num = 0.0f;
    out->unit_off = 0u;
    out->unit_len = 0u;
    out->hash_id = 0u;
}

static void tok_consume_string(fc_css_lexer *lx, fc_css_tok *out, uint32_t start) {
    const char *src = lx->src;
    uint32_t pos = lx->pos;
    int quote = (int)(unsigned char)src[pos];
    int bad = 0;
    pos++;
    while (pos < lx->len) {
        int c = (int)(unsigned char)src[pos];
        if (c == quote) {
            pos++;
            break;
        }
        if (c == '\n') {
            bad = 1;
            break;
        }
        if (c == '\\') {
            if (pos + 1u < lx->len) {
                if (src[pos + 1u] == '\r' && pos + 2u < lx->len && src[pos + 2u] == '\n')
                    pos += 3u;
                else
                    pos += 2u;
            } else {
                pos++;
            }
            continue;
        }
        pos++;
    }
    lx->pos = pos;
    out->kind = bad ? FC_TOK_BAD_STRING : FC_TOK_STRING;
    out->off = start;
    out->len = pos - start;
}

static void tok_consume_url(fc_css_lexer *lx, fc_css_tok *out, uint32_t start) {
    const char *src = lx->src;
    uint32_t pos = lx->pos;
    int bad = 0;
    while (pos < lx->len) {
        int c = (int)(unsigned char)src[pos];
        if (c == ')') {
            pos++;
            break;
        }
        if (tok_is_ws(c)) {
            while (pos < lx->len && tok_is_ws((int)(unsigned char)src[pos]))
                pos++;
            if (pos < lx->len && src[pos] == ')') {
                pos++;
                break;
            }
            bad = 1;
            break;
        }
        if (c == '"' || c == '\'' || c == '(') {
            bad = 1;
            break;
        }
        if (c == '\\' && tok_valid_escape(src, lx->len, pos)) {
            pos += 2u;
            continue;
        }
        pos++;
    }
    if (bad) {
        while (pos < lx->len) {
            if (src[pos] == ')') {
                pos++;
                break;
            }
            pos++;
        }
    }
    lx->pos = pos;
    out->kind = bad ? FC_TOK_BAD_URL : FC_TOK_URL;
    out->off = start;
    out->len = pos - start;
}

static int tok_named_url(const char *src, uint32_t name_off, uint32_t name_len) {
    return name_len == 3u && fc_css_ieq_n(src + name_off, "url", 3u);
}

int fc_css_lexer_next(fc_css_lexer *lx, fc_css_tok *out) {
    const char *src;
    uint32_t start;
    uint32_t pos;
    int c;
    if (out == (fc_css_tok *)0)
        return 0;
    tok_clear(out);
    if (lx == (fc_css_lexer *)0 || lx->src == (const char *)0 || lx->pos >= lx->len) {
        if (lx != (fc_css_lexer *)0)
            out->off = lx->len;
        return 0;
    }
    src = lx->src;
    /* Skip comments before the next token (a comment between tokens is not
     * whitespace, so it must not fuse two idents). */
    for (;;) {
        if (lx->pos + 1u < lx->len && src[lx->pos] == '/' && src[lx->pos + 1u] == '*') {
            uint32_t p = lx->pos + 2u;
            while (p + 1u < lx->len && !(src[p] == '*' && src[p + 1u] == '/'))
                p++;
            if (p + 1u < lx->len)
                lx->pos = p + 2u;
            else
                lx->pos = lx->len;
            if (lx->pos >= lx->len) {
                out->off = lx->len;
                return 0;
            }
            continue;
        }
        break;
    }
    start = lx->pos;
    pos = start;
    c = (int)(unsigned char)src[pos];
    if (tok_is_ws(c)) {
        while (pos < lx->len && tok_is_ws((int)(unsigned char)src[pos]))
            pos++;
        lx->pos = pos;
        out->kind = FC_TOK_WS;
        out->off = start;
        out->len = pos - start;
        return 1;
    }
    if (c == '"' || c == '\'') {
        tok_consume_string(lx, out, start);
        return 1;
    }
    if (c == '#') {
        if (pos + 1u < lx->len &&
            (tok_is_ident_char((int)(unsigned char)src[pos + 1u]) ||
             tok_valid_escape(src, lx->len, pos + 1u))) {
            uint32_t idlike = tok_starts_ident(src, lx->len, pos + 1u) ? 1u : 0u;
            pos = tok_consume_ident_seq(src, lx->len, pos + 1u);
            lx->pos = pos;
            out->kind = FC_TOK_HASH;
            out->off = start;
            out->len = pos - start;
            out->hash_id = idlike;
            return 1;
        }
        lx->pos = start + 1u;
        out->kind = FC_TOK_DELIM;
        out->off = start;
        out->len = 1u;
        return 1;
    }
    switch (c) {
        case '(':
            lx->pos = start + 1u; out->kind = FC_TOK_LPAREN; out->off = start; out->len = 1u; return 1;
        case ')':
            lx->pos = start + 1u; out->kind = FC_TOK_RPAREN; out->off = start; out->len = 1u; return 1;
        case '[':
            lx->pos = start + 1u; out->kind = FC_TOK_LBRACK; out->off = start; out->len = 1u; return 1;
        case ']':
            lx->pos = start + 1u; out->kind = FC_TOK_RBRACK; out->off = start; out->len = 1u; return 1;
        case '{':
            lx->pos = start + 1u; out->kind = FC_TOK_LBRACE; out->off = start; out->len = 1u; return 1;
        case '}':
            lx->pos = start + 1u; out->kind = FC_TOK_RBRACE; out->off = start; out->len = 1u; return 1;
        case ',':
            lx->pos = start + 1u; out->kind = FC_TOK_COMMA; out->off = start; out->len = 1u; return 1;
        case ':':
            lx->pos = start + 1u; out->kind = FC_TOK_COLON; out->off = start; out->len = 1u; return 1;
        case ';':
            lx->pos = start + 1u; out->kind = FC_TOK_SEMICOLON; out->off = start; out->len = 1u; return 1;
        default:
            break;
    }
    if (c == '<' && start + 4u <= lx->len && memcmp(src + start, "<!--", 4u) == 0) {
        lx->pos = start + 4u;
        out->kind = FC_TOK_CDO;
        out->off = start;
        out->len = 4u;
        return 1;
    }
    if (c == '-' && start + 3u <= lx->len && memcmp(src + start, "-->", 3u) == 0) {
        lx->pos = start + 3u;
        out->kind = FC_TOK_CDC;
        out->off = start;
        out->len = 3u;
        return 1;
    }
    if (c == '@') {
        if (pos + 1u < lx->len && tok_starts_ident(src, lx->len, pos + 1u)) {
            pos = tok_consume_ident_seq(src, lx->len, pos + 1u);
            lx->pos = pos;
            out->kind = FC_TOK_AT_KEYWORD;
            out->off = start;
            out->len = pos - start;
            return 1;
        }
        lx->pos = start + 1u;
        out->kind = FC_TOK_DELIM;
        out->off = start;
        out->len = 1u;
        return 1;
    }
    if (tok_starts_number(src, lx->len, pos)) {
        uint32_t num_end = tok_consume_number(src, lx->len, pos);
        out->num = tok_parse_float(src, start, num_end);
        if (num_end < lx->len && src[num_end] == '%') {
            lx->pos = num_end + 1u;
            out->kind = FC_TOK_PERCENTAGE;
            out->off = start;
            out->len = lx->pos - start;
            return 1;
        }
        if (tok_starts_ident(src, lx->len, num_end)) {
            uint32_t unit_end = tok_consume_ident_seq(src, lx->len, num_end);
            lx->pos = unit_end;
            out->kind = FC_TOK_DIMENSION;
            out->off = start;
            out->len = unit_end - start;
            out->unit_off = num_end;
            out->unit_len = unit_end - num_end;
            return 1;
        }
        lx->pos = num_end;
        out->kind = FC_TOK_NUMBER;
        out->off = start;
        out->len = num_end - start;
        return 1;
    }
    if (tok_starts_ident(src, lx->len, pos)) {
        uint32_t name_end = tok_consume_ident_seq(src, lx->len, pos);
        if (name_end < lx->len && src[name_end] == '(') {
            uint32_t after = name_end + 1u;
            if (tok_named_url(src, start, name_end - start)) {
                uint32_t q = after;
                while (q < lx->len && tok_is_ws((int)(unsigned char)src[q]))
                    q++;
                if (!(q < lx->len && (src[q] == '"' || src[q] == '\''))) {
                    lx->pos = after;
                    tok_consume_url(lx, out, start);
                    return 1;
                }
            }
            lx->pos = after;
            out->kind = FC_TOK_FUNCTION;
            out->off = start;
            out->len = name_end - start;
            return 1;
        }
        lx->pos = name_end;
        out->kind = FC_TOK_IDENT;
        out->off = start;
        out->len = name_end - start;
        return 1;
    }
    if (c == '\\' && tok_valid_escape(src, lx->len, pos)) {
        uint32_t name_end = tok_consume_ident_seq(src, lx->len, pos);
        if (name_end < lx->len && src[name_end] == '(') {
            lx->pos = name_end + 1u;
            out->kind = FC_TOK_FUNCTION;
            out->off = start;
            out->len = name_end - start;
            return 1;
        }
        lx->pos = name_end;
        out->kind = FC_TOK_IDENT;
        out->off = start;
        out->len = name_end - start;
        return 1;
    }
    lx->pos = start + 1u;
    out->kind = FC_TOK_DELIM;
    out->off = start;
    out->len = 1u;
    return 1;
}

int fc_css_token_count(const char *src, uint32_t len) {
    fc_css_lexer lx;
    fc_css_tok tok;
    int count = 0;
    fc_css_lexer_init(&lx, src, len);
    while (fc_css_lexer_next(&lx, &tok))
        count++;
    return count;
}
