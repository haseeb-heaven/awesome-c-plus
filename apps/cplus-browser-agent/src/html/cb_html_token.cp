/* cb_html_token.cp — HTML5-style tokenizer.
 *
 * Covers the tokenizer modes a static parser needs: data, tag open/name,
 * attributes, comments, DOCTYPE, RCDATA (title/textarea) and RAWTEXT
 * (script/style/xmp/iframe/noembed/noframes/plaintext). Character
 * references are decoded in text, RCDATA and attribute values.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "../include/cb_base.hp"
#include "../include/cb_dom.hp"
#include "../include/cb_html.hp"
#include "cb_html_internal.hp"

static int tok_ws(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int tok_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    return c;
}

static int tok_is_alpha(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* ------------------------------------------------------------------ */
/* Token lifetime                                                      */
/* ------------------------------------------------------------------ */

void cb_token_init(CbToken *t) {
    if (!t) return;
    memset(t, 0, sizeof(CbToken));
    cb_buf_init(&t->name);
    cb_buf_init(&t->text);
    cb_buf_init(&t->doctype_public);
    cb_buf_init(&t->doctype_system);
}

void cb_token_reset(CbToken *t) {
    uint32_t i;
    if (!t) return;
    cb_buf_clear(&t->name);
    cb_buf_clear(&t->text);
    cb_buf_clear(&t->doctype_public);
    cb_buf_clear(&t->doctype_system);
    for (i = 0; i < t->attr_count; i++) {
        if (t->attrs[i].name) free(t->attrs[i].name);
        if (t->attrs[i].value) free(t->attrs[i].value);
    }
    t->attr_count = 0;
    t->self_closing = 0;
    t->type = CB_TOK_EOF;
}

void cb_token_drop(CbToken *t) {
    uint32_t i;
    if (!t) return;
    for (i = 0; i < t->attr_count; i++) {
        if (t->attrs[i].name) free(t->attrs[i].name);
        if (t->attrs[i].value) free(t->attrs[i].value);
    }
    if (t->attrs) free(t->attrs);
    t->attrs = NULL;
    t->attr_cap = 0;
    t->attr_count = 0;
    cb_buf_drop(&t->name);
    cb_buf_drop(&t->text);
    cb_buf_drop(&t->doctype_public);
    cb_buf_drop(&t->doctype_system);
    t->type = CB_TOK_EOF;
}

int cb_token_add_attr(CbToken *t, const char *name, size_t name_len, const char *value,
                      size_t value_len) {
    uint32_t i;
    char *ncopy;
    char *vcopy;
    if (!t || !name) return -1;
    for (i = 0; i < t->attr_count; i++) {
        if (strlen(t->attrs[i].name) == name_len &&
            memcmp(t->attrs[i].name, name, name_len) == 0) {
            return 0; /* first attribute wins */
        }
    }
    if (t->attr_count >= t->attr_cap) {
        uint32_t ncap = t->attr_cap ? t->attr_cap * 2 : 8;
        CbTokAttr *grown = (CbTokAttr *)realloc(t->attrs, (size_t)ncap * sizeof(CbTokAttr));
        if (!grown) return -1;
        t->attrs = grown;
        t->attr_cap = ncap;
    }
    ncopy = (char *)malloc(name_len + 1);
    vcopy = (char *)malloc(value_len + 1);
    if (!ncopy || !vcopy) {
        if (ncopy) free(ncopy);
        if (vcopy) free(vcopy);
        return -1;
    }
    memcpy(ncopy, name, name_len);
    ncopy[name_len] = 0;
    if (value && value_len > 0) memcpy(vcopy, value, value_len);
    vcopy[value_len] = 0;
    t->attrs[t->attr_count].name = ncopy;
    t->attrs[t->attr_count].value = vcopy;
    t->attrs[t->attr_count].name_len = name_len;
    t->attrs[t->attr_count].value_len = value_len;
    t->attr_count++;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Tokenizer init / state                                              */
/* ------------------------------------------------------------------ */

void cb_tokenizer_init(CbTokenizer *tk, const char *input, size_t len, int scripting) {
    if (!tk) return;
    memset(tk, 0, sizeof(CbTokenizer));
    tk->src = input ? input : "";
    tk->len = input ? len : 0;
    tk->pos = 0;
    tk->state = 0;
    tk->scripting = scripting ? 1 : 0;
    tk->done = 0;
    tk->raw_tag[0] = 0;
    tk->raw_tag_len = 0;
}

void cb_tokenizer_force_state(CbTokenizer *tk, const char *tag, int rcdata) {
    size_t n;
    if (!tk || !tag) return;
    n = strlen(tag);
    if (n >= sizeof(tk->raw_tag)) n = sizeof(tk->raw_tag) - 1;
    {
        size_t i;
        for (i = 0; i < n; i++) tk->raw_tag[i] = (char)tok_lower((unsigned char)tag[i]);
    }
    tk->raw_tag[n] = 0;
    tk->raw_tag_len = n;
    tk->state = rcdata ? 1 : 2;
}

void cb_tokenizer_drop(CbTokenizer *tk) {
    if (!tk) return;
    tk->src = NULL;
    tk->len = 0;
    tk->pos = 0;
}

static int tok_match_ci(const CbTokenizer *tk, size_t at, const char *lit) {
    size_t n = strlen(lit);
    size_t i;
    if (at + n > tk->len) return 0;
    for (i = 0; i < n; i++) {
        if (tok_lower((unsigned char)tk->src[at + i]) != tok_lower((unsigned char)lit[i])) {
            return 0;
        }
    }
    return 1;
}

static void tok_set_raw(CbTokenizer *tk, const char *tag, int raw) {
    /* state 0 = data, 1 = RCDATA, 2 = RAWTEXT, 3 = plaintext */
    if (raw == 3) {
        tk->raw_tag[0] = 0;
        tk->raw_tag_len = 0;
        tk->state = 3;
        return;
    }
    {
        size_t n = strlen(tag);
        if (n >= sizeof(tk->raw_tag)) n = sizeof(tk->raw_tag) - 1;
        memcpy(tk->raw_tag, tag, n);
        tk->raw_tag[n] = 0;
        tk->raw_tag_len = n;
        tk->state = raw;
    }
}

static void tok_append_cp(CbBuf *out, unsigned char c) {
    if (c == 0) {
        cb_buf_puts(out, "\xEF\xBF\xBD");
    } else {
        cb_buf_putc(out, (char)c);
    }
}

/* ------------------------------------------------------------------ */
/* Comments and doctype                                                */
/* ------------------------------------------------------------------ */

/* pos points at '<'. Consumes `<!--` ... `-->`. */
static void tok_comment(CbTokenizer *tk, CbToken *tok) {
    size_t i = tk->pos + 4;
    size_t start = i;
    tok->type = CB_TOK_COMMENT;
    if (i < tk->len && tk->src[i] == '>') {
        tk->pos = i + 1;
        return;
    }
    if (i + 1 < tk->len && tk->src[i] == '-' && tk->src[i + 1] == '>') {
        tk->pos = i + 2;
        return;
    }
    while (i < tk->len) {
        if (i + 2 < tk->len && tk->src[i] == '-' && tk->src[i + 1] == '-' &&
            tk->src[i + 2] == '>') {
            cb_buf_append(&tok->text, tk->src + start, i - start);
            tk->pos = i + 3;
            return;
        }
        if (i + 3 < tk->len && tk->src[i] == '-' && tk->src[i + 1] == '-' &&
            tk->src[i + 2] == '!' && tk->src[i + 3] == '>') {
            cb_buf_append(&tok->text, tk->src + start, i - start);
            tk->pos = i + 4;
            return;
        }
        i++;
    }
    cb_buf_append(&tok->text, tk->src + start, tk->len - start);
    tk->pos = tk->len;
}

static void tok_bogus_comment(CbTokenizer *tk, CbToken *tok, size_t start) {
    size_t i = start;
    tok->type = CB_TOK_COMMENT;
    while (i < tk->len && tk->src[i] != '>') {
        tok_append_cp(&tok->text, (unsigned char)tk->src[i]);
        i++;
    }
    if (i < tk->len && tk->src[i] == '>') i++;
    tk->pos = i;
}

static void tok_read_quoted(CbTokenizer *tk, size_t *i, CbBuf *out) {
    char q = tk->src[*i];
    (*i)++;
    while (*i < tk->len && tk->src[*i] != q) {
        tok_append_cp(out, (unsigned char)tk->src[*i]);
        (*i)++;
    }
    if (*i < tk->len) (*i)++;
}

static void tok_doctype(CbTokenizer *tk, CbToken *tok) {
    size_t i = tk->pos + 9; /* after "<!DOCTYPE" */
    tok->type = CB_TOK_DOCTYPE;
    while (i < tk->len && tok_ws((unsigned char)tk->src[i])) i++;
    {
        size_t start = i;
        while (i < tk->len && !tok_ws((unsigned char)tk->src[i]) && tk->src[i] != '>') i++;
        {
            size_t k;
            for (k = start; k < i; k++) {
                cb_buf_putc(&tok->name, (char)tok_lower((unsigned char)tk->src[k]));
            }
        }
    }
    /* Skip the identifier list, capturing PUBLIC/SYSTEM quoted values. */
    while (i < tk->len && tk->src[i] != '>') {
        while (i < tk->len && tok_ws((unsigned char)tk->src[i])) i++;
        if (i >= tk->len || tk->src[i] == '>') break;
        if (tok_match_ci(tk, i, "PUBLIC")) {
            i += 6;
            while (i < tk->len && tok_ws((unsigned char)tk->src[i])) i++;
            if (i < tk->len && (tk->src[i] == '"' || tk->src[i] == '\'')) {
                tok_read_quoted(tk, &i, &tok->doctype_public);
            }
            while (i < tk->len && tok_ws((unsigned char)tk->src[i])) i++;
            if (i < tk->len && (tk->src[i] == '"' || tk->src[i] == '\'')) {
                tok_read_quoted(tk, &i, &tok->doctype_system);
            }
        } else if (tok_match_ci(tk, i, "SYSTEM")) {
            i += 6;
            while (i < tk->len && tok_ws((unsigned char)tk->src[i])) i++;
            if (i < tk->len && (tk->src[i] == '"' || tk->src[i] == '\'')) {
                tok_read_quoted(tk, &i, &tok->doctype_system);
            }
        } else {
            /* bogus doctype: skip one char */
            i++;
        }
    }
    if (i < tk->len && tk->src[i] == '>') i++;
    tk->pos = i;
}

/* ------------------------------------------------------------------ */
/* Tags                                                                */
/* ------------------------------------------------------------------ */

/* Attempts to tokenize markup at tk->pos ('<'). Returns 1 when a token was
 * produced, 2 when input was consumed without producing one, 0 when the '<'
 * is plain text. */
static int tok_try_markup(CbTokenizer *tk, CbToken *tok) {
    size_t i;
    if (tk->pos + 1 >= tk->len) return 0;
    i = tk->pos + 1;
    {
        char c = tk->src[i];
        if (c == '!') {
            if (tok_match_ci(tk, i, "!--")) {
                tok_comment(tk, tok);
                return 1;
            }
            if (tok_match_ci(tk, i + 1, "DOCTYPE") &&
                (i + 8 >= tk->len || tok_ws((unsigned char)tk->src[i + 8]) ||
                 tk->src[i + 8] == '>')) {
                tok_doctype(tk, tok);
                return 1;
            }
            tok_bogus_comment(tk, tok, tk->pos + 2);
            return 1;
        }
        if (c == '/') {
            if (tk->pos + 2 >= tk->len) return 0;
            if (tok_is_alpha((unsigned char)tk->src[i + 1])) {
                /* end tag */
                size_t j = i + 1;
                while (j < tk->len && !tok_ws((unsigned char)tk->src[j]) &&
                       tk->src[j] != '/' && tk->src[j] != '>') {
                    cb_buf_putc(&tok->name, (char)tok_lower((unsigned char)tk->src[j]));
                    j++;
                }
                if (cb_buf_len(&tok->name) == 0) {
                    tok->type = CB_TOK_EOF;
                    tk->pos = tk->len;
                    return 2;
                }
                while (j < tk->len && tk->src[j] != '>') j++;
                if (j >= tk->len) {
                    /* EOF inside an end tag: drop the token */
                    tk->pos = tk->len;
                    return 2;
                }
                tk->pos = j + 1;
                tok->type = CB_TOK_END;
                return 1;
            }
            if (tk->src[i + 1] == '>') {
                tk->pos = i + 2;
                return 2;
            }
            tok_bogus_comment(tk, tok, tk->pos + 2);
            return 1;
        }
        if (c == '?') {
            tok_bogus_comment(tk, tok, i);
            return 1;
        }
        if (!tok_is_alpha((unsigned char)c)) return 0;
    }
    /* Start tag. */
    {
        size_t j = i;
        while (j < tk->len && !tok_ws((unsigned char)tk->src[j]) && tk->src[j] != '/' &&
               tk->src[j] != '>') {
            cb_buf_putc(&tok->name, (char)tok_lower((unsigned char)tk->src[j]));
            j++;
        }
        if (j >= tk->len) {
            tk->pos = tk->len;
            return 2;
        }
        tok->type = CB_TOK_START;
        /* Attributes */
        for (;;) {
            while (j < tk->len && tok_ws((unsigned char)tk->src[j])) j++;
            if (j >= tk->len) {
                tk->pos = tk->len;
                tok->type = CB_TOK_EOF;
                return 2;
            }
            if (tk->src[j] == '>') {
                j++;
                tk->pos = j;
                break;
            }
            if (tk->src[j] == '/') {
                if (j + 1 < tk->len && tk->src[j + 1] == '>') {
                    tok->self_closing = 1;
                    j += 2;
                    tk->pos = j;
                    break;
                }
                j++;
                continue;
            }
            {
                size_t ns = j;
                size_t nl;
                CbBuf an;
                CbBuf av;
                cb_buf_init(&an);
                cb_buf_init(&av);
                while (j < tk->len && !tok_ws((unsigned char)tk->src[j]) &&
                       tk->src[j] != '=' && tk->src[j] != '>' && tk->src[j] != '/') {
                    cb_buf_putc(&an, (char)tok_lower((unsigned char)tk->src[j]));
                    j++;
                }
                nl = j - ns;
                if (nl == 0) {
                    /* stray '=' or similar: skip a byte and keep going */
                    cb_buf_drop(&an);
                    cb_buf_drop(&av);
                    j++;
                    continue;
                }
                while (j < tk->len && tok_ws((unsigned char)tk->src[j])) j++;
                if (j < tk->len && tk->src[j] == '=') {
                    j++;
                    while (j < tk->len && tok_ws((unsigned char)tk->src[j])) j++;
                    if (j >= tk->len) {
                        cb_buf_drop(&an);
                        cb_buf_drop(&av);
                        tk->pos = tk->len;
                        tok->type = CB_TOK_EOF;
                        return 2;
                    }
                    if (tk->src[j] == '"' || tk->src[j] == '\'') {
                        char q = tk->src[j++];
                        while (j < tk->len && tk->src[j] != q) {
                            if (tk->src[j] == '&') {
                                size_t used = cb_html_entity_decode_ex(tk->src + j, tk->len - j,
                                                                       &av, 1);
                                if (used > 0) {
                                    j += used;
                                    continue;
                                }
                            }
                            tok_append_cp(&av, (unsigned char)tk->src[j]);
                            j++;
                        }
                        if (j >= tk->len) {
                            cb_buf_drop(&an);
                            cb_buf_drop(&av);
                            tk->pos = tk->len;
                            tok->type = CB_TOK_EOF;
                            return 2;
                        }
                        j++;
                    } else {
                        while (j < tk->len && !tok_ws((unsigned char)tk->src[j]) &&
                               tk->src[j] != '>') {
                            if (tk->src[j] == '&') {
                                size_t used = cb_html_entity_decode_ex(tk->src + j, tk->len - j,
                                                                       &av, 1);
                                if (used > 0) {
                                    j += used;
                                    continue;
                                }
                            }
                            tok_append_cp(&av, (unsigned char)tk->src[j]);
                            j++;
                        }
                    }
                }
                cb_token_add_attr(tok, cb_buf_data(&an), cb_buf_len(&an), cb_buf_data(&av),
                                  cb_buf_len(&av));
                cb_buf_drop(&an);
                cb_buf_drop(&av);
            }
        }
    }
    /* Switch to rawtext / rcdata for the content of these elements. */
    {
        const char *tag = cb_buf_data(&tok->name);
        if (strcmp(tag, "plaintext") == 0) {
            tok_set_raw(tk, tag, 3);
        } else if (cb_html_is_rcdata_tag(tag)) {
            tok_set_raw(tk, tag, 1);
        } else if (cb_html_is_rawtext_tag(tag)) {
            if (strcmp(tag, "noscript") == 0) {
                if (tk->scripting) tok_set_raw(tk, tag, 2);
            } else {
                tok_set_raw(tk, tag, 2);
            }
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Data and raw states                                                 */
/* ------------------------------------------------------------------ */

static int tok_match_end_tag(const CbTokenizer *tk, size_t at) {
    /* tk->raw_tag must match at `at + 2` (case-insensitive), followed by a
     * delimiter or '>' or EOF. */
    size_t n = tk->raw_tag_len;
    size_t k;
    if (at + 2 + n > tk->len) return 0;
    if (tk->src[at] != '<' || tk->src[at + 1] != '/') return 0;
    for (k = 0; k < n; k++) {
        if (tok_lower((unsigned char)tk->src[at + 2 + k]) !=
            tok_lower((unsigned char)tk->raw_tag[k])) {
            return 0;
        }
    }
    if (at + 2 + n < tk->len) {
        unsigned char nx = (unsigned char)tk->src[at + 2 + n];
        if (!(tok_ws(nx) || nx == '/' || nx == '>')) return 0;
    }
    return 1;
}

static void tok_scan_raw(CbTokenizer *tk, CbToken *tok) {
    size_t i = tk->pos;
    if (tk->state == 3) {
        /* plaintext: the rest is text */
        if (i < tk->len) {
            cb_buf_append(&tok->text, tk->src + i, tk->len - i);
            tok->type = CB_TOK_TEXT;
        } else {
            tok->type = CB_TOK_EOF;
        }
        tk->pos = tk->len;
        return;
    }
    while (i < tk->len) {
        if (tk->src[i] == '<' && tok_match_end_tag(tk, i)) {
            if (i > tk->pos) {
                /* emit the text before the end tag first */
                size_t k;
                if (tk->state == 1) {
                    /* RCDATA decodes character references */
                    size_t j = tk->pos;
                    while (j < i) {
                        if (tk->src[j] == '&') {
                            size_t used = cb_html_entity_decode_ex(tk->src + j, tk->len - j,
                                                                   &tok->text, 0);
                            if (used > 0) {
                                j += used;
                                continue;
                            }
                        }
                        tok_append_cp(&tok->text, (unsigned char)tk->src[j]);
                        j++;
                    }
                } else {
                    for (k = tk->pos; k < i; k++) {
                        tok_append_cp(&tok->text, (unsigned char)tk->src[k]);
                    }
                }
                tk->pos = i;
                tok->type = CB_TOK_TEXT;
                return;
            }
            /* Parse the end tag. */
            {
                size_t j = i + 2 + tk->raw_tag_len;
                while (j < tk->len && tk->src[j] != '>') j++;
                if (j >= tk->len) {
                    /* No closing '>': treat the rest as text. */
                    size_t k;
                    if (tk->state == 1) {
                        while (i < tk->len) {
                            if (tk->src[i] == '&') {
                                size_t used = cb_html_entity_decode_ex(tk->src + i, tk->len - i,
                                                                       &tok->text, 0);
                                if (used > 0) {
                                    i += used;
                                    continue;
                                }
                            }
                            tok_append_cp(&tok->text, (unsigned char)tk->src[i]);
                            i++;
                        }
                    } else {
                        for (k = tk->pos; k < tk->len; k++) {
                            tok_append_cp(&tok->text, (unsigned char)tk->src[k]);
                        }
                    }
                    tk->pos = tk->len;
                    tk->state = 0;
                    if (cb_buf_len(&tok->text) > 0) {
                        tok->type = CB_TOK_TEXT;
                    } else {
                        tok->type = CB_TOK_EOF;
                    }
                    return;
                }
                cb_buf_append(&tok->name, tk->raw_tag, tk->raw_tag_len);
                tk->pos = j + 1;
                tk->state = 0;
                tok->type = CB_TOK_END;
                return;
            }
        }
        i++;
    }
    /* No end tag: everything left is text. */
    {
        size_t k;
        if (tk->state == 1) {
            size_t j = tk->pos;
            while (j < tk->len) {
                if (tk->src[j] == '&') {
                    size_t used = cb_html_entity_decode_ex(tk->src + j, tk->len - j, &tok->text,
                                                           0);
                    if (used > 0) {
                        j += used;
                        continue;
                    }
                }
                tok_append_cp(&tok->text, (unsigned char)tk->src[j]);
                j++;
            }
        } else {
            for (k = tk->pos; k < tk->len; k++) {
                tok_append_cp(&tok->text, (unsigned char)tk->src[k]);
            }
        }
        if (cb_buf_len(&tok->text) > 0) {
            tok->type = CB_TOK_TEXT;
        } else {
            tok->type = CB_TOK_EOF;
        }
        tk->pos = tk->len;
        tk->state = 0;
    }
}

static void tok_scan_data(CbTokenizer *tk, CbToken *tok) {
    while (tk->pos < tk->len) {
        char c = tk->src[tk->pos];
        if (c == '<') {
            int r;
            if (cb_buf_len(&tok->text) > 0 && tk->pos + 1 < tk->len) {
                unsigned char n = (unsigned char)tk->src[tk->pos + 1];
                if (n == '!' || n == '/' || n == '?' || tok_is_alpha(n)) {
                    tok->type = CB_TOK_TEXT;
                    return;
                }
            }
            r = tok_try_markup(tk, tok);
            if (r == 1) return;
            if (r == 2) {
                if (cb_buf_len(&tok->text) > 0) {
                    tok->type = CB_TOK_TEXT;
                    return;
                }
                continue;
            }
            /* Plain '<' text. */
            cb_buf_putc(&tok->text, '<');
            tk->pos++;
            continue;
        }
        if (c == '&') {
            size_t used = cb_html_entity_decode_ex(tk->src + tk->pos, tk->len - tk->pos,
                                                   &tok->text, 0);
            if (used > 0) {
                tk->pos += used;
            } else {
                cb_buf_putc(&tok->text, '&');
                tk->pos++;
            }
            continue;
        }
        if (c == 0) {
            cb_buf_puts(&tok->text, "\xEF\xBF\xBD");
            tk->pos++;
            continue;
        }
        {
            size_t start = tk->pos;
            while (tk->pos < tk->len) {
                char d = tk->src[tk->pos];
                if (d == '<' || d == '&' || d == 0) break;
                tk->pos++;
            }
            cb_buf_append(&tok->text, tk->src + start, tk->pos - start);
        }
    }
    if (cb_buf_len(&tok->text) > 0) {
        tok->type = CB_TOK_TEXT;
    } else {
        tok->type = CB_TOK_EOF;
        tk->done = 1;
    }
}

int cb_tokenizer_next(CbTokenizer *tk, CbToken *tok) {
    if (!tk || !tok) return 0;
    cb_token_reset(tok);
    if (tk->pos >= tk->len) {
        tok->type = CB_TOK_EOF;
        tk->done = 1;
        return 0;
    }
    if (tk->state != 0) {
        tok_scan_raw(tk, tok);
    } else {
        tok_scan_data(tk, tok);
    }
    if (tok->type == CB_TOK_EOF) {
        tk->done = 1;
        return 0;
    }
    return 1;
}
