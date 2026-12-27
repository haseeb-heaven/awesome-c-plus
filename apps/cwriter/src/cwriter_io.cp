/*
 * cwriter_io.cp — document formats for cwriter: the native .cwd JSON schema,
 * Markdown/HTML importers and Markdown/HTML/RTF/plain-text exporters.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "cwriter.h"

typedef struct {
    char *data;
    int len;
    int cap;
} Buf;

static int b_reserve(Buf *b, int extra) {
    int need = b->len + extra + 1;
    if (need <= b->cap) return 1;
    int cap = b->cap > 0 ? b->cap : 64;
    while (cap < need) cap *= 2;
    char *p = (char *)cw_mem_alloc((size_t)cap);
    if (p == NULL) return 0;
    if (b->data != NULL) {
        memcpy(p, b->data, (size_t)b->len + 1);
        cw_mem_free(b->data);
    }
    b->data = p;
    b->cap = cap;
    return 1;
}

static void b_putn(Buf *b, const char *s, int n) {
    if (n <= 0) return;
    if (!b_reserve(b, n)) return;
    memcpy(b->data + b->len, s, (size_t)n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void b_puts(Buf *b, const char *s) {
    if (s == NULL) return;
    b_putn(b, s, (int)strlen(s));
}

static void b_putc(Buf *b, char c) {
    if (!b_reserve(b, 1)) return;
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void b_putint(Buf *b, long long v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%lld", v);
    if (n > 0) b_putn(b, tmp, n);
}

static char *b_take(Buf *b) {
    if (b->data == NULL) {
        char *e = (char *)cw_mem_alloc(1);
        if (e != NULL) e[0] = '\0';
        return e;
    }
    char *out = b->data;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return out;
}

static void b_free(Buf *b) {
    cw_mem_free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static int ci_eqn(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    }
    return 1;
}

/* ================= native .cwd format (JSON) ================= */

static void js_str(Buf *b, const char *s, int n) {
    b_putc(b, '"');
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': b_puts(b, "\\\""); break;
            case '\\': b_puts(b, "\\\\"); break;
            case '\n': b_puts(b, "\\n"); break;
            case '\r': b_puts(b, "\\r"); break;
            case '\t': b_puts(b, "\\t"); break;
            default:
                if (c < 0x20) {
                    char tmp[8];
                    snprintf(tmp, sizeof(tmp), "\\u%04x", c);
                    b_puts(b, tmp);
                } else {
                    b_putc(b, (char)c);
                }
        }
    }
    b_putc(b, '"');
}

static void emit_spans_json(Buf *b, const CwText *t) {
    b_putc(b, '[');
    int i = 0;
    int first = 1;
    while (i < t->len) {
        int j = i;
        unsigned char st = t->style[i];
        while (j < t->len && t->style[j] == st) j++;
        if (!first) b_putc(b, ',');
        first = 0;
        b_puts(b, "{\"text\":");
        js_str(b, t->text + i, j - i);
        b_puts(b, ",\"style\":\"");
        if (st & CW_STYLE_BOLD) b_putc(b, 'b');
        if (st & CW_STYLE_ITALIC) b_putc(b, 'i');
        if (st & CW_STYLE_UNDERLINE) b_putc(b, 'u');
        b_puts(b, "\"}");
        i = j;
    }
    b_putc(b, ']');
}

static const char *align_name(int a) {
    if (a == CW_ALIGN_CENTER) return "center";
    if (a == CW_ALIGN_RIGHT) return "right";
    return "left";
}

char *cw_doc_to_cwd(const CwDoc *d) {
    Buf b = {0};
    b_puts(&b, "{\"format\":\"cwriter-document\",\"version\":1,\"blocks\":[\n");
    for (int bi = 0; bi < d->nblocks; bi++) {
        const CwBlock *blk = &d->blocks[bi];
        if (bi > 0) b_puts(&b, ",\n");
        b_puts(&b, "{\"type\":\"");
        const char *type = "paragraph";
        if (blk->kind == CW_KIND_HEADING) type = "heading";
        else if (blk->kind == CW_KIND_BULLET) type = "bullet";
        else if (blk->kind == CW_KIND_NUMBERED) type = "numbered";
        else if (blk->kind == CW_KIND_TABLE) type = "table";
        else if (blk->kind == CW_KIND_IMAGE) type = "image";
        b_puts(&b, type);
        b_puts(&b, "\",\"align\":\"");
        b_puts(&b, align_name(blk->align));
        b_putc(&b, '"');
        if (blk->kind == CW_KIND_HEADING) {
            b_puts(&b, ",\"level\":");
            b_putint(&b, blk->level);
            b_puts(&b, ",\"spans\":");
            emit_spans_json(&b, &blk->text);
        } else if (blk->kind == CW_KIND_TABLE) {
            b_puts(&b, ",\"cols\":");
            b_putint(&b, blk->cols);
            b_puts(&b, ",\"rows\":");
            b_putint(&b, blk->rows);
            b_puts(&b, ",\"cells\":[");
            for (int r = 0; r < blk->rows; r++) {
                for (int c = 0; c < blk->cols; c++) {
                    int idx = r * blk->cols + c;
                    if (idx > 0) b_putc(&b, ',');
                    emit_spans_json(&b, &blk->cells[idx]);
                }
            }
            b_putc(&b, ']');
        } else if (blk->kind == CW_KIND_IMAGE) {
            b_puts(&b, ",\"src\":");
            js_str(&b, blk->src != NULL ? blk->src : "", blk->src != NULL ? (int)strlen(blk->src) : 0);
            b_puts(&b, ",\"width\":");
            b_putint(&b, blk->img_width);
        } else {
            b_puts(&b, ",\"spans\":");
            emit_spans_json(&b, &blk->text);
        }
        b_putc(&b, '}');
    }
    b_puts(&b, "\n]}\n");
    return b_take(&b);
}

typedef struct {
    const char *s;
    int n;
    int p;
    char *err;
    int errsz;
} Jp;

static int jp_err(Jp *j, const char *msg) {
    if (j->err != NULL && j->err[0] == '\0') {
        int line = 1;
        int lim = j->p < j->n ? j->p : j->n;
        for (int i = 0; i < lim; i++) {
            if (j->s[i] == '\n') line++;
        }
        snprintf(j->err, (size_t)j->errsz, "parse error at line %d: %s", line, msg);
    }
    return 0;
}

static void jp_ws(Jp *j) {
    while (j->p < j->n) {
        char c = j->s[j->p];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') j->p++;
        else break;
    }
}

static int jp_peek(Jp *j) {
    jp_ws(j);
    return j->p < j->n ? (unsigned char)j->s[j->p] : -1;
}

static int jp_string(Jp *j, Buf *out) {
    jp_ws(j);
    if (j->p >= j->n || j->s[j->p] != '"') return jp_err(j, "expected string");
    j->p++;
    while (j->p < j->n && j->s[j->p] != '"') {
        char c = j->s[j->p++];
        if (c == '\\') {
            if (j->p >= j->n) return jp_err(j, "unterminated escape");
            char e = j->s[j->p++];
            if (e == 'n') b_putc(out, '\n');
            else if (e == 't') b_putc(out, '\t');
            else if (e == 'r') b_putc(out, '\r');
            else if (e == 'b') b_putc(out, '\b');
            else if (e == 'f') b_putc(out, '\f');
            else if (e == 'u') {
                if (j->p + 4 > j->n) return jp_err(j, "bad unicode escape");
                int code = 0;
                for (int k = 0; k < 4; k++) {
                    char h = j->s[j->p++];
                    int d = 0;
                    if (h >= '0' && h <= '9') d = h - '0';
                    else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                    else return jp_err(j, "bad unicode escape");
                    code = code * 16 + d;
                }
                if (code < 0x80) {
                    b_putc(out, (char)code);
                } else if (code < 0x800) {
                    b_putc(out, (char)(0xC0 | (code >> 6)));
                    b_putc(out, (char)(0x80 | (code & 0x3F)));
                } else {
                    b_putc(out, (char)(0xE0 | (code >> 12)));
                    b_putc(out, (char)(0x80 | ((code >> 6) & 0x3F)));
                    b_putc(out, (char)(0x80 | (code & 0x3F)));
                }
            } else if (e == '"' || e == '\\' || e == '/') {
                b_putc(out, e);
            } else {
                return jp_err(j, "bad escape sequence");
            }
        } else if ((unsigned char)c < 0x20) {
            return jp_err(j, "control character in string");
        } else {
            b_putc(out, c);
        }
    }
    if (j->p >= j->n) return jp_err(j, "unterminated string");
    j->p++;
    return 1;
}

static int jp_int(Jp *j, long *out) {
    jp_ws(j);
    int start = j->p;
    if (j->p < j->n && (j->s[j->p] == '-' || j->s[j->p] == '+')) j->p++;
    int digits = 0;
    while (j->p < j->n && j->s[j->p] >= '0' && j->s[j->p] <= '9') {
        j->p++;
        digits++;
    }
    if (digits == 0) {
        j->p = start;
        return jp_err(j, "expected number");
    }
    char tmp[32];
    int len = j->p - start;
    if (len > 31) len = 31;
    memcpy(tmp, j->s + start, (size_t)len);
    tmp[len] = '\0';
    *out = (long)atol(tmp);
    return 1;
}

static int jp_skip(Jp *j);

static int jp_skip_string(Jp *j) {
    Buf tmp = {0};
    int ok = jp_string(j, &tmp);
    b_free(&tmp);
    return ok;
}

static int jp_skip(Jp *j) {
    int c = jp_peek(j);
    if (c < 0) return jp_err(j, "unexpected end of input");
    if (c == '"') return jp_skip_string(j);
    if (c == '{') {
        j->p++;
        if (jp_peek(j) == '}') {
            j->p++;
            return 1;
        }
        for (;;) {
            if (!jp_skip_string(j)) return 0;
            if (jp_peek(j) != ':') return jp_err(j, "expected :");
            j->p++;
            if (!jp_skip(j)) return 0;
            int n = jp_peek(j);
            if (n == ',') {
                j->p++;
                continue;
            }
            if (n == '}') {
                j->p++;
                return 1;
            }
            return jp_err(j, "expected , or }");
        }
    }
    if (c == '[') {
        j->p++;
        if (jp_peek(j) == ']') {
            j->p++;
            return 1;
        }
        for (;;) {
            if (!jp_skip(j)) return 0;
            int n = jp_peek(j);
            if (n == ',') {
                j->p++;
                continue;
            }
            if (n == ']') {
                j->p++;
                return 1;
            }
            return jp_err(j, "expected , or ]");
        }
    }
    if (c == 't' && j->p + 4 <= j->n && memcmp(j->s + j->p, "true", 4) == 0) {
        j->p += 4;
        return 1;
    }
    if (c == 'f' && j->p + 5 <= j->n && memcmp(j->s + j->p, "false", 5) == 0) {
        j->p += 5;
        return 1;
    }
    if (c == 'n' && j->p + 4 <= j->n && memcmp(j->s + j->p, "null", 4) == 0) {
        j->p += 4;
        return 1;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        j->p++;
        while (j->p < j->n) {
            char d = j->s[j->p];
            if ((d >= '0' && d <= '9') || d == '.' || d == 'e' || d == 'E' || d == '+' || d == '-') j->p++;
            else break;
        }
        return 1;
    }
    return jp_err(j, "unexpected character");
}

static int jp_spans(Jp *j, CwText *t) {
    if (jp_peek(j) != '[') return jp_err(j, "expected [ for spans");
    j->p++;
    if (jp_peek(j) == ']') {
        j->p++;
        return 1;
    }
    for (;;) {
        if (jp_peek(j) != '{') return jp_err(j, "expected span object");
        j->p++;
        Buf tmp = {0};
        unsigned char st = 0;
        if (jp_peek(j) == '}') {
            j->p++;
        } else {
            for (;;) {
                Buf key = {0};
                if (!jp_string(j, &key)) {
                    b_free(&key);
                    b_free(&tmp);
                    return 0;
                }
                if (jp_peek(j) != ':') {
                    b_free(&key);
                    b_free(&tmp);
                    return jp_err(j, "expected : in span");
                }
                j->p++;
                int ok = 1;
                if (key.data != NULL && strcmp(key.data, "text") == 0) {
                    ok = jp_string(j, &tmp);
                } else if (key.data != NULL && strcmp(key.data, "style") == 0) {
                    Buf sv = {0};
                    ok = jp_string(j, &sv);
                    if (ok) {
                        st = 0;
                        for (int k = 0; k < sv.len; k++) {
                            char sc = sv.data[k];
                            if (sc == 'b') st |= CW_STYLE_BOLD;
                            else if (sc == 'i') st |= CW_STYLE_ITALIC;
                            else if (sc == 'u') st |= CW_STYLE_UNDERLINE;
                        }
                    }
                    b_free(&sv);
                } else {
                    ok = jp_skip(j);
                }
                b_free(&key);
                if (!ok) {
                    b_free(&tmp);
                    return 0;
                }
                int c = jp_peek(j);
                if (c == ',') {
                    j->p++;
                    continue;
                }
                if (c == '}') {
                    j->p++;
                    break;
                }
                b_free(&tmp);
                return jp_err(j, "expected , or } in span");
            }
        }
        cw_text_insert(t, t->len, tmp.data != NULL ? tmp.data : "", tmp.len, st);
        b_free(&tmp);
        int c = jp_peek(j);
        if (c == ',') {
            j->p++;
            continue;
        }
        if (c == ']') {
            j->p++;
            break;
        }
        return jp_err(j, "expected , or ] in spans");
    }
    return 1;
}

static int align_from_name(const char *s) {
    if (s == NULL) return CW_ALIGN_LEFT;
    if (strcmp(s, "center") == 0) return CW_ALIGN_CENTER;
    if (strcmp(s, "right") == 0) return CW_ALIGN_RIGHT;
    return CW_ALIGN_LEFT;
}

static int jp_block(Jp *j, CwDoc *nd) {
    if (jp_peek(j) != '{') return jp_err(j, "expected block object");
    j->p++;
    char type[32];
    type[0] = '\0';
    int level = 0;
    int align = CW_ALIGN_LEFT;
    int cols = 1;
    int width = 0;
    Buf imgsrc = {0};
    CwText ttext;
    cw_text_init(&ttext);
    CwText *tcells = (CwText *)cw_mem_alloc(8 * sizeof(CwText));
    if (tcells != NULL) memset(tcells, 0, 8 * sizeof(CwText));
    int ncells = 0;
    int ccap = tcells != NULL ? 8 : 0;
    int ok = 1;
    if (jp_peek(j) == '}') {
        j->p++;
    } else {
        for (;;) {
            Buf key = {0};
            if (!jp_string(j, &key)) {
                b_free(&key);
                ok = 0;
                break;
            }
            if (jp_peek(j) != ':') {
                b_free(&key);
                ok = jp_err(j, "expected : in block");
                break;
            }
            j->p++;
            int kk = 0;
            if (key.data != NULL && strcmp(key.data, "type") == 0) {
                Buf tv = {0};
                ok = jp_string(j, &tv);
                if (ok) {
                    int cp = tv.len < 31 ? tv.len : 31;
                    if (cp > 0) memcpy(type, tv.data, (size_t)cp);
                    type[cp] = '\0';
                }
                b_free(&tv);
            } else if (key.data != NULL && strcmp(key.data, "level") == 0) {
                long v = 0;
                ok = jp_int(j, &v);
                level = (int)v;
            } else if (key.data != NULL && strcmp(key.data, "align") == 0) {
                Buf av = {0};
                ok = jp_string(j, &av);
                if (ok) align = align_from_name(av.data);
                b_free(&av);
            } else if (key.data != NULL && strcmp(key.data, "spans") == 0) {
                ok = jp_spans(j, &ttext);
            } else if (key.data != NULL && strcmp(key.data, "src") == 0) {
                ok = jp_string(j, &imgsrc);
            } else if (key.data != NULL && strcmp(key.data, "width") == 0) {
                long v = 0;
                ok = jp_int(j, &v);
                width = (int)v;
            } else if (key.data != NULL && strcmp(key.data, "cols") == 0) {
                long v = 0;
                ok = jp_int(j, &v);
                cols = (int)v;
            } else if (key.data != NULL && strcmp(key.data, "cells") == 0) {
                if (jp_peek(j) != '[') {
                    ok = jp_err(j, "expected [ for cells");
                } else {
                    j->p++;
                    if (jp_peek(j) == ']') {
                        j->p++;
                    } else {
                        for (;;) {
                            if (ncells + 1 > ccap) {
                                int ncap = ccap > 0 ? ccap * 2 : 8;
                                CwText *na = (CwText *)cw_mem_alloc((size_t)ncap * sizeof(CwText));
                                if (na == NULL) {
                                    ok = 0;
                                    break;
                                }
                                if (tcells != NULL) {
                                    memcpy(na, tcells, (size_t)ncells * sizeof(CwText));
                                    cw_mem_free(tcells);
                                }
                                tcells = na;
                                ccap = ncap;
                            }
                            if (ccap == 0) {
                                ok = 0;
                                break;
                            }
                            cw_text_init(&tcells[ncells]);
                            ok = jp_spans(j, &tcells[ncells]);
                            if (!ok) break;
                            ncells++;
                            int c = jp_peek(j);
                            if (c == ',') {
                                j->p++;
                                continue;
                            }
                            if (c == ']') {
                                j->p++;
                                break;
                            }
                            ok = jp_err(j, "expected , or ] in cells");
                            break;
                        }
                    }
                }
            } else {
                ok = jp_skip(j);
            }
            b_free(&key);
            (void)kk;
            if (!ok) break;
            int c = jp_peek(j);
            if (c == ',') {
                j->p++;
                continue;
            }
            if (c == '}') {
                j->p++;
                break;
            }
            ok = jp_err(j, "expected , or } in block");
            break;
        }
    }
    if (ok) {
        int kind = -1;
        if (strcmp(type, "paragraph") == 0) kind = CW_KIND_PARA;
        else if (strcmp(type, "heading") == 0) kind = CW_KIND_HEADING;
        else if (strcmp(type, "bullet") == 0) kind = CW_KIND_BULLET;
        else if (strcmp(type, "numbered") == 0) kind = CW_KIND_NUMBERED;
        else if (strcmp(type, "table") == 0) kind = CW_KIND_TABLE;
        else if (strcmp(type, "image") == 0) kind = CW_KIND_IMAGE;
        else if (type[0] == '\0') ok = jp_err(j, "block is missing its type");
        else ok = jp_err(j, "unknown block type");
        if (ok) {
            CwBlock *b = cw_block_new(nd, -1, kind);
            if (b == NULL) {
                ok = 0;
            } else {
                b->align = align;
                if (kind == CW_KIND_HEADING) {
                    if (level < 1) level = 1;
                    if (level > 4) level = 4;
                    b->level = level;
                }
                if (kind == CW_KIND_TABLE) {
                    if (cols < 1) cols = 1;
                    if (cols > 6) cols = 6;
                    int rows = ncells / cols;
                    if (rows * cols < ncells) rows++;
                    if (rows < 1) rows = 1;
                    if (!cw_block_ensure_cells(nd, nd->nblocks - 1, rows, cols)) {
                        ok = 0;
                    } else {
                        b = &nd->blocks[nd->nblocks - 1];
                        for (int i = 0; i < ncells && i < rows * cols; i++) {
                            b->cells[i].text = tcells[i].text;
                            b->cells[i].style = tcells[i].style;
                            b->cells[i].len = tcells[i].len;
                            b->cells[i].cap = tcells[i].cap;
                            tcells[i].text = NULL;
                            tcells[i].style = NULL;
                            tcells[i].len = 0;
                            tcells[i].cap = 0;
                        }
                    }
                } else if (kind == CW_KIND_IMAGE) {
                    size_t sl = imgsrc.data != NULL ? strlen(imgsrc.data) : 0;
                    b->src = (char *)cw_mem_alloc(sl + 1);
                    if (b->src != NULL && imgsrc.data != NULL) memcpy(b->src, imgsrc.data, sl + 1);
                    b->img_width = width;
                    if (b->align == CW_ALIGN_LEFT) b->align = CW_ALIGN_CENTER;
                    if (imgsrc.data == NULL || imgsrc.len == 0) ok = jp_err(j, "image block needs src");
                } else {
                    cw_text_free(&b->text);
                    b->text = ttext;
                    ttext.text = NULL;
                    ttext.style = NULL;
                    ttext.len = 0;
                    ttext.cap = 0;
                }
            }
        }
    }
    for (int i = 0; i < ncells && tcells != NULL; i++) cw_text_free(&tcells[i]);
    cw_mem_free(tcells);
    cw_text_free(&ttext);
    b_free(&imgsrc);
    return ok;
}

static int jp_doc(Jp *j, CwDoc *nd) {
    if (jp_peek(j) != '{') return jp_err(j, "expected { at start of document");
    j->p++;
    int seen_blocks = 0;
    if (jp_peek(j) == '}') {
        j->p++;
        return jp_err(j, "document has no blocks array");
    }
    for (;;) {
        Buf key = {0};
        if (!jp_string(j, &key)) {
            b_free(&key);
            return 0;
        }
        if (jp_peek(j) != ':') {
            b_free(&key);
            return jp_err(j, "expected : after key");
        }
        j->p++;
        int ok = 1;
        if (key.data != NULL && strcmp(key.data, "format") == 0) {
            Buf fv = {0};
            ok = jp_string(j, &fv);
            if (ok && (fv.data == NULL || strcmp(fv.data, "cwriter-document") != 0)) {
                ok = jp_err(j, "not a cwriter document (format field mismatch)");
            }
            b_free(&fv);
        } else if (key.data != NULL && strcmp(key.data, "version") == 0) {
            long v = 0;
            ok = jp_int(j, &v);
            if (ok && v != 1) ok = jp_err(j, "unsupported document version");
        } else if (key.data != NULL && strcmp(key.data, "blocks") == 0) {
            seen_blocks = 1;
            if (jp_peek(j) != '[') {
                ok = jp_err(j, "expected [ for blocks");
            } else {
                j->p++;
                if (jp_peek(j) == ']') {
                    j->p++;
                } else {
                    for (;;) {
                        ok = jp_block(j, nd);
                        if (!ok) break;
                        int c = jp_peek(j);
                        if (c == ',') {
                            j->p++;
                            continue;
                        }
                        if (c == ']') {
                            j->p++;
                            break;
                        }
                        ok = jp_err(j, "expected , or ] in blocks");
                        break;
                    }
                }
            }
        } else {
            ok = jp_skip(j);
        }
        b_free(&key);
        if (!ok) return 0;
        int c = jp_peek(j);
        if (c == ',') {
            j->p++;
            continue;
        }
        if (c == '}') {
            j->p++;
            break;
        }
        return jp_err(j, "expected , or } in document");
    }
    if (!seen_blocks) return jp_err(j, "document has no blocks array");
    return 1;
}

int cw_doc_from_cwd(CwDoc *d, const char *json, char *err, int errsz) {
    if (err != NULL && errsz > 0) err[0] = '\0';
    if (json == NULL) return 0;
    Jp j;
    j.s = json;
    j.n = (int)strlen(json);
    j.p = 0;
    j.err = err;
    j.errsz = errsz;
    CwDoc nd;
    memset(&nd, 0, sizeof(nd));
    int ok = jp_doc(&j, &nd);
    if (ok) {
        jp_ws(&j);
        if (j.p != j.n) ok = jp_err(&j, "trailing characters after document");
    }
    if (!ok) {
        cw_doc_clear(&nd);
        return 0;
    }
    if (nd.nblocks == 0) {
        CwBlock *b = cw_block_new(&nd, -1, CW_KIND_PARA);
        if (b == NULL) {
            cw_doc_clear(&nd);
            return 0;
        }
    }
    cw_doc_clear(d);
    d->blocks = nd.blocks;
    d->nblocks = nd.nblocks;
    d->cap = nd.cap;
    d->dirty = 1;
    return 1;
}

/* ================= Markdown import ================= */

static void md_inline_emit(CwText *t, const char *s, int n, unsigned char flags) {
    int i = 0;
    while (i < n) {
        char c = s[i];
        if (c == '\\' && i + 1 < n) {
            cw_text_insert(t, t->len, s + i + 1, 1, flags);
            i += 2;
            continue;
        }
        if (c == '`') {
            int k = i + 1;
            while (k < n && s[k] != '`') k++;
            if (k < n) {
                cw_text_insert(t, t->len, s + i + 1, k - i - 1, flags);
                i = k + 1;
                continue;
            }
        }
        if (c == '*' && i + 1 < n && s[i + 1] == '*') {
            int k = i + 2;
            int close = -1;
            while (k + 1 < n) {
                if (s[k] == '*' && s[k + 1] == '*') {
                    close = k;
                    break;
                }
                k++;
            }
            if (close > i + 2) {
                md_inline_emit(t, s + i + 2, close - i - 2, flags | CW_STYLE_BOLD);
                i = close + 2;
                continue;
            }
        }
        if (c == '*') {
            int k = i + 1;
            int close = -1;
            while (k < n) {
                if (s[k] == '*') {
                    close = k;
                    break;
                }
                k++;
            }
            if (close > i + 1) {
                md_inline_emit(t, s + i + 1, close - i - 1, flags | CW_STYLE_ITALIC);
                i = close + 1;
                continue;
            }
        }
        if (c == '_' && i + 1 < n && s[i + 1] == '_') {
            int prev_alnum = i > 0 && isalnum((unsigned char)s[i - 1]);
            if (!prev_alnum) {
                int k = i + 2;
                int close = -1;
                while (k + 1 < n) {
                    if (s[k] == '_' && s[k + 1] == '_') {
                        close = k;
                        break;
                    }
                    k++;
                }
                if (close > i + 2) {
                    md_inline_emit(t, s + i + 2, close - i - 2, flags | CW_STYLE_BOLD);
                    i = close + 2;
                    continue;
                }
            }
        }
        if (c == '_') {
            int prev_alnum = i > 0 && isalnum((unsigned char)s[i - 1]);
            int next_alnum = i + 1 < n && isalnum((unsigned char)s[i + 1]);
            if (!(prev_alnum && next_alnum)) {
                int k = i + 1;
                int close = -1;
                while (k < n) {
                    if (s[k] == '_' && !(k + 1 < n && isalnum((unsigned char)s[k + 1]))) {
                        close = k;
                        break;
                    }
                    k++;
                }
                if (close > i + 1) {
                    md_inline_emit(t, s + i + 1, close - i - 1, flags | CW_STYLE_ITALIC);
                    i = close + 1;
                    continue;
                }
            }
        }
        if (c == '<' && i + 3 < n && s[i + 1] == 'u' && s[i + 2] == '>') {
            int k = i + 3;
            int close = -1;
            while (k + 4 <= n) {
                if (s[k] == '<' && s[k + 1] == '/' && s[k + 2] == 'u' && s[k + 3] == '>') {
                    close = k;
                    break;
                }
                k++;
            }
            if (close >= 0) {
                md_inline_emit(t, s + i + 3, close - i - 3, flags | CW_STYLE_UNDERLINE);
                i = close + 4;
                continue;
            }
        }
        if (c == '[') {
            int k = i + 1;
            while (k < n && s[k] != ']') k++;
            if (k + 1 < n && s[k] == ']' && s[k + 1] == '(') {
                int e = k + 2;
                while (e < n && s[e] != ')') e++;
                if (e < n) {
                    md_inline_emit(t, s + i + 1, k - i - 1, flags);
                    i = e + 1;
                    continue;
                }
            }
        }
        cw_text_insert(t, t->len, s + i, 1, flags);
        i++;
    }
}

static void slice_trim(const char *s, int *a, int *b) {
    int x = *a;
    int y = *b;
    while (x < y && isspace((unsigned char)s[x])) x++;
    while (y > x && isspace((unsigned char)s[y - 1])) y--;
    *a = x;
    *b = y;
}

static int md_heading(const char *line, int len, int *off) {
    int i = 0;
    while (i < len && line[i] == '#') i++;
    if (i >= 1 && i <= 4 && i < len && line[i] == ' ') {
        int a = i + 1;
        int b = len;
        slice_trim(line, &a, &b);
        *off = a;
        return i;
    }
    return 0;
}

static int md_list_marker(const char *line, int len, int *off, int *ordered) {
    int i = 0;
    while (i < len && line[i] == ' ') i++;
    if (i >= len) return 0;
    if ((line[i] == '-' || line[i] == '*' || line[i] == '+') && i + 1 < len && line[i + 1] == ' ') {
        *off = i + 2;
        *ordered = 0;
        return 1;
    }
    int d = i;
    while (d < len && isdigit((unsigned char)line[d])) d++;
    if (d > i && d + 1 < len && (line[d] == '.' || line[d] == ')') && line[d + 1] == ' ') {
        *off = d + 2;
        *ordered = 1;
        return 1;
    }
    return 0;
}

static int md_is_hr(const char *line, int len) {
    int a = 0;
    int b = len;
    slice_trim(line, &a, &b);
    if (b - a < 3) return 0;
    char c0 = line[a];
    if (c0 != '-' && c0 != '*' && c0 != '_') return 0;
    for (int i = a; i < b; i++) {
        if (line[i] == ' ') continue;
        if (line[i] != c0) return 0;
    }
    return 1;
}

static int md_split_row(const char *line, int len, int *starts, int *lens, int maxcols) {
    int i = 0;
    while (i < len && line[i] == ' ') i++;
    if (i < len && line[i] == '|') i++;
    int count = 0;
    int seg_start = i;
    while (i <= len && count < maxcols) {
        if (i == len || line[i] == '|') {
            int a = seg_start;
            int b = i;
            slice_trim(line, &a, &b);
            if (i == len && a == b && count > 0) break;
            starts[count] = a;
            lens[count] = b - a;
            count++;
            seg_start = i + 1;
        }
        i++;
    }
    return count;
}

static int md_is_table_sep(const char *line, int len) {
    int a = 0;
    int b = len;
    slice_trim(line, &a, &b);
    if (a >= b || line[a] != '|') return 0;
    int has_dash = 0;
    for (int i = a; i < b; i++) {
        char c = line[i];
        if (c == '-') has_dash = 1;
        else if (c != '|' && c != ':' && c != ' ') return 0;
    }
    return has_dash;
}

/* Parses "![alt](src =width)" into src and width; returns 1 on success. */
static int md_image_line(const char *line, int len, Buf *src, int *width) {
    int a = 0;
    int b = len;
    slice_trim(line, &a, &b);
    if (b - a < 5) return 0;
    if (line[a] != '!' || line[a + 1] != '[') return 0;
    int i = a + 2;
    while (i < b && line[i] != ']') i++;
    if (i + 1 >= b || line[i + 1] != '(') return 0;
    int s = i + 2;
    int e = s;
    while (e < b && line[e] != ')') e++;
    if (e >= b) return 0;
    int ta = s;
    int tb = e;
    slice_trim(line, &ta, &tb);
    int w = 0;
    int end = tb;
    for (int k = tb - 1; k > ta; k--) {
        if (line[k] == '=') {
            int da = k + 1;
            int db = tb;
            slice_trim(line, &da, &db);
            int val = 0;
            int ok = db > da;
            for (int q = da; q < db; q++) {
                if (line[q] < '0' || line[q] > '9') ok = 0;
                else val = val * 10 + (line[q] - '0');
            }
            if (ok) {
                w = val;
                end = k;
                int c = end - 1;
                while (c >= ta && line[c] == ' ') c--;
                end = c + 1;
            }
            break;
        }
    }
    b_putn(src, line + ta, end - ta);
    *width = w;
    return 1;
}

int cw_doc_import_markdown(CwDoc *d, const char *src) {
    if (src == NULL) return 0;
    cw_doc_clear(d);
    int n = (int)strlen(src);
    char *linebuf = (char *)cw_mem_alloc((size_t)n + 1);
    if (linebuf == NULL) return 0;
    int i = 0;
    int last_block = -1;
    int para_open = 0;
    int list_cont = 0;
    while (i < n) {
        int j = i;
        while (j < n && src[j] != '\n') j++;
        int len = j - i;
        if (len > 0 && src[i + len - 1] == '\r') len--;
        for (int q = 0; q < len; q++) linebuf[q] = src[i + q];
        linebuf[len] = '\0';
        int line_off_unused = i;
        (void)line_off_unused;
        const char *line = linebuf;
        int a = 0;
        int b = len;
        slice_trim(line, &a, &b);
        if (a >= b) {
            para_open = 0;
            list_cont = 0;
            i = j + 1;
            continue;
        }
        int off = 0;
        int hl = md_heading(line + a, b - a, &off);
        if (hl > 0) {
            CwBlock *blk = cw_block_new(d, -1, CW_KIND_HEADING);
            if (blk != NULL) {
                blk->level = hl;
                md_inline_emit(&blk->text, line + a + off, b - a - off, 0);
            }
            last_block = d->nblocks - 1;
            para_open = 0;
            list_cont = 0;
            i = j + 1;
            continue;
        }
        if (md_is_hr(line + a, b - a)) {
            para_open = 0;
            list_cont = 0;
            i = j + 1;
            continue;
        }
        /* table */
        if (line[a] == '|' && j + 1 < n) {
            int k = j + 1;
            int ke = k;
            while (ke < n && src[ke] != '\n') ke++;
            int klen = ke - k;
            if (klen > 0 && src[k + klen - 1] == '\r') klen--;
            int sep_ok = 0;
            if (klen > 0 && klen < 512) {
                char sepbuf[512];
                for (int q = 0; q < klen; q++) sepbuf[q] = src[k + q];
                sepbuf[klen] = '\0';
                sep_ok = md_is_table_sep(sepbuf, klen);
            }
            if (sep_ok) {
                int starts[16];
                int lens[16];
                int cols = md_split_row(line + a, b - a, starts, lens, 6);
                if (cols > 0) {
                    CwBlock *tb = cw_block_new(d, -1, CW_KIND_TABLE);
                    int rows = 1;
                    /* count body rows first by scanning ahead */
                    int scan = ke + 1;
                    int row_starts[512];
                    int row_lens[512];
                    int nbody = 0;
                    while (scan < n && nbody < 512) {
                        int se = scan;
                        while (se < n && src[se] != '\n') se++;
                        int sl = se - scan;
                        if (sl > 0 && src[scan + sl - 1] == '\r') sl--;
                        int sa = 0;
                        int sb = sl;
                        while (sa < sb && isspace((unsigned char)src[scan + sa])) sa++;
                        while (sb > sa && isspace((unsigned char)src[scan + sb - 1])) sb--;
                        if (sa >= sb || src[scan + sa] != '|') break;
                        row_starts[nbody] = scan + sa;
                        row_lens[nbody] = sb - sa;
                        nbody++;
                        scan = se + 1;
                    }
                    rows += nbody;
                    if (tb != NULL && cw_block_ensure_cells(d, d->nblocks - 1, rows, cols)) {
                        tb = &d->blocks[d->nblocks - 1];
                        for (int c = 0; c < cols; c++) {
                            if (starts[c] < lens[c] + starts[c]) {
                                md_inline_emit(&tb->cells[c], line + a + starts[c], lens[c], 0);
                            }
                        }
                        for (int r = 0; r < nbody; r++) {
                            int rs[16];
                            int rl[16];
                            int rc = 0;
                            if (row_lens[r] < 512) {
                                char rowbuf[512];
                                for (int q = 0; q < row_lens[r]; q++) rowbuf[q] = src[row_starts[r] + q];
                                rowbuf[row_lens[r]] = '\0';
                                rc = md_split_row(rowbuf, row_lens[r], rs, rl, 6);
                                for (int c = 0; c < cols && c < rc; c++) {
                                    if (rs[c] < 0 || rs[c] + rl[c] > row_lens[r]) continue;
                                    md_inline_emit(&tb->cells[(r + 1) * cols + c], rowbuf + rs[c], rl[c], 0);
                                }
                            }
                        }
                    }
                    last_block = d->nblocks - 1;
                    i = scan;
                    para_open = 0;
                    list_cont = 0;
                    continue;
                }
            }
        }
        /* centered paragraph line: <center>text</center> */
        if (b - a > 17 && ci_eqn(line + a, "<center>", 8) && ci_eqn(line + b - 9, "</center>", 9)) {
            CwBlock *pb = cw_block_new(d, -1, CW_KIND_PARA);
            if (pb != NULL) {
                pb->align = CW_ALIGN_CENTER;
                md_inline_emit(&pb->text, line + a + 8, b - a - 17, 0);
            }
            last_block = d->nblocks - 1;
            para_open = 0;
            list_cont = 0;
            i = j + 1;
            continue;
        }
        /* standalone image */
        Buf img = {0};
        int img_w = 0;
        if (md_image_line(line + a, b - a, &img, &img_w)) {
            int at = cw_doc_insert_image(d, -1, img.data != NULL ? img.data : "", img_w);
            (void)at;
            last_block = d->nblocks - 1;
            para_open = 0;
            list_cont = 0;
            b_free(&img);
            i = j + 1;
            continue;
        }
        b_free(&img);
        int loff = 0;
        int ordered = 0;
        if (md_list_marker(line + a, b - a, &loff, &ordered)) {
            CwBlock *lb = cw_block_new(d, -1, ordered ? CW_KIND_NUMBERED : CW_KIND_BULLET);
            if (lb != NULL) {
                md_inline_emit(&lb->text, line + a + loff, b - a - loff, 0);
            }
            last_block = d->nblocks - 1;
            list_cont = 1;
            para_open = 0;
            i = j + 1;
            continue;
        }
        if (list_cont && last_block >= 0 &&
            (d->blocks[last_block].kind == CW_KIND_BULLET || d->blocks[last_block].kind == CW_KIND_NUMBERED)) {
            cw_text_insert(&d->blocks[last_block].text, d->blocks[last_block].text.len, " ", 1, 0);
            md_inline_emit(&d->blocks[last_block].text, line + a, b - a, 0);
        } else if (para_open && last_block >= 0 && d->blocks[last_block].kind == CW_KIND_PARA) {
            cw_text_insert(&d->blocks[last_block].text, d->blocks[last_block].text.len, " ", 1, 0);
            md_inline_emit(&d->blocks[last_block].text, line + a, b - a, 0);
        } else {
            CwBlock *pb = cw_block_new(d, -1, CW_KIND_PARA);
            if (pb != NULL) md_inline_emit(&pb->text, line + a, b - a, 0);
            last_block = d->nblocks - 1;
            para_open = 1;
            list_cont = 0;
        }
        i = j + 1;
    }
    cw_mem_free(linebuf);
    if (d->nblocks == 0) {
        CwBlock *pb = cw_block_new(d, -1, CW_KIND_PARA);
        if (pb != NULL) pb->align = CW_ALIGN_LEFT;
    }
    d->dirty = 1;
    return 1;
}

/* ================= HTML import ================= */

static int html_attr(const char *attrs, int alen, const char *key, char *out, int outsz) {
    int klen = (int)strlen(key);
    int i = 0;
    out[0] = '\0';
    while (i + klen < alen) {
        if (ci_eqn(attrs + i, key, klen)) {
            int p = i + klen;
            int before_ok = (i == 0) || !isalnum((unsigned char)attrs[i - 1]);
            while (p < alen && isspace((unsigned char)attrs[p])) p++;
            if (before_ok && p < alen && attrs[p] == '=') {
                p++;
                while (p < alen && isspace((unsigned char)attrs[p])) p++;
                if (p < alen && (attrs[p] == '"' || attrs[p] == '\'')) {
                    char q = attrs[p];
                    p++;
                    int s = p;
                    while (p < alen && attrs[p] != q) p++;
                    int l = p - s;
                    if (l >= outsz) l = outsz - 1;
                    memcpy(out, attrs + s, (size_t)l);
                    out[l] = '\0';
                    return 1;
                }
                int s = p;
                while (p < alen && !isspace((unsigned char)attrs[p]) && attrs[p] != '>') p++;
                int l = p - s;
                if (l >= outsz) l = outsz - 1;
                memcpy(out, attrs + s, (size_t)l);
                out[l] = '\0';
                return 1;
            }
        }
        i++;
    }
    return 0;
}

static int html_align_of(const char *attrs, int alen) {
    char v[64];
    if (html_attr(attrs, alen, "align", v, (int)sizeof(v))) {
        if (strstr(v, "center") != NULL) return CW_ALIGN_CENTER;
        if (strstr(v, "right") != NULL) return CW_ALIGN_RIGHT;
        return CW_ALIGN_LEFT;
    }
    if (html_attr(attrs, alen, "style", v, (int)sizeof(v))) {
        if (strstr(v, "center") != NULL) return CW_ALIGN_CENTER;
        if (strstr(v, "right") != NULL) return CW_ALIGN_RIGHT;
    }
    return -1;
}

typedef struct {
    CwDoc *d;
    int cur_block;
    int cur_cell;
    int in_table;
    int table_block;
    int trow;
    int tcol;
    int tcols;
    int list_kind;
    int pending_align;
    unsigned char flags;
} HtmlState;

static void html_put(HtmlState *st, char c) {
    CwDoc *d = st->d;
    if (st->in_table && st->cur_cell >= 0 && st->table_block >= 0 && st->table_block < d->nblocks) {
        CwBlock *tb = &d->blocks[st->table_block];
        if (st->cur_cell < tb->rows * tb->cols) {
            cw_text_insert(&tb->cells[st->cur_cell], tb->cells[st->cur_cell].len, &c, 1, st->flags);
        }
        return;
    }
    if (st->cur_block >= 0 && st->cur_block < d->nblocks) {
        CwBlock *b = &d->blocks[st->cur_block];
        if (b->kind != CW_KIND_TABLE && b->kind != CW_KIND_IMAGE) {
            cw_text_insert(&b->text, b->text.len, &c, 1, st->flags);
        }
        return;
    }
    if (isspace((unsigned char)c)) return;
    int align = st->pending_align >= 0 ? st->pending_align : CW_ALIGN_LEFT;
    CwBlock *nb = cw_block_new(d, -1, CW_KIND_PARA);
    if (nb == NULL) return;
    nb->align = align;
    st->pending_align = -1;
    st->cur_block = d->nblocks - 1;
    cw_text_insert(&nb->text, 0, &c, 1, st->flags);
}

static void html_entity(HtmlState *st, const char *s, int n) {
    if (n <= 2) {
        html_put(st, '&');
        for (int i = 1; i < n; i++) html_put(st, s[i]);
        return;
    }
    if (s[1] == '#') {
        int code = 0;
        int ok = 1;
        int i = 2;
        int hex = 0;
        if (i < n && (s[i] == 'x' || s[i] == 'X')) {
            hex = 1;
            i++;
        }
        if (i >= n) ok = 0;
        for (; i < n; i++) {
            char c = s[i];
            int digit = -1;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (hex && c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (hex && c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else ok = 0;
            if (digit < 0) {
                ok = 0;
                break;
            }
            code = code * (hex ? 16 : 10) + digit;
        }
        if (ok && code > 0 && code < 128) html_put(st, (char)code);
        else html_put(st, '?');
        return;
    }
    if (ci_eqn(s, "&amp", 4)) html_put(st, '&');
    else if (ci_eqn(s, "&lt", 3)) html_put(st, '<');
    else if (ci_eqn(s, "&gt", 3)) html_put(st, '>');
    else if (ci_eqn(s, "&quot", 5)) html_put(st, '"');
    else if (ci_eqn(s, "&apos", 5)) html_put(st, '\'');
    else if (ci_eqn(s, "&nbsp", 5)) html_put(st, ' ');
    else if (ci_eqn(s, "&mdash", 6)) html_put(st, '-');
    else if (ci_eqn(s, "&ndash", 6)) html_put(st, '-');
    else if (ci_eqn(s, "&hellip", 7)) {
        html_put(st, '.');
        html_put(st, '.');
        html_put(st, '.');
    } else if (ci_eqn(s, "&rsquo", 6) || ci_eqn(s, "&lsquo", 6)) html_put(st, '\'');
    else if (ci_eqn(s, "&ldquo", 6) || ci_eqn(s, "&rdquo", 6)) html_put(st, '"');
    else if (ci_eqn(s, "&copy", 5)) {
        html_put(st, '(');
        html_put(st, 'c');
        html_put(st, ')');
    } else {
        html_put(st, '&');
        for (int i = 1; i < n; i++) html_put(st, s[i]);
    }
}

static int find_ci(const char *hay, int hlen, const char *needle, int start) {
    int nlen = (int)strlen(needle);
    for (int i = start; i + nlen <= hlen; i++) {
        if (ci_eqn(hay + i, needle, nlen)) return i;
    }
    return -1;
}

int cw_doc_import_html(CwDoc *d, const char *src) {
    if (src == NULL) return 0;
    cw_doc_clear(d);
    HtmlState st;
    memset(&st, 0, sizeof(st));
    st.d = d;
    st.cur_block = -1;
    st.cur_cell = -1;
    st.table_block = -1;
    st.pending_align = -1;
    int n = (int)strlen(src);
    int i = 0;
    while (i < n) {
        if (src[i] == '<') {
            if (i + 3 < n && src[i + 1] == '!' && src[i + 2] == '-' && src[i + 3] == '-') {
                int end = find_ci(src, n, "-->", i + 4);
                i = end < 0 ? n : end + 3;
                continue;
            }
            int j = i + 1;
            while (j < n && src[j] != '>') j++;
            if (j >= n) break;
            int p = i + 1;
            int is_close = 0;
            if (p < j && src[p] == '/') {
                is_close = 1;
                p++;
            }
            char name[24];
            int k = 0;
            while (p < j && k < 23 && (isalpha((unsigned char)src[p]) || isdigit((unsigned char)src[p]))) {
                name[k++] = (char)tolower((unsigned char)src[p]);
                p++;
            }
            name[k] = '\0';
            char attrbuf[1024];
            int alen = j - p;
            if (alen > 1023) alen = 1023;
            if (alen < 0) alen = 0;
            for (int q = 0; q < alen; q++) attrbuf[q] = src[p + q];
            attrbuf[alen] = '\0';
            const char *attrs = attrbuf;
            if (strcmp(name, "title") == 0 && !is_close) {
                int end = find_ci(src, n, "</title", j + 1);
                i = end < 0 ? n : end;
                continue;
            }
            if (strcmp(name, "style") == 0 && !is_close) {
                int end = find_ci(src, n, "</style", j + 1);
                i = end < 0 ? n : end;
                continue;
            }
            if (strcmp(name, "script") == 0 && !is_close) {
                int end = find_ci(src, n, "</script", j + 1);
                i = end < 0 ? n : end;
                continue;
            }
            if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && name[2] == '\0') {
                if (!is_close) {
                    int lv = name[1] - '0';
                    if (lv > 4) lv = 4;
                    CwBlock *b = cw_block_new(d, -1, CW_KIND_HEADING);
                    if (b != NULL) {
                        b->level = lv;
                        int al = html_align_of(attrs, alen);
                        b->align = al >= 0 ? al : CW_ALIGN_LEFT;
                    }
                    st.cur_block = d->nblocks - 1;
                    st.cur_cell = -1;
                } else {
                    st.cur_block = -1;
                }
            } else if (strcmp(name, "p") == 0) {
                if (!is_close) {
                    int al = html_align_of(attrs, alen);
                    CwBlock *b = cw_block_new(d, -1, CW_KIND_PARA);
                    if (b != NULL) {
                        if (al >= 0) b->align = al;
                        else if (st.pending_align >= 0) b->align = st.pending_align;
                    }
                    st.pending_align = -1;
                    st.cur_block = d->nblocks - 1;
                    st.cur_cell = -1;
                } else {
                    st.cur_block = -1;
                }
            } else if (strcmp(name, "div") == 0 || strcmp(name, "section") == 0 || strcmp(name, "article") == 0) {
                if (!is_close) {
                    int al = html_align_of(attrs, alen);
                    if (al >= 0) st.pending_align = al;
                } else {
                    st.pending_align = -1;
                }
            } else if (strcmp(name, "center") == 0) {
                st.pending_align = is_close ? -1 : CW_ALIGN_CENTER;
            } else if (strcmp(name, "ul") == 0) {
                st.list_kind = is_close ? 0 : CW_KIND_BULLET;
                if (is_close) st.cur_block = -1;
            } else if (strcmp(name, "ol") == 0) {
                st.list_kind = is_close ? 0 : CW_KIND_NUMBERED;
                if (is_close) st.cur_block = -1;
            } else if (strcmp(name, "li") == 0) {
                if (!is_close) {
                    int kind = st.list_kind != 0 ? st.list_kind : CW_KIND_PARA;
                    CwBlock *b = cw_block_new(d, -1, kind);
                    if (b != NULL && st.pending_align >= 0) b->align = st.pending_align;
                    st.pending_align = -1;
                    st.cur_block = d->nblocks - 1;
                    st.cur_cell = -1;
                } else {
                    st.cur_block = -1;
                }
            } else if (strcmp(name, "table") == 0) {
                if (!is_close) {
                    CwBlock *b = cw_block_new(d, -1, CW_KIND_TABLE);
                    st.table_block = d->nblocks - 1;
                    st.in_table = 1;
                    st.trow = -1;
                    st.tcol = -1;
                    st.tcols = 0;
                    st.cur_block = -1;
                    st.cur_cell = -1;
                    (void)b;
                } else {
                    st.in_table = 0;
                    st.table_block = -1;
                    st.cur_cell = -1;
                }
            } else if (strcmp(name, "tr") == 0) {
                if (!is_close && st.in_table) {
                    st.trow++;
                    st.tcol = -1;
                }
            } else if (strcmp(name, "td") == 0 || strcmp(name, "th") == 0) {
                if (!is_close && st.in_table && st.table_block >= 0) {
                    st.tcol++;
                    int need_cols = st.tcol + 1;
                    if (need_cols > st.tcols) st.tcols = need_cols;
                    if (st.tcols > 6) st.tcols = 6;
                    if (st.tcol < st.tcols) {
                        cw_block_ensure_cells(d, st.table_block, st.trow + 1, st.tcols);
                        st.cur_cell = st.trow * st.tcols + st.tcol;
                    }
                } else {
                    st.cur_cell = -1;
                }
            } else if (strcmp(name, "img") == 0) {
                if (!is_close) {
                    char sval[512];
                    if (html_attr(attrs, alen, "src", sval, (int)sizeof(sval))) {
                        char wval[32];
                        int w = 0;
                        if (html_attr(attrs, alen, "width", wval, (int)sizeof(wval))) w = atoi(wval);
                        cw_doc_insert_image(d, -1, sval, w);
                    }
                    st.cur_block = -1;
                    st.cur_cell = -1;
                }
            } else if (strcmp(name, "br") == 0) {
                if (st.in_table && st.cur_cell >= 0) html_put(&st, ' ');
                else if (st.cur_block >= 0) html_put(&st, ' ');
            } else if (strcmp(name, "b") == 0 || strcmp(name, "strong") == 0) {
                if (is_close) st.flags &= (unsigned char)((~CW_STYLE_BOLD) & 0xFF);
                else st.flags |= CW_STYLE_BOLD;
            } else if (strcmp(name, "i") == 0 || strcmp(name, "em") == 0) {
                if (is_close) st.flags &= (unsigned char)((~CW_STYLE_ITALIC) & 0xFF);
                else st.flags |= CW_STYLE_ITALIC;
            } else if (strcmp(name, "u") == 0 || strcmp(name, "ins") == 0) {
                if (is_close) st.flags &= (unsigned char)((~CW_STYLE_UNDERLINE) & 0xFF);
                else st.flags |= CW_STYLE_UNDERLINE;
            }
            i = j + 1;
        } else {
            int j = i;
            while (j < n && src[j] != '<') j++;
            int p = i;
            while (p < j) {
                if (src[p] == '&') {
                    int e = p + 1;
                    while (e < j && e - p < 12 && src[e] != ';' && !isspace((unsigned char)src[e]) && src[e] != '&') e++;
                    if (e < j && src[e] == ';') {
                        char entbuf[16];
                        int en = e - p + 1;
                        if (en > 15) en = 15;
                        for (int q = 0; q < en; q++) entbuf[q] = src[p + q];
                        entbuf[en] = '\0';
                        html_entity(&st, entbuf, en);
                        p = e + 1;
                        continue;
                    }
                }
                if (src[p] == '\n' || src[p] == '\t' || src[p] == '\r') html_put(&st, ' ');
                else html_put(&st, src[p]);
                p++;
            }
            i = j;
        }
    }
    if (d->nblocks == 0) {
        CwBlock *pb = cw_block_new(d, -1, CW_KIND_PARA);
        if (pb != NULL) pb->align = CW_ALIGN_LEFT;
    }
    d->dirty = 1;
    return 1;
}

/* ================= exporters ================= */

static void md_escape(Buf *b, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '*' || c == '_' || c == '\\' || c == '`' || c == '[' || c == ']') b_putc(b, '\\');
        b_putc(b, c);
    }
}

static void md_emit_inline(Buf *b, const CwText *t) {
    int i = 0;
    while (i < t->len) {
        int j = i;
        unsigned char st = t->style[i];
        while (j < t->len && t->style[j] == st) j++;
        int n = j - i;
        const char *s = t->text + i;
        if (st & CW_STYLE_BOLD) b_puts(b, "**");
        if (st & CW_STYLE_ITALIC) b_puts(b, "*");
        if (st & CW_STYLE_UNDERLINE) b_puts(b, "<u>");
        md_escape(b, s, n);
        if (st & CW_STYLE_UNDERLINE) b_puts(b, "</u>");
        if (st & CW_STYLE_ITALIC) b_puts(b, "*");
        if (st & CW_STYLE_BOLD) b_puts(b, "**");
        i = j;
    }
}

char *cw_doc_to_markdown(const CwDoc *d) {
    Buf b = {0};
    int list_no = 0;
    for (int bi = 0; bi < d->nblocks; bi++) {
        const CwBlock *blk = &d->blocks[bi];
        if (bi > 0) b_puts(&b, "\n");
        if (blk->kind == CW_KIND_HEADING) {
            for (int k = 0; k < blk->level; k++) b_putc(&b, '#');
            b_putc(&b, ' ');
            md_emit_inline(&b, &blk->text);
            b_puts(&b, "\n");
            list_no = 0;
        } else if (blk->kind == CW_KIND_BULLET) {
            b_puts(&b, "- ");
            md_emit_inline(&b, &blk->text);
            b_puts(&b, "\n");
            list_no = 0;
        } else if (blk->kind == CW_KIND_NUMBERED) {
            list_no++;
            b_putint(&b, list_no);
            b_puts(&b, ". ");
            md_emit_inline(&b, &blk->text);
            b_puts(&b, "\n");
        } else if (blk->kind == CW_KIND_TABLE) {
            for (int r = 0; r < blk->rows; r++) {
                b_putc(&b, '|');
                for (int c = 0; c < blk->cols; c++) {
                    b_putc(&b, ' ');
                    md_emit_inline(&b, &blk->cells[r * blk->cols + c]);
                    b_puts(&b, " |");
                }
                b_putc(&b, '\n');
                if (r == 0) {
                    b_putc(&b, '|');
                    for (int c = 0; c < blk->cols; c++) b_puts(&b, " --- |");
                    b_putc(&b, '\n');
                }
            }
            list_no = 0;
        } else if (blk->kind == CW_KIND_IMAGE) {
            b_puts(&b, "![image](");
            b_puts(&b, blk->src != NULL ? blk->src : "");
            if (blk->img_width > 0) {
                b_puts(&b, " =");
                b_putint(&b, blk->img_width);
            }
            b_puts(&b, ")\n");
            list_no = 0;
        } else {
            const char *align = align_name(blk->align);
            if (blk->align != CW_ALIGN_LEFT) {
                b_puts(&b, "<p align=\"");
                b_puts(&b, align);
                b_puts(&b, "\">");
                md_emit_inline(&b, &blk->text);
                b_puts(&b, "</p>\n");
            } else {
                md_emit_inline(&b, &blk->text);
                b_puts(&b, "\n");
            }
            list_no = 0;
        }
    }
    return b_take(&b);
}

static void html_escape(Buf *b, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '&') b_puts(b, "&amp;");
        else if (c == '<') b_puts(b, "&lt;");
        else if (c == '>') b_puts(b, "&gt;");
        else if (c == '"') b_puts(b, "&quot;");
        else b_putc(b, c);
    }
}

static void html_emit_inline(Buf *b, const CwText *t) {
    int i = 0;
    while (i < t->len) {
        int j = i;
        unsigned char st = t->style[i];
        while (j < t->len && t->style[j] == st) j++;
        if (st & CW_STYLE_BOLD) b_puts(b, "<strong>");
        if (st & CW_STYLE_ITALIC) b_puts(b, "<em>");
        if (st & CW_STYLE_UNDERLINE) b_puts(b, "<u>");
        html_escape(b, t->text + i, j - i);
        if (st & CW_STYLE_UNDERLINE) b_puts(b, "</u>");
        if (st & CW_STYLE_ITALIC) b_puts(b, "</em>");
        if (st & CW_STYLE_BOLD) b_puts(b, "</strong>");
        i = j;
    }
}

char *cw_doc_to_html(const CwDoc *d) {
    Buf b = {0};
    char title[256];
    title[0] = '\0';
    for (int bi = 0; bi < d->nblocks; bi++) {
        if (d->blocks[bi].kind == CW_KIND_HEADING && d->blocks[bi].text.len > 0) {
            int tl = d->blocks[bi].text.len;
            if (tl > 255) tl = 255;
            memcpy(title, d->blocks[bi].text.text, (size_t)tl);
            title[tl] = '\0';
            break;
        }
    }
    if (title[0] == '\0') snprintf(title, sizeof(title), "Untitled document");
    b_puts(&b, "<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n<title>");
    html_escape(&b, title, (int)strlen(title));
    b_puts(&b, "</title>\n<style>\n");
    b_puts(&b, "body { font-family: Georgia, 'Times New Roman', serif; font-size: 16px; line-height: 1.5; color: #1f2328; max-width: 760px; margin: 40px auto; padding: 0 24px; }\n");
    b_puts(&b, "h1 { font-size: 30px; } h2 { font-size: 24px; } h3 { font-size: 19px; } h4 { font-size: 17px; }\n");
    b_puts(&b, "table { border-collapse: collapse; margin: 14px 0; } td, th { border: 1px solid #9aa1a9; padding: 6px 10px; text-align: left; }\n");
    b_puts(&b, "figure { margin: 16px 0; text-align: center; } img { max-width: 100%; }\n");
    b_puts(&b, "</style>\n</head>\n<body>\n");
    int bi = 0;
    while (bi < d->nblocks) {
        const CwBlock *blk = &d->blocks[bi];
        if (blk->kind == CW_KIND_HEADING) {
            int lv = blk->level;
            if (lv < 1) lv = 1;
            if (lv > 4) lv = 4;
            b_puts(&b, "<h");
            b_putint(&b, lv);
            if (blk->align != CW_ALIGN_LEFT) {
                b_puts(&b, " align=\"");
                b_puts(&b, align_name(blk->align));
                b_putc(&b, '"');
            }
            b_putc(&b, '>');
            html_emit_inline(&b, &blk->text);
            b_puts(&b, "</h");
            b_putint(&b, lv);
            b_puts(&b, ">\n");
            bi++;
        } else if (blk->kind == CW_KIND_BULLET || blk->kind == CW_KIND_NUMBERED) {
            const char *tag = blk->kind == CW_KIND_BULLET ? "ul" : "ol";
            b_putc(&b, '<');
            b_puts(&b, tag);
            b_puts(&b, ">\n");
            while (bi < d->nblocks && d->blocks[bi].kind == blk->kind) {
                b_puts(&b, "<li>");
                html_emit_inline(&b, &d->blocks[bi].text);
                b_puts(&b, "</li>\n");
                bi++;
            }
            b_puts(&b, "</");
            b_puts(&b, tag);
            b_puts(&b, ">\n");
        } else if (blk->kind == CW_KIND_TABLE) {
            b_puts(&b, "<table>\n<tbody>\n");
            for (int r = 0; r < blk->rows; r++) {
                b_puts(&b, "<tr>");
                for (int c = 0; c < blk->cols; c++) {
                    const char *celltag = r == 0 ? "th" : "td";
                    b_putc(&b, '<');
                    b_puts(&b, celltag);
                    b_putc(&b, '>');
                    html_emit_inline(&b, &blk->cells[r * blk->cols + c]);
                    b_puts(&b, "</");
                    b_puts(&b, celltag);
                    b_puts(&b, ">");
                }
                b_puts(&b, "</tr>\n");
            }
            b_puts(&b, "</tbody>\n</table>\n");
            bi++;
        } else if (blk->kind == CW_KIND_IMAGE) {
            b_puts(&b, "<figure><img src=\"");
            html_escape(&b, blk->src != NULL ? blk->src : "", blk->src != NULL ? (int)strlen(blk->src) : 0);
            b_puts(&b, "\" alt=\"image\"");
            if (blk->img_width > 0) {
                b_puts(&b, " width=\"");
                b_putint(&b, blk->img_width);
                b_putc(&b, '"');
            }
            b_puts(&b, "></figure>\n");
            bi++;
        } else {
            b_puts(&b, "<p");
            if (blk->align != CW_ALIGN_LEFT) {
                b_puts(&b, " align=\"");
                b_puts(&b, align_name(blk->align));
                b_putc(&b, '"');
            }
            b_putc(&b, '>');
            html_emit_inline(&b, &blk->text);
            b_puts(&b, "</p>\n");
            bi++;
        }
    }
    b_puts(&b, "</body>\n</html>\n");
    return b_take(&b);
}

static void rtf_escape(Buf *b, const char *s, int n) {
    int i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\\' || c == '{' || c == '}') {
            b_putc(b, '\\');
            b_putc(b, (char)c);
            i++;
        } else if (c == '\n') {
            b_puts(b, "\\line ");
            i++;
        } else if (c < 0x80) {
            b_putc(b, (char)c);
            i++;
        } else {
            int code = 0;
            int adv = 1;
            if ((c & 0xE0) == 0xC0 && i + 1 < n) {
                code = ((c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
                adv = 2;
            } else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
                code = ((c & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6) | ((unsigned char)s[i + 2] & 0x3F);
                adv = 3;
            } else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
                code = ((c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3F) << 12) | (((unsigned char)s[i + 2] & 0x3F) << 6) | ((unsigned char)s[i + 3] & 0x3F);
                adv = 4;
            } else {
                code = c;
            }
            char tmp[24];
            snprintf(tmp, sizeof(tmp), "\\u%d?", code > 32767 ? code - 65536 : code);
            b_puts(b, tmp);
            i += adv;
        }
    }
}

static void rtf_emit_inline(Buf *b, const CwText *t) {
    int i = 0;
    while (i < t->len) {
        int j = i;
        unsigned char st = t->style[i];
        while (j < t->len && t->style[j] == st) j++;
        int has = (st & (CW_STYLE_BOLD | CW_STYLE_ITALIC | CW_STYLE_UNDERLINE)) != 0;
        if (has) {
            b_putc(b, '{');
            if (st & CW_STYLE_BOLD) b_puts(b, "\\b");
            if (st & CW_STYLE_ITALIC) b_puts(b, "\\i");
            if (st & CW_STYLE_UNDERLINE) b_puts(b, "\\ul");
            b_putc(b, ' ');
        }
        rtf_escape(b, t->text + i, j - i);
        if (has) b_putc(b, '}');
        i = j;
    }
}

char *cw_doc_to_rtf(const CwDoc *d) {
    Buf b = {0};
    b_puts(&b, "{\\rtf1\\ansi\\ansicpg1252\\deff0{\\fonttbl{\\f0\\froman\\fcharset0 Georgia;}{\\f1\\fswiss\\fcharset0 Arial;}}\n");
    b_puts(&b, "\\paperw11906\\paperh16838\\margl1080\\margr1080\\margt1080\\margb1080\n");
    int list_no = 0;
    for (int bi = 0; bi < d->nblocks; bi++) {
        const CwBlock *blk = &d->blocks[bi];
        const char *jc = "\\ql";
        if (blk->align == CW_ALIGN_CENTER) jc = "\\qc";
        else if (blk->align == CW_ALIGN_RIGHT) jc = "\\qr";
        if (blk->kind == CW_KIND_HEADING) {
            int fs = 28;
            if (blk->level == 1) fs = 44;
            else if (blk->level == 2) fs = 36;
            else if (blk->level == 3) fs = 28;
            else fs = 24;
            b_puts(&b, "\\pard\\sb240\\sa160");
            b_puts(&b, jc);
            b_puts(&b, " {\\b\\fs");
            b_putint(&b, fs);
            b_putc(&b, ' ');
            rtf_emit_inline(&b, &blk->text);
            b_puts(&b, "}\\par\n");
            list_no = 0;
        } else if (blk->kind == CW_KIND_BULLET) {
            b_puts(&b, "\\pard\\fi-360\\li720\\sa80\\fs24 \\bullet\\tab ");
            rtf_emit_inline(&b, &blk->text);
            b_puts(&b, "\\par\n");
            list_no = 0;
        } else if (blk->kind == CW_KIND_NUMBERED) {
            list_no++;
            b_puts(&b, "\\pard\\fi-360\\li720\\sa80\\fs24 ");
            b_putint(&b, list_no);
            b_puts(&b, ".\\tab ");
            rtf_emit_inline(&b, &blk->text);
            b_puts(&b, "\\par\n");
        } else if (blk->kind == CW_KIND_TABLE) {
            for (int r = 0; r < blk->rows; r++) {
                b_puts(&b, "\\trowd\\trgaph90");
                for (int c = 0; c < blk->cols; c++) {
                    b_puts(&b, "\\cellx");
                    b_putint(&b, (c + 1) * (9000 / blk->cols));
                }
                for (int c = 0; c < blk->cols; c++) {
                    b_puts(&b, "\\pard\\intbl\\fs22 ");
                    rtf_emit_inline(&b, &blk->cells[r * blk->cols + c]);
                    b_puts(&b, "\\cell ");
                }
                b_puts(&b, "\\row\n");
            }
            list_no = 0;
        } else if (blk->kind == CW_KIND_IMAGE) {
            b_puts(&b, "\\pard\\qc\\fs22 {\\i [image: ");
            rtf_escape(&b, blk->src != NULL ? blk->src : "", blk->src != NULL ? (int)strlen(blk->src) : 0);
            b_puts(&b, "]}\\par\n");
            list_no = 0;
        } else {
            b_puts(&b, "\\pard");
            b_puts(&b, jc);
            b_puts(&b, "\\sa160\\fs24 ");
            rtf_emit_inline(&b, &blk->text);
            b_puts(&b, "\\par\n");
            list_no = 0;
        }
    }
    b_puts(&b, "}\n");
    return b_take(&b);
}

char *cw_doc_to_text(const CwDoc *d) {
    Buf b = {0};
    int list_no = 0;
    for (int bi = 0; bi < d->nblocks; bi++) {
        const CwBlock *blk = &d->blocks[bi];
        if (blk->kind == CW_KIND_HEADING) {
            b_putn(&b, blk->text.text, blk->text.len);
            b_putc(&b, '\n');
            list_no = 0;
        } else if (blk->kind == CW_KIND_BULLET) {
            b_puts(&b, "- ");
            b_putn(&b, blk->text.text, blk->text.len);
            b_putc(&b, '\n');
            list_no = 0;
        } else if (blk->kind == CW_KIND_NUMBERED) {
            list_no++;
            b_putint(&b, list_no);
            b_puts(&b, ". ");
            b_putn(&b, blk->text.text, blk->text.len);
            b_putc(&b, '\n');
        } else if (blk->kind == CW_KIND_TABLE) {
            for (int r = 0; r < blk->rows; r++) {
                for (int c = 0; c < blk->cols; c++) {
                    if (c > 0) b_puts(&b, " | ");
                    const CwText *ct = &blk->cells[r * blk->cols + c];
                    b_putn(&b, ct->text, ct->len);
                }
                b_putc(&b, '\n');
            }
            list_no = 0;
        } else if (blk->kind == CW_KIND_IMAGE) {
            b_puts(&b, "[image: ");
            b_puts(&b, blk->src != NULL ? blk->src : "");
            b_puts(&b, "]\n");
            list_no = 0;
        } else {
            b_putn(&b, blk->text.text, blk->text.len);
            b_putc(&b, '\n');
            list_no = 0;
        }
    }
    return b_take(&b);
}

/* ================= loading ================= */

static const char *ext_of(const char *name) {
    const char *dot = strrchr(name, '.');
    return dot != NULL ? dot + 1 : "";
}

int cw_doc_import_auto(CwDoc *d, const char *name, const char *src, char *err, int errsz) {
    const char *ext = ext_of(name != NULL ? name : "");
    if (ci_eqn(ext, "md", 2) || ci_eqn(ext, "markdown", 8)) return cw_doc_import_markdown(d, src);
    if (ci_eqn(ext, "html", 4) || ci_eqn(ext, "htm", 3)) return cw_doc_import_html(d, src);
    if (ci_eqn(ext, "cwd", 3) || ci_eqn(ext, "json", 4)) {
        if (cw_doc_from_cwd(d, src, err, errsz)) {
            d->dirty = 0;
            return 1;
        }
        return 0;
    }
    if (err != NULL) snprintf(err, (size_t)errsz, "unsupported input format: .%s", ext);
    return 0;
}

int cw_doc_load_file(CwDoc *d, const char *path, char *err, int errsz) {
    if (err != NULL && errsz > 0) err[0] = '\0';
    int len = 0;
    char *data = cw_read_file(path, &len, err, errsz);
    if (data == NULL) return 0;
    int ok = cw_doc_import_auto(d, path, data, err, errsz);
    cw_mem_free(data);
    if (!ok) return 0;
    if (path != NULL) {
        size_t pl = strlen(path);
        if (pl >= sizeof(d->path)) pl = sizeof(d->path) - 1;
        memcpy(d->path, path, pl);
        d->path[pl] = '\0';
    }
    d->dirty = 0;
    return 1;
}
