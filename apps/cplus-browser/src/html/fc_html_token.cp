/* fc_html_token.cp — WHATWG §13.2.5 HTML tokenizer.
 *
 * Byte-oriented state machine covering the data/RCDATA/RAWTEXT/script-data/
 * plaintext content models, tag and attribute states, comments (including
 * bogus comments), doctypes, CDATA sections and character references.  The
 * tree builder drives the content model with fc_html_tok_set_content() after
 * inserting <script>, <style>, <title>, <textarea>, etc.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_html_internal.hp"

enum {
    S_DATA = 0,
    S_RCDATA,
    S_RAWTEXT,
    S_SCRIPT,
    S_PLAINTEXT,
    S_TAG_OPEN,
    S_END_TAG_OPEN,
    S_TAG_NAME,
    S_RCDATA_LT,
    S_RAWTEXT_LT,
    S_SCRIPT_LT,
    S_BEFORE_ATTR_NAME,
    S_ATTR_NAME,
    S_AFTER_ATTR_NAME,
    S_BEFORE_ATTR_VALUE,
    S_ATTR_VALUE_DQ,
    S_ATTR_VALUE_SQ,
    S_ATTR_VALUE_UQ,
    S_AFTER_ATTR_VALUE_Q,
    S_SELF_CLOSING,
    S_BOGUS_COMMENT,
    S_MARKUP_DECL,
    S_COMMENT_START,
    S_COMMENT_START_DASH,
    S_COMMENT,
    S_COMMENT_END_DASH,
    S_COMMENT_END,
    S_COMMENT_END_BANG,
    S_DOCTYPE,
    S_BEFORE_DOCTYPE_NAME,
    S_DOCTYPE_NAME,
    S_AFTER_DOCTYPE_NAME,
    S_CDATA
};

static int tok_is_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int tok_is_alpha(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static unsigned char tok_lower(unsigned char c) {
    if (c >= 'A' && c <= 'Z')
        return (unsigned char)(c + 32);
    return c;
}

static int tok_match_ci(const fc_html_tok *t, uint32_t pos, const char *lit) {
    uint32_t i = 0u;
    while (lit[i] != '\0') {
        if (pos + i >= t->len)
            return 0;
        if (tok_lower(t->src[pos + i]) != tok_lower((unsigned char)lit[i]))
            return 0;
        i++;
    }
    return 1;
}

void fc_html_token_init(fc_html_token *tok) {
    if (tok == (fc_html_token *)0)
        return;
    tok->type = 0;
    tok->name = (char *)0;
    tok->name_len = 0u;
    tok->has_name = 0;
    tok->self_closing = 0;
    tok->force_quirks = 0;
    tok->attrs = (fc_html_rawattr *)0;
    tok->attr_count = 0u;
    tok->text = (char *)0;
    tok->text_len = 0u;
}

void fc_html_token_free(fc_html_token *tok) {
    uint32_t i;
    if (tok == (fc_html_token *)0)
        return;
    if (tok->name != (char *)0)
        free(tok->name);
    if (tok->text != (char *)0)
        free(tok->text);
    if (tok->attrs != (fc_html_rawattr *)0) {
        for (i = 0u; i < tok->attr_count; i++) {
            if (tok->attrs[i].name != (char *)0)
                free(tok->attrs[i].name);
            if (tok->attrs[i].value != (char *)0)
                free(tok->attrs[i].value);
        }
        free(tok->attrs);
    }
    tok->type = 0;
    tok->name = (char *)0;
    tok->name_len = 0u;
    tok->has_name = 0;
    tok->self_closing = 0;
    tok->force_quirks = 0;
    tok->attrs = (fc_html_rawattr *)0;
    tok->attr_count = 0u;
    tok->text = (char *)0;
    tok->text_len = 0u;
}

void fc_html_tok_init(fc_html_tok *t, const unsigned char *src, uint32_t len) {
    FCSBuf *fc_ref_0 = &t->text;
    FCSBuf *fc_ref_1 = &t->name;
    FCSBuf *fc_ref_2 = &t->comment;
    FCSBuf *fc_ref_3 = &t->attr_name;
    FCSBuf *fc_ref_4 = &t->attr_value;
    FCSBuf *fc_ref_5 = &t->doctype;
    memset(t, 0, sizeof(*t));
    t->src = src;
    t->len = len;
    t->pos = 0u;
    t->state = S_DATA;
    fc_ref_0->init();
    fc_ref_1->init();
    fc_ref_2->init();
    fc_ref_3->init();
    fc_ref_4->init();
    fc_ref_5->init();
}

static void tok_free_attrs(fc_html_tok *t) {
    uint32_t i;
    if (t->attrs == (fc_html_rawattr *)0) {
        t->attr_count = 0u;
        t->attr_cap = 0u;
        return;
    }
    for (i = 0u; i < t->attr_count; i++) {
        if (t->attrs[i].name != (char *)0)
            free(t->attrs[i].name);
        if (t->attrs[i].value != (char *)0)
            free(t->attrs[i].value);
    }
    free(t->attrs);
    t->attrs = (fc_html_rawattr *)0;
    t->attr_count = 0u;
    t->attr_cap = 0u;
}

void fc_html_tok_free(fc_html_tok *t) {
    FCSBuf *fc_ref_0 = &t->text;
    FCSBuf *fc_ref_1 = &t->name;
    FCSBuf *fc_ref_2 = &t->comment;
    FCSBuf *fc_ref_3 = &t->attr_name;
    FCSBuf *fc_ref_4 = &t->attr_value;
    FCSBuf *fc_ref_5 = &t->doctype;
    if (t == (fc_html_tok *)0)
        return;
    fc_ref_0->drop();
    fc_ref_1->drop();
    fc_ref_2->drop();
    fc_ref_3->drop();
    fc_ref_4->drop();
    fc_ref_5->drop();
    tok_free_attrs(t);
    memset(t, 0, sizeof(*t));
}

void fc_html_tok_set_content(fc_html_tok *t, int model) {
    switch (model) {
    case FC_CM_RCDATA: t->state = S_RCDATA; break;
    case FC_CM_RAWTEXT: t->state = S_RAWTEXT; break;
    case FC_CM_SCRIPT: t->state = S_SCRIPT; break;
    case FC_CM_PLAINTEXT: t->state = S_PLAINTEXT; break;
    default: t->state = S_DATA; break;
    }
}

void fc_html_tok_set_last_start(fc_html_tok *t, const char *tag) {
    size_t i = 0u;
    if (tag == (const char *)0) {
        t->last_start_tag[0] = '\0';
        return;
    }
    while (tag[i] != '\0' && i + 1u < sizeof(t->last_start_tag)) {
        t->last_start_tag[i] = (char)tok_lower((unsigned char)tag[i]);
        i++;
    }
    t->last_start_tag[i] = '\0';
}

static void tok_begin_tag(fc_html_tok *t, int is_end) {
    tok_free_attrs(t);
    t->name.len = 0u;
    t->attr_name.len = 0u;
    t->attr_value.len = 0u;
    t->is_end_tag = is_end;
    t->self_closing = 0;
    t->have_attr_name = 0;
    t->attr_has_value = 0;
}

static void tok_reset_tag(fc_html_tok *t) {
    tok_free_attrs(t);
    t->name.len = 0u;
    t->attr_name.len = 0u;
    t->attr_value.len = 0u;
    t->have_attr_name = 0;
    t->attr_has_value = 0;
    t->is_end_tag = 0;
    t->self_closing = 0;
}

static void tok_commit_attr(fc_html_tok *t) {
    FCSBuf *fc_ref_0 = &t->attr_name;
    FCSBuf *fc_ref_1 = &t->attr_value;
    uint32_t i;
    fc_html_rawattr *na;
    char *nm;
    char *vl;
    if (!t->have_attr_name || t->attr_name.len == 0u) {
        t->have_attr_name = 0;
        return;
    }
    nm = fc_ref_0->cstr();
    if (nm == (char *)0) {
        t->have_attr_name = 0;
        return;
    }
    for (i = 0u; i < t->attr_count; i++) {
        if (strcmp(t->attrs[i].name, nm) == 0) {
            t->have_attr_name = 0;
            return;
        }
    }
    vl = fc_ref_1->cstr();
    if (t->attr_count >= t->attr_cap) {
        uint32_t ncap = t->attr_cap == 0u ? 8u : t->attr_cap * 2u;
        na = (fc_html_rawattr *)realloc(t->attrs, ncap * sizeof(fc_html_rawattr));
        if (na == (fc_html_rawattr *)0) {
            t->have_attr_name = 0;
            return;
        }
        t->attrs = na;
        t->attr_cap = ncap;
    }
    {
        fc_html_rawattr *a = &t->attrs[t->attr_count];
        a->name = (char *)malloc(t->attr_name.len + 1u);
        a->value = (char *)malloc(t->attr_value.len + 1u);
        if (a->name == (char *)0 || a->value == (char *)0) {
            if (a->name != (char *)0)
                free(a->name);
            if (a->value != (char *)0)
                free(a->value);
            t->have_attr_name = 0;
            return;
        }
        memcpy(a->name, nm, t->attr_name.len + 1u);
        if (vl != (char *)0)
            memcpy(a->value, vl, t->attr_value.len + 1u);
        else
            a->value[0] = '\0';
        a->name_len = t->attr_name.len;
        a->value_len = t->attr_value.len;
        t->attr_count++;
    }
    t->have_attr_name = 0;
}

static void tok_emit_tag(fc_html_tok *t, fc_html_token *out) {
    FCSBuf *fc_ref_0 = &t->name;
    if (t->have_attr_name)
        tok_commit_attr(t);
    out->type = t->is_end_tag ? FC_HTOK_END : FC_HTOK_START;
    out->name_len = t->name.len;
    out->name = fc_ref_0->cstr();
    t->name.data = (char *)0;
    t->name.len = 0u;
    t->name.cap = 0u;
    out->self_closing = t->self_closing;
    out->attrs = t->attrs;
    out->attr_count = t->attr_count;
    t->attrs = (fc_html_rawattr *)0;
    t->attr_count = 0u;
    t->attr_cap = 0u;
    if (!t->is_end_tag && out->name != (char *)0)
        fc_html_tok_set_last_start(t, out->name);
    t->is_end_tag = 0;
    t->self_closing = 0;
    t->have_attr_name = 0;
    t->attr_has_value = 0;
}

static void tok_emit_text(fc_html_tok *t, fc_html_token *out) {
    FCSBuf *fc_ref_0 = &t->text;
    out->type = FC_HTOK_TEXT;
    out->text_len = t->text.len;
    out->text = fc_ref_0->cstr();
    t->text.data = (char *)0;
    t->text.len = 0u;
    t->text.cap = 0u;
}

static void tok_emit_comment(fc_html_tok *t, fc_html_token *out) {
    FCSBuf *fc_ref_0 = &t->comment;
    out->type = FC_HTOK_COMMENT;
    out->text_len = t->comment.len;
    out->text = fc_ref_0->cstr();
    t->comment.data = (char *)0;
    t->comment.len = 0u;
    t->comment.cap = 0u;
}

static void tok_app_byte_text(fc_html_tok *t, unsigned char c) {
    FCSBuf *fc_ref_0 = &t->text;
    if (c == 0u)
        fc_ref_0->append_utf8( 0xFFFDu);
    else
        fc_ref_0->append_byte( (char)c);
}

/* Try to consume a character reference at t->pos (src[pos] == '&'). */
static void tok_consume_entity(fc_html_tok *t, int in_attr) {
    FCSBuf *fc_ref_0 = &t->text;
    char dec[16];
    uint32_t dlen = 0u;
    uint32_t consumed = 0u;
    if (fc_html_entity_at(t->src, t->len, t->pos, dec, &dlen, &consumed, in_attr) && dlen > 0u) {
        fc_ref_0->append( dec, dlen);
        t->pos += consumed;
    } else {
        fc_ref_0->append_byte( '&');
        t->pos++;
    }
}

/* Match </last_start_tag followed by whitespace, '/' or '>' at src[pos]=='/'. */
static int tok_try_raw_end_tag(fc_html_tok *t) {
    FCSBuf *fc_ref_0 = &t->name;
    const char *tag = t->last_start_tag;
    uint32_t tl = (uint32_t)strlen(tag);
    uint32_t i;
    if (tl == 0u)
        return 0;
    if (t->pos + 1u + tl > t->len)
        return 0;
    for (i = 0u; i < tl; i++) {
        if (tok_lower(t->src[t->pos + 1u + i]) != (unsigned char)tag[i])
            return 0;
    }
    if (t->pos + 1u + tl < t->len) {
        unsigned char after = t->src[t->pos + 1u + tl];
        if (!tok_is_ws(after) && after != '/' && after != '>')
            return 0;
    }
    t->pos += 1u + tl;
    while (t->pos < t->len && t->src[t->pos] != '>')
        t->pos++;
    if (t->pos < t->len)
        t->pos++;
    tok_begin_tag(t, 1);
    fc_ref_0->append( tag, tl);
    return 1;
}

int fc_html_tok_next(fc_html_tok *t, fc_html_token *out) {
    FCSBuf *fc_ref_0 = &t->text;
    FCSBuf *fc_ref_1 = &t->text;
    FCSBuf *fc_ref_2 = &t->comment;
    FCSBuf *fc_ref_3 = &t->name;
    FCSBuf *fc_ref_4 = &t->attr_name;
    FCSBuf *fc_ref_5 = &t->attr_value;
    fc_html_token_free(out);
    if (t->eof_emitted) {
        out->type = FC_HTOK_EOF;
        return 1;
    }
    for (;;) {
        unsigned char c;
        switch (t->state) {
        case S_DATA:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (c == '&') {
                    tok_consume_entity(t, 0);
                } else if (c == '<') {
                    t->pos++;
                    t->state = S_TAG_OPEN;
                    if (t->text.len > 0u) {
                        tok_emit_text(t, out);
                        return 1;
                    }
                    break;
                } else {
                    tok_app_byte_text(t, c);
                    t->pos++;
                }
            }
            if (t->pos >= t->len) {
                if (t->text.len > 0u) {
                    tok_emit_text(t, out);
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            continue;

        case S_TAG_OPEN:
            if (t->pos >= t->len) {
                fc_ref_1->append_byte( '<');
                t->state = S_DATA;
                continue;
            }
            c = t->src[t->pos];
            if (c == '!') {
                t->pos++;
                t->state = S_MARKUP_DECL;
                continue;
            }
            if (c == '/') {
                t->pos++;
                t->state = S_END_TAG_OPEN;
                continue;
            }
            if (tok_is_alpha(c)) {
                tok_begin_tag(t, 0);
                t->state = S_TAG_NAME;
                continue;
            }
            if (c == '?') {
                t->pos++;
                t->state = S_BOGUS_COMMENT;
                t->comment.len = 0u;
                fc_ref_2->append_byte( '?');
                continue;
            }
            fc_ref_1->append_byte( '<');
            t->state = S_DATA;
            continue;

        case S_END_TAG_OPEN:
            if (t->pos >= t->len) {
                fc_ref_1->append( "</", 2u);
                t->state = S_DATA;
                continue;
            }
            c = t->src[t->pos];
            if (tok_is_alpha(c)) {
                tok_begin_tag(t, 1);
                t->state = S_TAG_NAME;
                continue;
            }
            if (c == '>') {
                t->pos++;
                t->state = S_DATA;
                continue;
            }
            t->state = S_BOGUS_COMMENT;
            t->comment.len = 0u;
            continue;

        case S_TAG_NAME:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (tok_is_ws(c)) {
                    t->pos++;
                    t->state = S_BEFORE_ATTR_NAME;
                    break;
                }
                if (c == '/') {
                    t->pos++;
                    t->state = S_SELF_CLOSING;
                    break;
                }
                if (c == '>') {
                    t->pos++;
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->pos++;
                if (c == 0u)
                    fc_ref_3->append_utf8( 0xFFFDu);
                else
                    fc_ref_3->lower_append( c);
            }
            if (t->pos >= t->len) {
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            continue;

        case S_BEFORE_ATTR_NAME:
            while (t->pos < t->len && tok_is_ws(t->src[t->pos]))
                t->pos++;
            if (t->pos >= t->len) {
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '/') {
                t->pos++;
                t->state = S_SELF_CLOSING;
                continue;
            }
            if (c == '>') {
                t->pos++;
                tok_emit_tag(t, out);
                t->state = S_DATA;
                return 1;
            }
            t->attr_name.len = 0u;
            t->attr_value.len = 0u;
            t->have_attr_name = 1;
            t->attr_has_value = 0;
            t->state = S_ATTR_NAME;
            continue;

        case S_ATTR_NAME:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (tok_is_ws(c) || c == '/' || c == '>' || c == '=') {
                    if (c == '=') {
                        t->pos++;
                        t->state = S_BEFORE_ATTR_VALUE;
                    } else if (c == '/') {
                        tok_commit_attr(t);
                        t->pos++;
                        t->state = S_SELF_CLOSING;
                    } else if (c == '>') {
                        tok_commit_attr(t);
                        t->pos++;
                        tok_emit_tag(t, out);
                        t->state = S_DATA;
                        return 1;
                    } else {
                        tok_commit_attr(t);
                        t->pos++;
                        t->state = S_AFTER_ATTR_NAME;
                    }
                    break;
                }
                t->pos++;
                if (c == 0u)
                    fc_ref_4->append_utf8( 0xFFFDu);
                else
                    fc_ref_4->lower_append( c);
            }
            if (t->pos >= t->len) {
                tok_commit_attr(t);
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            continue;

        case S_AFTER_ATTR_NAME:
            while (t->pos < t->len && tok_is_ws(t->src[t->pos]))
                t->pos++;
            if (t->pos >= t->len) {
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '/') {
                t->pos++;
                t->state = S_SELF_CLOSING;
                continue;
            }
            if (c == '=') {
                t->pos++;
                t->state = S_BEFORE_ATTR_VALUE;
                continue;
            }
            if (c == '>') {
                t->pos++;
                tok_emit_tag(t, out);
                t->state = S_DATA;
                return 1;
            }
            /* NotFound: start a new attribute and reconsume. */
            tok_commit_attr(t);
            t->attr_name.len = 0u;
            t->attr_value.len = 0u;
            t->have_attr_name = 1;
            t->attr_has_value = 0;
            t->state = S_ATTR_NAME;
            continue;

        case S_BEFORE_ATTR_VALUE:
            while (t->pos < t->len && tok_is_ws(t->src[t->pos]))
                t->pos++;
            if (t->pos >= t->len) {
                tok_commit_attr(t);
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '"') {
                t->pos++;
                t->state = S_ATTR_VALUE_DQ;
                continue;
            }
            if (c == '\'') {
                t->pos++;
                t->state = S_ATTR_VALUE_SQ;
                continue;
            }
            if (c == '>') {
                t->pos++;
                tok_commit_attr(t);
                tok_emit_tag(t, out);
                t->state = S_DATA;
                return 1;
            }
            t->state = S_ATTR_VALUE_UQ;
            continue;

        case S_ATTR_VALUE_DQ:
        case S_ATTR_VALUE_SQ: {
            unsigned char quote = (t->state == S_ATTR_VALUE_DQ) ? (unsigned char)'"' : (unsigned char)'\'';
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (c == quote) {
                    t->pos++;
                    tok_commit_attr(t);
                    t->state = S_AFTER_ATTR_VALUE_Q;
                    break;
                }
                if (c == '&') {
                    char dec[16];
                    uint32_t dlen = 0u;
                    uint32_t consumed = 0u;
                    if (fc_html_entity_at(t->src, t->len, t->pos, dec, &dlen, &consumed, 1) && dlen > 0u) {
                        fc_ref_5->append( dec, dlen);
                        t->pos += consumed;
                    } else {
                        fc_ref_5->append_byte( '&');
                        t->pos++;
                    }
                    continue;
                }
                t->pos++;
                if (c == 0u)
                    fc_ref_5->append_utf8( 0xFFFDu);
                else
                    fc_ref_5->append_byte( (char)c);
            }
            if (t->pos >= t->len) {
                tok_commit_attr(t);
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            continue;
        }

        case S_ATTR_VALUE_UQ:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (tok_is_ws(c)) {
                    t->pos++;
                    tok_commit_attr(t);
                    t->state = S_BEFORE_ATTR_NAME;
                    break;
                }
                if (c == '>') {
                    t->pos++;
                    tok_commit_attr(t);
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                if (c == '&') {
                    char dec[16];
                    uint32_t dlen = 0u;
                    uint32_t consumed = 0u;
                    if (fc_html_entity_at(t->src, t->len, t->pos, dec, &dlen, &consumed, 1) && dlen > 0u) {
                        fc_ref_5->append( dec, dlen);
                        t->pos += consumed;
                    } else {
                        fc_ref_5->append_byte( '&');
                        t->pos++;
                    }
                    continue;
                }
                t->pos++;
                if (c == 0u)
                    fc_ref_5->append_utf8( 0xFFFDu);
                else
                    fc_ref_5->append_byte( (char)c);
            }
            if (t->pos >= t->len) {
                tok_commit_attr(t);
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            continue;

        case S_AFTER_ATTR_VALUE_Q:
            if (t->pos >= t->len) {
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            c = t->src[t->pos];
            if (tok_is_ws(c)) {
                t->pos++;
                t->state = S_BEFORE_ATTR_NAME;
                continue;
            }
            if (c == '/') {
                t->pos++;
                t->state = S_SELF_CLOSING;
                continue;
            }
            if (c == '>') {
                t->pos++;
                tok_emit_tag(t, out);
                t->state = S_DATA;
                return 1;
            }
            t->state = S_BEFORE_ATTR_NAME;
            continue;

        case S_SELF_CLOSING:
            if (t->pos >= t->len) {
                if (t->name.len > 0u) {
                    tok_emit_tag(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '>') {
                t->self_closing = 1;
                t->pos++;
                tok_emit_tag(t, out);
                t->state = S_DATA;
                return 1;
            }
            t->state = S_BEFORE_ATTR_NAME;
            continue;

        case S_RCDATA:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (c == '&') {
                    tok_consume_entity(t, 0);
                } else if (c == '<') {
                    t->pos++;
                    t->state = S_RCDATA_LT;
                    if (t->text.len > 0u) {
                        tok_emit_text(t, out);
                        return 1;
                    }
                    break;
                } else {
                    tok_app_byte_text(t, c);
                    t->pos++;
                }
            }
            if (t->pos >= t->len) {
                if (t->text.len > 0u) {
                    tok_emit_text(t, out);
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            continue;

        case S_RCDATA_LT:
            if (t->pos < t->len && t->src[t->pos] == '/' && tok_try_raw_end_tag(t)) {
                tok_emit_tag(t, out);
                t->state = S_DATA;
                return 1;
            }
            fc_ref_1->append_byte( '<');
            t->state = S_RCDATA;
            continue;

        case S_RAWTEXT:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (c == '<') {
                    t->pos++;
                    t->state = S_RAWTEXT_LT;
                    if (t->text.len > 0u) {
                        tok_emit_text(t, out);
                        return 1;
                    }
                    break;
                }
                tok_app_byte_text(t, c);
                t->pos++;
            }
            if (t->pos >= t->len) {
                if (t->text.len > 0u) {
                    tok_emit_text(t, out);
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            continue;

        case S_RAWTEXT_LT:
            if (t->pos < t->len && t->src[t->pos] == '/' && tok_try_raw_end_tag(t)) {
                tok_emit_tag(t, out);
                t->state = S_DATA;
                return 1;
            }
            fc_ref_1->append_byte( '<');
            t->state = S_RAWTEXT;
            continue;

        case S_SCRIPT:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (c == '<') {
                    t->pos++;
                    t->state = S_SCRIPT_LT;
                    if (t->text.len > 0u) {
                        tok_emit_text(t, out);
                        return 1;
                    }
                    break;
                }
                tok_app_byte_text(t, c);
                t->pos++;
            }
            if (t->pos >= t->len) {
                if (t->text.len > 0u) {
                    tok_emit_text(t, out);
                    return 1;
                }
                t->eof_emitted = 1;
                out->type = FC_HTOK_EOF;
                return 1;
            }
            continue;

        case S_SCRIPT_LT:
            if (t->pos < t->len && t->src[t->pos] == '/' && tok_try_raw_end_tag(t)) {
                tok_emit_tag(t, out);
                t->state = S_DATA;
                return 1;
            }
            fc_ref_1->append_byte( '<');
            t->state = S_SCRIPT;
            continue;

        case S_PLAINTEXT:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                tok_app_byte_text(t, c);
                t->pos++;
            }
            if (t->text.len > 0u) {
                tok_emit_text(t, out);
                return 1;
            }
            t->eof_emitted = 1;
            out->type = FC_HTOK_EOF;
            return 1;

        case S_BOGUS_COMMENT:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (c == '>') {
                    t->pos++;
                    tok_emit_comment(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                t->pos++;
                if (c == 0u)
                    fc_ref_2->append_utf8( 0xFFFDu);
                else
                    fc_ref_2->append_byte( (char)c);
            }
            tok_emit_comment(t, out);
            t->state = S_DATA;
            return 1;

        case S_MARKUP_DECL:
            if (t->pos + 1u < t->len && t->src[t->pos] == '-' && t->src[t->pos + 1u] == '-') {
                t->pos += 2u;
                t->comment.len = 0u;
                t->state = S_COMMENT_START;
                continue;
            }
            if (tok_match_ci(t, t->pos, "DOCTYPE")) {
                t->pos += 7u;
                t->name.len = 0u;
                t->state = S_DOCTYPE;
                continue;
            }
            if (t->pos + 6u < t->len && memcmp(t->src + t->pos, "[CDATA[", 7u) == 0) {
                t->pos += 7u;
                t->comment.len = 0u;
                t->state = S_CDATA;
                continue;
            }
            t->comment.len = 0u;
            t->state = S_BOGUS_COMMENT;
            continue;

        case S_CDATA:
            while (t->pos < t->len) {
                if (t->src[t->pos] == ']' && t->pos + 2u < t->len &&
                    t->src[t->pos + 1u] == ']' && t->src[t->pos + 2u] == '>') {
                    t->pos += 3u;
                    tok_emit_text(t, out);
                    t->state = S_DATA;
                    return 1;
                }
                tok_app_byte_text(t, t->src[t->pos]);
                t->pos++;
            }
            if (t->text.len > 0u) {
                tok_emit_text(t, out);
                return 1;
            }
            t->eof_emitted = 1;
            out->type = FC_HTOK_EOF;
            return 1;

        case S_COMMENT_START:
            if (t->pos >= t->len) {
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '-') {
                t->pos++;
                t->state = S_COMMENT_START_DASH;
                continue;
            }
            if (c == '>') {
                t->pos++;
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            t->state = S_COMMENT;
            continue;

        case S_COMMENT_START_DASH:
            if (t->pos >= t->len) {
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '-') {
                t->pos++;
                t->state = S_COMMENT_END;
                continue;
            }
            if (c == '>') {
                t->pos++;
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            fc_ref_2->append_byte( '-');
            t->state = S_COMMENT;
            continue;

        case S_COMMENT:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (c == '-') {
                    t->pos++;
                    t->state = S_COMMENT_END_DASH;
                    break;
                }
                t->pos++;
                if (c == 0u)
                    fc_ref_2->append_utf8( 0xFFFDu);
                else
                    fc_ref_2->append_byte( (char)c);
            }
            if (t->pos >= t->len) {
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            continue;

        case S_COMMENT_END_DASH:
            if (t->pos >= t->len) {
                fc_ref_2->append_byte( '-');
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '-') {
                t->pos++;
                t->state = S_COMMENT_END;
                continue;
            }
            fc_ref_2->append_byte( '-');
            t->state = S_COMMENT;
            continue;

        case S_COMMENT_END:
            if (t->pos >= t->len) {
                fc_ref_2->append( "--", 2u);
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '>') {
                t->pos++;
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            if (c == '!') {
                t->pos++;
                t->state = S_COMMENT_END_BANG;
                continue;
            }
            if (c == '-') {
                t->pos++;
                fc_ref_2->append_byte( '-');
                continue;
            }
            fc_ref_2->append( "--", 2u);
            t->state = S_COMMENT;
            continue;

        case S_COMMENT_END_BANG:
            if (t->pos >= t->len) {
                fc_ref_2->append( "--!", 3u);
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            c = t->src[t->pos];
            if (c == '-') {
                t->pos++;
                fc_ref_2->append( "--!", 3u);
                t->state = S_COMMENT_END_DASH;
                continue;
            }
            if (c == '>') {
                t->pos++;
                tok_emit_comment(t, out);
                t->state = S_DATA;
                return 1;
            }
            fc_ref_2->append( "--!", 3u);
            t->state = S_COMMENT;
            continue;

        case S_DOCTYPE:
            while (t->pos < t->len && tok_is_ws(t->src[t->pos]))
                t->pos++;
            t->state = S_BEFORE_DOCTYPE_NAME;
            continue;

        case S_BEFORE_DOCTYPE_NAME:
            if (t->pos >= t->len) {
                t->state = S_DATA;
                out->type = FC_HTOK_DOCTYPE;
                out->has_name = 0;
                out->force_quirks = 1;
                return 1;
            }
            c = t->src[t->pos];
            if (tok_is_ws(c)) {
                t->pos++;
                continue;
            }
            if (c == '>') {
                t->pos++;
                t->state = S_DATA;
                out->type = FC_HTOK_DOCTYPE;
                out->has_name = 0;
                out->force_quirks = 1;
                return 1;
            }
            t->name.len = 0u;
            t->state = S_DOCTYPE_NAME;
            continue;

        case S_DOCTYPE_NAME:
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (tok_is_ws(c)) {
                    t->pos++;
                    t->state = S_AFTER_DOCTYPE_NAME;
                    break;
                }
                if (c == '>') {
                    t->pos++;
                    out->type = FC_HTOK_DOCTYPE;
                    out->has_name = t->name.len > 0u;
                    out->force_quirks = !(t->name.len == 4u && memcmp(t->name.data, "html", 4u) == 0);
                    out->name = fc_ref_3->cstr();
                    out->name_len = t->name.len;
                    t->name.data = (char *)0;
                    t->name.len = 0u;
                    t->name.cap = 0u;
                    t->state = S_DATA;
                    return 1;
                }
                t->pos++;
                fc_ref_3->lower_append( c);
            }
            if (t->pos >= t->len) {
                out->type = FC_HTOK_DOCTYPE;
                out->has_name = t->name.len > 0u;
                out->force_quirks = 1;
                out->name = fc_ref_3->cstr();
                out->name_len = t->name.len;
                t->name.data = (char *)0;
                t->name.len = 0u;
                t->name.cap = 0u;
                t->state = S_DATA;
                return 1;
            }
            continue;

        case S_AFTER_DOCTYPE_NAME: {
            unsigned char quote = 0u;
            while (t->pos < t->len) {
                c = t->src[t->pos];
                if (quote != 0u) {
                    if (c == quote)
                        quote = 0u;
                    t->pos++;
                    continue;
                }
                if (c == '"' || c == '\'') {
                    quote = c;
                    t->pos++;
                    continue;
                }
                if (c == '>') {
                    t->pos++;
                    out->type = FC_HTOK_DOCTYPE;
                    out->has_name = t->name.len > 0u;
                    out->force_quirks = !(t->name.len == 4u && memcmp(t->name.data, "html", 4u) == 0);
                    out->name = fc_ref_3->cstr();
                    out->name_len = t->name.len;
                    t->name.data = (char *)0;
                    t->name.len = 0u;
                    t->name.cap = 0u;
                    t->state = S_DATA;
                    return 1;
                }
                t->pos++;
            }
            out->type = FC_HTOK_DOCTYPE;
            out->has_name = t->name.len > 0u;
            out->force_quirks = 1;
            out->name = fc_ref_3->cstr();
            out->name_len = t->name.len;
            t->name.data = (char *)0;
            t->name.len = 0u;
            t->name.cap = 0u;
            t->state = S_DATA;
            return 1;
        }

        default:
            t->eof_emitted = 1;
            out->type = FC_HTOK_EOF;
            return 1;
        }
    }
}
