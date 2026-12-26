/* cstudio core: text buffer, C+ lexer, symbols, diagnostics, config, themes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
#include "cplus/cplus.h"
#include "studio.h"

/* ================= misc ================= */

long long studio_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

const char *studio_basename(const char *path) {
    if (path == NULL) return "";
    const char *slash = strrchr(path, '/');
    if (slash == NULL) return path;
    return slash + 1;
}

void studio_join_path(char *out, int cap, const char *a, const char *b) {
    if (out == NULL || cap <= 0) return;
    if (a == NULL) a = "";
    if (b == NULL) b = "";
    if (b[0] == '/') {
        snprintf(out, (size_t)cap, "%s", b);
        return;
    }
    size_t al = strlen(a);
    if (al > 0 && a[al - 1] == '/') snprintf(out, (size_t)cap, "%s%s", a, b);
    else snprintf(out, (size_t)cap, "%s/%s", a, b);
}

int studio_ends_with(const char *s, const char *suffix) {
    if (s == NULL || suffix == NULL) return 0;
    size_t sl = strlen(s);
    size_t xl = strlen(suffix);
    if (xl > sl) return 0;
    return strcmp(s + sl - xl, suffix) == 0;
}

void studio_sanitize_line(char *s) {
    if (s == NULL) return;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == '\t')) {
        s[n - 1] = ' ';
        n--;
    }
    while (n > 0 && s[n - 1] == ' ') {
        s[n - 1] = '\0';
        n--;
    }
}

CPLUS_NULLABLE char *studio_slurp(const char *path, int *out_len) {
    if (out_len != NULL) *out_len = 0;
    CPLUS_NULLABLE FILE *f = fopen(path, "rb");
    if (f == NULL) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc((size_t)sz + 1);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    buf[got] = '\0';
    fclose(f);
    if (out_len != NULL) *out_len = (int)got;
    return buf;
}

static int studio_write_file(const char *path, const char *data, int len) {
    CPLUS_NULLABLE FILE *f = fopen(path, "wb");
    if (f == NULL) return 0;
    size_t wrote = 0;
    if (len > 0) wrote = fwrite(data, 1, (size_t)len, f);
    int ok = fclose(f) == 0 && (int)wrote == len;
    return ok;
}

/* ================= text buffer ================= */

static void studio_doc_snapshot(StudioDoc *d) {
    if (d == NULL) return;
    if (d->undo_n == CSA_UNDO_DEPTH) {
        free(d->undo[0]);
        for (int i = 1; i < CSA_UNDO_DEPTH; i++) {
            d->undo[i - 1] = d->undo[i];
            d->undo_len[i - 1] = d->undo_len[i];
        }
        d->undo_n--;
    }
    CPLUS_NULLABLE char *copy = (CPLUS_NULLABLE char *)malloc((size_t)d->len + 1);
    if (copy == NULL) return;
    if (d->len > 0) memcpy(copy, d->data, (size_t)d->len);
    copy[d->len] = '\0';
    d->undo[d->undo_n] = copy;
    d->undo_len[d->undo_n] = d->len;
    d->undo_n++;
    for (int i = 0; i < d->redo_n; i++) free(d->redo[i]);
    d->redo_n = 0;
}

CPLUS_NULLABLE StudioDoc *studio_doc_new(void) {
    CPLUS_NULLABLE StudioDoc *d = (CPLUS_NULLABLE StudioDoc *)calloc(1, sizeof(StudioDoc));
    if (d == NULL) return NULL;
    d->cap = 1024;
    d->data = (CPLUS_NULLABLE char *)malloc(1024);
    if (d->data == NULL) {
        return NULL;
    }
    d->data[0] = '\0';
    return d;
}

void studio_doc_free(CPLUS_NULLABLE StudioDoc *d) {
    if (d == NULL) return;
    for (int i = 0; i < d->undo_n; i++) free(d->undo[i]);
    for (int i = 0; i < d->redo_n; i++) free(d->redo[i]);
    free(d->data);
    free(d);
}

static int studio_doc_reserve(StudioDoc *d, int need) {
    if (need + 1 <= d->cap) return 1;
    int cap = d->cap;
    while (cap < need + 1) cap *= 2;
    CPLUS_NULLABLE char *nb = (CPLUS_NULLABLE char *)realloc(d->data, (size_t)cap);
    if (nb == NULL) return 0;
    d->data = nb;
    d->cap = cap;
    return 1;
}

int studio_doc_set_text(StudioDoc *d, const char *text, int len) {
    if (d == NULL) return 0;
    if (len < 0) len = text != NULL ? (int)strlen(text) : 0;
    if (!studio_doc_reserve(d, len)) return 0;
    if (text != NULL && len > 0) memcpy(d->data, text, (size_t)len);
    d->data[len] = '\0';
    d->len = len;
    d->cursor = 0;
    d->view_top = 0;
    return 1;
}

int studio_doc_load(StudioDoc *d, const char *path) {
    if (d == NULL || path == NULL) return 0;
    int len = 0;
    CPLUS_NULLABLE char *buf = studio_slurp(path, &len);
    if (buf == NULL) return 0;
    if (!studio_doc_set_text(d, buf, len)) {
        free(buf);
        return 0;
    }
    free(buf);
    snprintf(d->path, sizeof d->path, "%s", path);
    snprintf(d->name, sizeof d->name, "%s", studio_basename(path));
    d->dirty = 0;
    for (int i = 0; i < d->undo_n; i++) free(d->undo[i]);
    for (int i = 0; i < d->redo_n; i++) free(d->redo[i]);
    d->undo_n = 0;
    d->redo_n = 0;
    return 1;
}

int studio_doc_save_as(StudioDoc *d, const char *path) {
    if (d == NULL || path == NULL) return 0;
    if (!studio_write_file(path, d->data, d->len)) return 0;
    snprintf(d->path, sizeof d->path, "%s", path);
    snprintf(d->name, sizeof d->name, "%s", studio_basename(path));
    d->dirty = 0;
    return 1;
}

int studio_doc_save(StudioDoc *d) {
    if (d == NULL || d->path[0] == '\0') return 0;
    return studio_doc_save_as(d, d->path);
}

int studio_insert_text(StudioDoc *d, const char *text, int len) {
    if (d == NULL || text == NULL || len <= 0) return 0;
    if (d->cursor < 0) d->cursor = 0;
    if (d->cursor > d->len) d->cursor = d->len;
    studio_doc_snapshot(d);
    if (!studio_doc_reserve(d, d->len + len)) return 0;
    memmove(d->data + d->cursor + len, d->data + d->cursor, (size_t)(d->len - d->cursor + 1));
    memcpy(d->data + d->cursor, text, (size_t)len);
    d->cursor += len;
    d->len += len;
    d->dirty = 1;
    return 1;
}

static int studio_delete_range(StudioDoc *d, int at, int count) {
    if (d == NULL || count <= 0) return 0;
    if (at < 0) at = 0;
    if (at >= d->len) return 0;
    if (at + count > d->len) count = d->len - at;
    studio_doc_snapshot(d);
    memmove(d->data + at, d->data + at + count, (size_t)(d->len - at - count + 1));
    d->len -= count;
    if (d->cursor > at) {
        d->cursor -= count;
        if (d->cursor < at) d->cursor = at;
    }
    d->dirty = 1;
    return 1;
}

int studio_backspace(StudioDoc *d) {
    if (d == NULL || d->cursor <= 0) return 0;
    int at = d->cursor - 1;
    if (!studio_delete_range(d, at, 1)) return 0;
    d->cursor = at;
    return 1;
}

int studio_delete_fwd(StudioDoc *d) {
    if (d == NULL || d->cursor >= d->len) return 0;
    return studio_delete_range(d, d->cursor, 1);
}

int studio_undo(StudioDoc *d) {
    if (d == NULL || d->undo_n <= 0) return 0;
    CPLUS_NULLABLE char *cur = (CPLUS_NULLABLE char *)malloc((size_t)d->len + 1);
    if (cur == NULL) return 0;
    if (d->len > 0) memcpy(cur, d->data, (size_t)d->len);
    cur[d->len] = '\0';
    if (d->redo_n < CSA_UNDO_DEPTH) {
        d->redo[d->redo_n] = cur;
        d->redo_len[d->redo_n] = d->len;
        d->redo_n++;
    } else {
        free(cur);
    }
    d->undo_n--;
    if (!studio_doc_reserve(d, d->undo_len[d->undo_n])) return 0;
    memcpy(d->data, d->undo[d->undo_n], (size_t)d->undo_len[d->undo_n]);
    d->len = d->undo_len[d->undo_n];
    d->data[d->len] = '\0';
    free(d->undo[d->undo_n]);
    if (d->cursor > d->len) d->cursor = d->len;
    d->dirty = 1;
    return 1;
}

int studio_redo(StudioDoc *d) {
    if (d == NULL || d->redo_n <= 0) return 0;
    CPLUS_NULLABLE char *cur = (CPLUS_NULLABLE char *)malloc((size_t)d->len + 1);
    if (cur == NULL) return 0;
    if (d->len > 0) memcpy(cur, d->data, (size_t)d->len);
    cur[d->len] = '\0';
    if (d->undo_n < CSA_UNDO_DEPTH) {
        d->undo[d->undo_n] = cur;
        d->undo_len[d->undo_n] = d->len;
        d->undo_n++;
    } else {
        free(cur);
    }
    d->redo_n--;
    if (!studio_doc_reserve(d, d->redo_len[d->redo_n])) return 0;
    memcpy(d->data, d->redo[d->redo_n], (size_t)d->redo_len[d->redo_n]);
    d->len = d->redo_len[d->redo_n];
    d->data[d->len] = '\0';
    free(d->redo[d->redo_n]);
    if (d->cursor > d->len) d->cursor = d->len;
    d->dirty = 1;
    return 1;
}

void studio_cursor_line_col(const StudioDoc *d, int offset, int *line, int *col) {
    if (line != NULL) *line = 0;
    if (col != NULL) *col = 0;
    if (d == NULL) return;
    if (offset > d->len) offset = d->len;
    if (offset < 0) offset = 0;
    int ln = 0;
    int last_nl = -1;
    for (int i = 0; i < offset; i++) {
        if (d->data[i] == '\n') {
            ln++;
            last_nl = i;
        }
    }
    if (line != NULL) *line = ln;
    if (col != NULL) *col = offset - last_nl - 1;
}

int studio_offset_of(const StudioDoc *d, int line, int col) {
    if (d == NULL) return 0;
    if (line < 0) line = 0;
    int ln = 0;
    int i = 0;
    while (i < d->len && ln < line) {
        if (d->data[i] == '\n') ln++;
        i++;
    }
    int start = i;
    while (i < d->len && d->data[i] != '\n') i++;
    int end = i;
    if (col < 0) col = 0;
    if (start + col > end) return end;
    return start + col;
}

int studio_line_count(const StudioDoc *d) {
    if (d == NULL) return 0;
    int lines = 1;
    for (int i = 0; i < d->len; i++) {
        if (d->data[i] == '\n') lines++;
    }
    return lines;
}

void studio_line_bounds(const StudioDoc *d, int line, int *start, int *end) {
    if (start != NULL) *start = 0;
    if (end != NULL) *end = 0;
    if (d == NULL) return;
    if (line < 0) line = 0;
    int ln = 0;
    int i = 0;
    while (i < d->len && ln < line) {
        if (d->data[i] == '\n') ln++;
        i++;
    }
    int s = i;
    while (i < d->len && d->data[i] != '\n') i++;
    if (start != NULL) *start = s;
    if (end != NULL) *end = i;
}

int studio_line_len(const StudioDoc *d, int line) {
    int s = 0;
    int e = 0;
    studio_line_bounds(d, line, &s, &e);
    return e - s;
}

void studio_move_vertical(StudioDoc *d, int dir) {
    if (d == NULL) return;
    int line = 0;
    int col = 0;
    studio_cursor_line_col(d, d->cursor, &line, &col);
    int target = line + dir;
    if (target < 0) target = 0;
    if (target >= studio_line_count(d)) target = studio_line_count(d) - 1;
    d->cursor = studio_offset_of(d, target, col);
}

void studio_move_home(StudioDoc *d) {
    if (d == NULL) return;
    int line = 0;
    int col = 0;
    studio_cursor_line_col(d, d->cursor, &line, &col);
    d->cursor = studio_offset_of(d, line, 0);
}

void studio_move_end(StudioDoc *d) {
    if (d == NULL) return;
    int line = 0;
    int col = 0;
    studio_cursor_line_col(d, d->cursor, &line, &col);
    d->cursor = studio_offset_of(d, line, 65535);
}

static int studio_char_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A' + 'a';
    return c;
}

int studio_find(const StudioDoc *d, const char *needle, int from, int *out_pos, int wrap) {
    if (out_pos != NULL) *out_pos = 0;
    if (d == NULL || needle == NULL) return 0;
    int nl = (int)strlen(needle);
    if (nl <= 0 || nl > d->len) return 0;
    if (from < 0) from = 0;
    for (int pass = 0; pass < 2; pass++) {
        int start = pass == 0 ? from : 0;
        int stop = pass == 0 ? d->len - nl : from;
        if (stop > d->len - nl) stop = d->len - nl;
        for (int i = start; i <= stop; i++) {
            int k = 0;
            while (k < nl && studio_char_lower((unsigned char)d->data[i + k]) == studio_char_lower((unsigned char)needle[k])) k++;
            if (k == nl) {
                if (out_pos != NULL) *out_pos = i;
                return 1;
            }
        }
        if (!wrap) break;
    }
    return 0;
}

int studio_replace_one(StudioDoc *d, const char *needle, const char *repl, int from, int *out_pos) {
    if (d == NULL || needle == NULL || repl == NULL) return 0;
    int at = 0;
    if (!studio_find(d, needle, from, &at, 1)) return 0;
    int nl = (int)strlen(needle);
    int rl = (int)strlen(repl);
    studio_doc_snapshot(d);
    if (rl > nl) {
        if (!studio_doc_reserve(d, d->len + (rl - nl))) return 0;
    }
    memmove(d->data + at + rl, d->data + at + nl, (size_t)(d->len - at - nl + 1));
    if (rl > 0) memcpy(d->data + at, repl, (size_t)rl);
    d->len += rl - nl;
    d->cursor = at + rl;
    d->dirty = 1;
    if (out_pos != NULL) *out_pos = at;
    return 1;
}

int studio_replace_all(StudioDoc *d, const char *needle, const char *repl) {
    if (d == NULL || needle == NULL || repl == NULL) return 0;
    if (needle[0] == '\0') return 0;
    int count = 0;
    int at = 0;
    if (!studio_find(d, needle, 0, &at, 0)) return 0;
    /* one snapshot for the whole batch */
    studio_doc_snapshot(d);
    while (studio_find(d, needle, at, &at, 0)) {
        int nl = (int)strlen(needle);
        int rl = (int)strlen(repl);
        if (rl > nl) {
            if (!studio_doc_reserve(d, d->len + (rl - nl))) break;
        }
        memmove(d->data + at + rl, d->data + at + nl, (size_t)(d->len - at - nl + 1));
        if (rl > 0) memcpy(d->data + at, repl, (size_t)rl);
        d->len += rl - nl;
        at += rl;
        count++;
    }
    if (count > 0) d->dirty = 1;
    return count;
}

/* ================= lexer ================= */

static const char *const CSA_KEYWORDS[] = {
    "auto", "break", "case", "const", "continue", "default", "do", "else", "enum",
    "extern", "for", "goto", "if", "inline", "register", "restrict", "return",
    "sizeof", "static", "struct", "switch", "typedef", "union", "volatile", "while",
    "class", "drop", "new", "delete", "this", "true", "false", "nullptr",
    "namespace", "template", "try", "catch", "throw", "public", "private", "protected",
    "using", "operator", "CPLUS_NULLABLE", NULL
};

static const char *const CSA_TYPES[] = {
    "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
    "size_t", "ssize_t", "ptrdiff_t", "int8_t", "int16_t", "int32_t", "int64_t",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "bool", "FILE", "DIR",
    "SDL_Window", "SDL_Renderer", "SDL_Event", "SDL_Surface", "SDL_FRect", "SDL_Rect",
    "StudioDoc", "StudioSymbol", "StudioDiag", "StudioToken", "StudioTheme", "StudioConfig",
    "StudioProc", "StudioPty", "StudioLspClient", "StudioLldb", NULL
};

static int studio_in_list(const char *word, const char *const *list) {
    for (int i = 0; list[i] != NULL; i++) {
        if (strcmp(word, list[i]) == 0) return 1;
    }
    return 0;
}

int studio_is_keyword(const char *word) {
    return studio_in_list(word, CSA_KEYWORDS);
}

int studio_is_typeword(const char *word) {
    return studio_in_list(word, CSA_TYPES);
}

static int studio_ident_start(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int studio_ident_char(int c) {
    return studio_ident_start(c) || (c >= '0' && c <= '9');
}

static void studio_push_token(StudioToken *out, int max_tokens, int *n, int start, int len, int kind) {
    if (*n >= max_tokens) return;
    out[*n].start = start;
    out[*n].len = len;
    out[*n].kind = kind;
    (*n)++;
}

int studio_lex(const char *src, int len, StudioToken *out, int max_tokens) {
    if (src == NULL || out == NULL) return 0;
    int n = 0;
    int i = 0;
    int line_start = 1;
    while (i < len) {
        int c = (unsigned char)src[i];
        if (c == '\n') {
            line_start = 1;
            i++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            i++;
            continue;
        }
        if (c == '/' && i + 1 < len && src[i + 1] == '/') {
            int s = i;
            while (i < len && src[i] != '\n') i++;
            studio_push_token(out, max_tokens, &n, s, i - s, TK_COMMENT);
            continue;
        }
        if (c == '/' && i + 1 < len && src[i + 1] == '*') {
            int s = i;
            i += 2;
            while (i + 1 < len && !(src[i] == '*' && src[i + 1] == '/')) i++;
            if (i + 1 < len) i += 2;
            else i = len;
            studio_push_token(out, max_tokens, &n, s, i - s, TK_COMMENT);
            continue;
        }
        if (c == '#' && line_start) {
            int s = i;
            while (i < len && src[i] != '\n') {
                if (src[i] == '\\' && i + 1 < len && src[i + 1] == '\n') {
                    i += 2;
                    continue;
                }
                i++;
            }
            studio_push_token(out, max_tokens, &n, s, i - s, TK_PREPROC);
            continue;
        }
        line_start = 0;
        if (c == '"' || c == '\'') {
            int quote = c;
            int s = i;
            i++;
            while (i < len && src[i] != quote) {
                if (src[i] == '\\' && i + 1 < len) i += 2;
                else if (src[i] == '\n') break;
                else i++;
            }
            if (i < len && src[i] == quote) i++;
            studio_push_token(out, max_tokens, &n, s, i - s, TK_STRING);
            continue;
        }
        if (c >= '0' && c <= '9') {
            int s = i;
            while (i < len) {
                int d = (unsigned char)src[i];
                if ((d >= '0' && d <= '9') || (d >= 'a' && d <= 'f') || (d >= 'A' && d <= 'F') || d == 'x' || d == 'X' || d == '.' || d == '_') i++;
                else break;
            }
            while (i < len && (src[i] == 'u' || src[i] == 'U' || src[i] == 'l' || src[i] == 'L' || src[i] == 'f' || src[i] == 'F')) i++;
            studio_push_token(out, max_tokens, &n, s, i - s, TK_NUMBER);
            continue;
        }
        if (studio_ident_start(c)) {
            int s = i;
            while (i < len && studio_ident_char((unsigned char)src[i])) i++;
            int wlen = i - s;
            char word[128];
            int wl = wlen < 127 ? wlen : 127;
            memcpy(word, src + s, (size_t)wl);
            word[wl] = '\0';
            int kind = TK_PLAIN;
            if (studio_is_keyword(word)) kind = TK_KEYWORD;
            else if (studio_is_typeword(word)) kind = TK_TYPE;
            else {
                int j = i;
                while (j < len && (src[j] == ' ' || src[j] == '\t')) j++;
                if (j < len && src[j] == '(') kind = TK_FUNC;
            }
            studio_push_token(out, max_tokens, &n, s, wlen, kind);
            continue;
        }
        if (strchr("{}()[];,.<>+-*/%=&|!^~?:", c) != NULL) {
            studio_push_token(out, max_tokens, &n, i, 1, TK_PUNCT);
            i++;
            continue;
        }
        {
            int s = i;
            while (i < len) {
                int d = (unsigned char)src[i];
                if (d == '\n' || d == ' ' || d == '\t' || d == '\r') break;
                if (studio_ident_start(d) || (d >= '0' && d <= '9')) break;
                if (strchr("\"'#", d) != NULL) break;
                if (strchr("{}()[];,.<>+-*/%=&|!^~?:", d) != NULL) break;
                i++;
            }
            if (i == s) i++;
            studio_push_token(out, max_tokens, &n, s, i - s, TK_PLAIN);
        }
    }
    return n;
}

int studio_bracket_match(const char *src, int len, int pos, int *out) {
    if (src == NULL || out == NULL) return 0;
    if (pos < 0 || pos >= len) return 0;
    char open = src[pos];
    char close = '\0';
    int dir = 1;
    if (open == '(') close = ')';
    else if (open == '[') close = ']';
    else if (open == '{') close = '}';
    else if (open == ')') { close = '('; dir = -1; }
    else if (open == ']') { close = '['; dir = -1; }
    else if (open == '}') { close = '{'; dir = -1; }
    else return 0;
    int depth = 0;
    for (int i = pos; i >= 0 && i < len; i += dir) {
        if (src[i] == open && dir == 1) depth++;
        if (src[i] == close && dir == 1) {
            depth--;
            if (depth == 0) {
                *out = i;
                return 1;
            }
        }
        if (dir == -1) {
            if (src[i] == src[pos]) {
                depth++;
            } else if (src[i] == close) {
                depth--;
                if (depth == 0) {
                    *out = i;
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* ================= symbols ================= */

const char *studio_symbol_kind_name(int kind) {
    if (kind == 0) return "function";
    if (kind == 1) return "struct";
    if (kind == 2) return "enum";
    if (kind == 3) return "define";
    if (kind == 4) return "typedef";
    return "symbol";
}

static CPLUS_NULLABLE char *studio_line_text(const char *src, int len, int line_no, int *out_len) {
    int ln = 1;
    int i = 0;
    while (i < len && ln < line_no) {
        if (src[i] == '\n') ln++;
        i++;
    }
    int s = i;
    while (i < len && src[i] != '\n') i++;
    if (out_len != NULL) *out_len = i - s;
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc((size_t)(i - s) + 1);
    if (buf == NULL) return NULL;
    memcpy(buf, src + s, (size_t)(i - s));
    buf[i - s] = '\0';
    return buf;
}

int studio_symbols(const char *src, int len, StudioSymbol *out, int max_syms) {
    if (src == NULL || out == NULL) return 0;
    int n = 0;
    int line_no = 1;
    int i = 0;
    int depth = 0;
    while (i <= len && n < max_syms) {
        int ls = i;
        while (i < len && src[i] != '\n') i++;
        int le = i;
        int line_len = le - ls;
        char line[1024];
        int take = line_len < 1023 ? line_len : 1023;
        if (take > 0) memcpy(line, src + ls, (size_t)take);
        line[take] = '\0';
        int next_i = i < len ? i + 1 : i + 1;

        /* trim leading whitespace */
        int p = 0;
        while (p < take && (line[p] == ' ' || line[p] == '\t')) p++;
        char *t = line + p;

        if (t[0] != '\0' && t[0] != '/' && t[0] != '*' && t[0] != '#') {
            StudioToken toks[96];
            int nt = studio_lex(t, (int)strlen(t), toks, 96);
            if (nt > 0) {
                StudioSymbol sym;
                memset(&sym, 0, sizeof sym);
                int found = 0;
                if (depth == 0) {
                    /* top-level declaration */
                    int first = toks[0].kind == TK_PLAIN ? -1 : toks[0].kind;
                    (void)first;
                    /* locate first '(' that is preceded by an identifier */
                    int paren = -1;
                    for (int k = 1; k < nt; k++) {
                        if (toks[k].kind == TK_PUNCT && toks[k].len == 1 && t[toks[k].start] == '(') {
                            int prev = k - 1;
                            if (prev >= 0 && (toks[prev].kind == TK_FUNC || toks[prev].kind == TK_PLAIN || toks[prev].kind == TK_TYPE || toks[prev].kind == TK_KEYWORD)) {
                                paren = k;
                                break;
                            }
                        }
                    }
                    /* function definition: closing ')' followed by '{' on the same line */
                    if (paren >= 0) {
                        int close = -1;
                        for (int k = paren; k < nt; k++) {
                            if (toks[k].kind == TK_PUNCT && t[toks[k].start] == ')') close = k;
                        }
                        int brace = 0;
                        if (close >= 0) {
                            for (int k = nt - 1; k > close; k--) {
                                if (t[toks[k].start] == '{') { brace = 1; break; }
                            }
                        }
                        char *name_kw = t + toks[paren - 1].start;
                        int name_len = toks[paren - 1].len;
                        char nm[96];
                        if (name_len > 95) name_len = 95;
                        memcpy(nm, name_kw, (size_t)name_len);
                        nm[name_len] = '\0';
                        int skip = strcmp(nm, "if") == 0 || strcmp(nm, "for") == 0 || strcmp(nm, "while") == 0 ||
                                   strcmp(nm, "switch") == 0 || strcmp(nm, "return") == 0 || strcmp(nm, "sizeof") == 0;
                        if (brace && !skip) {
                            snprintf(sym.name, sizeof sym.name, "%s", nm);
                            int sig_len = (int)strlen(t);
                            if (sig_len > 150) sig_len = 150;
                            memcpy(sym.signature, t, (size_t)sig_len);
                            sym.signature[sig_len] = '\0';
                            studio_sanitize_line(sym.signature);
                            sym.kind = 0;
                            sym.line = line_no;
                            sym.col = toks[paren - 1].start + 1;
                            found = 1;
                        }
                    }
                    /* struct / class / enum / typedef */
                    if (!found) {
                        if (strncmp(t, "typedef struct", 14) == 0 || strncmp(t, "struct ", 7) == 0 ||
                            strncmp(t, "typedef enum", 12) == 0 || strncmp(t, "enum ", 5) == 0 ||
                            strncmp(t, "class ", 6) == 0) {
                            int kind = 1;
                            if (strstr(t, "enum") != NULL) kind = 2;
                            if (strncmp(t, "typedef ", 8) == 0) kind = 4;
                            /* name: identifier following the keyword, else identifier before ';' or '{' */
                            char kwbuf[96];
                            int kwlen = 0;
                            int kp = 0;
                            if (strncmp(t, "typedef ", 8) == 0) kp = 8;
                            while (t[kp] == ' ') kp++;
                            while (t[kp] != '\0' && t[kp] != ' ' && t[kp] != '{' && t[kp] != ';' && kwlen < 95) {
                                kwbuf[kwlen++] = t[kp++];
                            }
                            kwbuf[kwlen] = '\0';
                            while (t[kp] == ' ') kp++;
                            int nstart = -1;
                            int nlen = 0;
                            if (studio_ident_start((unsigned char)t[kp])) {
                                nstart = kp;
                                while (studio_ident_char((unsigned char)t[kp + nlen])) nlen++;
                            }
                            if (nstart < 0) {
                                /* anonymous: look for identifier after '}' on this line or a following line */
                                const char *same = strchr(t, '}');
                                if (same != NULL) {
                                    const char *q = same + 1;
                                    while (*q == ' ' || *q == '\t') q++;
                                    int k2 = 0;
                                    while (studio_ident_char((unsigned char)q[k2])) k2++;
                                    if (k2 > 0) {
                                        char nm2[96];
                                        int c2 = k2 < 95 ? k2 : 95;
                                        memcpy(nm2, q, (size_t)c2);
                                        nm2[c2] = '\0';
                                        snprintf(sym.name, sizeof sym.name, "%s", nm2);
                                        snprintf(sym.signature, sizeof sym.signature, "%s %s", kwbuf, nm2);
                                        sym.kind = kind;
                                        sym.line = line_no;
                                        sym.col = p + 1;
                                        found = 1;
                                    }
                                }
                            }
                            if (!found && nstart < 0) {
                                int j = next_i;
                                int guard = 0;
                                while (j < len && guard < 200) {
                                    int ls2 = j;
                                    while (j < len && src[j] != '\n') j++;
                                    int ll2 = j - ls2;
                                    char lbuf[512];
                                    int t2 = ll2 < 511 ? ll2 : 511;
                                    memcpy(lbuf, src + ls2, (size_t)t2);
                                    lbuf[t2] = '\0';
                                    char *q = lbuf;
                                    while (*q == ' ' || *q == '\t') q++;
                                    if (*q == '}') {
                                        q++;
                                        while (*q == ' ' || *q == '\t') q++;
                                        int k2 = 0;
                                        while (studio_ident_char((unsigned char)q[k2])) k2++;
                                        if (k2 > 0) {
                                            char nm2[96];
                                            int c2 = k2 < 95 ? k2 : 95;
                                            memcpy(nm2, q, (size_t)c2);
                                            nm2[c2] = '\0';
                                            snprintf(sym.name, sizeof sym.name, "%s", nm2);
                                            snprintf(sym.signature, sizeof sym.signature, "%s %s", kwbuf, nm2);
                                            sym.kind = kind;
                                            sym.line = line_no;
                                            sym.col = p + 1;
                                            found = 1;
                                        }
                                        break;
                                    }
                                    j++;
                                    guard++;
                                }
                            } else if (nlen > 0) {
                                char nm2[96];
                                int c2 = nlen < 95 ? nlen : 95;
                                memcpy(nm2, t + nstart, (size_t)c2);
                                nm2[c2] = '\0';
                                snprintf(sym.name, sizeof sym.name, "%s", nm2);
                                int sig_len = (int)strlen(t);
                                if (sig_len > 150) sig_len = 150;
                                memcpy(sym.signature, t, (size_t)sig_len);
                                sym.signature[sig_len] = '\0';
                                studio_sanitize_line(sym.signature);
                                sym.kind = kind;
                                sym.line = line_no;
                                sym.col = p + nstart + 1;
                                found = 1;
                            }
                        }
                    }
                }
                /* track brace depth for the next line */
                for (int k = 0; k < nt; k++) {
                    if (toks[k].kind == TK_PUNCT && toks[k].len == 1) {
                        char ch = t[toks[k].start];
                        if (ch == '{') depth++;
                        else if (ch == '}') {
                            depth--;
                            if (depth < 0) depth = 0;
                        }
                    }
                }
                if (found) {
                    out[n] = sym;
                    n++;
                }
            }
        } else if (t[0] == '#') {
            if (strncmp(t, "#define", 7) == 0) {
                char *q = t + 7;
                while (*q == ' ' || *q == '\t') q++;
                int k = 0;
                while (studio_ident_char((unsigned char)q[k])) k++;
                if (k > 0 && n < max_syms) {
                    StudioSymbol sym;
                    memset(&sym, 0, sizeof sym);
                    int c = k < 95 ? k : 95;
                    memcpy(sym.name, q, (size_t)c);
                    sym.name[c] = '\0';
                    memcpy(sym.signature, t, (size_t)(strlen(t) < 150 ? strlen(t) : 150));
                    sym.signature[strlen(t) < 150 ? strlen(t) : 150] = '\0';
                    studio_sanitize_line(sym.signature);
                    sym.kind = 3;
                    sym.line = line_no;
                    sym.col = p + 1;
                    out[n] = sym;
                    n++;
                }
            }
        }
        if (i >= len) break;
        i = next_i;
        line_no++;
    }
    return n;
}

/* ================= diagnostics ================= */

const char *studio_cplus(void) {
    static char cached[CSA_MAX_PATH];
    if (cached[0] != '\0') return cached;
    const char *e = getenv("CPLUS");
    if (e != NULL && e[0] != '\0') {
        snprintf(cached, sizeof cached, "%s", e);
        return cached;
    }
    const char *home = getenv("HOME");
    char cand[CSA_MAX_PATH];
    cand[0] = '\0';
    if (home != NULL) snprintf(cand, sizeof cand, "%s/.capy/work/cplus-sdk/bin/c+", home);
    if (cand[0] != '\0' && access(cand, X_OK) == 0) {
        snprintf(cached, sizeof cached, "%s", cand);
        return cached;
    }
    CPLUS_NULLABLE FILE *p = popen("command -v c+ 2>/dev/null", "r");
    if (p != NULL) {
        if (fgets(cached, (int)sizeof cached, p) != NULL) studio_sanitize_line(cached);
        pclose(p);
    }
    if (cached[0] != '/') snprintf(cached, sizeof cached, "c+");
    return cached;
}

static int studio_all_digits(const char *s, int len) {
    if (len <= 0) return 0;
    for (int i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
    }
    return 1;
}

int studio_parse_diagnostics(const char *out, const char *base_dir, StudioDiag *diags, int max_diags) {
    if (out == NULL || diags == NULL) return 0;
    int n = 0;
    int i = 0;
    int olen = (int)strlen(out);
    while (i < olen && n < max_diags) {
        int ls = i;
        while (i < olen && out[i] != '\n') i++;
        int le = i;
        int ll = le - ls;
        char line[2048];
        int take = ll < 2047 ? ll : 2047;
        memcpy(line, out + ls, (size_t)take);
        line[take] = '\0';
        if (i < olen) i++;
        studio_sanitize_line(line);
        if (line[0] == '\0') continue;

        int sev = 0;
        const char *mark = NULL;
        const char *m1 = strstr(line, ": error: ");
        const char *m2 = strstr(line, ": fatal error: ");
        const char *m3 = strstr(line, ": warning: ");
        const char *m4 = strstr(line, ": note: ");
        if (m2 != NULL) { sev = 1; mark = m2; }
        else if (m1 != NULL) { sev = 1; mark = m1; }
        else if (m3 != NULL) { sev = 2; mark = m3; }
        else if (m4 != NULL) { sev = 3; mark = m4; }
        if (mark == NULL) {
            /* clang-style summary or C+ warning without a location */
            if (strncmp(line, "error: ", 7) == 0) {
                sev = 1;
                if (n < max_diags) {
                    StudioDiag dg;
                    memset(&dg, 0, sizeof dg);
                    snprintf(dg.file, sizeof dg.file, "%s", base_dir != NULL ? base_dir : "");
                    dg.line = 0;
                    dg.col = 0;
                    dg.severity = sev;
                    snprintf(dg.message, sizeof dg.message, "%s", line + 7);
                    diags[n++] = dg;
                }
            }
            continue;
        }
        int plen = (int)(mark - line);
        /* split prefix file:line:col */
        char prefix[1024];
        int ptake = plen < 1023 ? plen : 1023;
        memcpy(prefix, line, (size_t)ptake);
        prefix[ptake] = '\0';
        int line_no = 0;
        int col_no = 1;
        char file[CSA_MAX_PATH];
        file[0] = '\0';

        int c2 = -1;
        int c1 = -1;
        for (int k = ptake - 1; k >= 0; k--) {
            if (prefix[k] == ':') {
                if (c2 < 0) c2 = k;
                else { c1 = k; break; }
            }
        }
        int ok_loc = 0;
        if (c1 >= 0 && c2 >= 0 && studio_all_digits(prefix + c2 + 1, ptake - c2 - 1)) {
            col_no = atoi(prefix + c2 + 1);
            int lstart = c1 + 1;
            if (studio_all_digits(prefix + lstart, c2 - lstart)) {
                line_no = atoi(prefix + lstart);
                int ccc = c1;
                while (ccc > 0 && prefix[ccc - 1] == ':') ccc--;
                int fcopy = ccc < CSA_MAX_PATH - 1 ? ccc : CSA_MAX_PATH - 1;
                memcpy(file, prefix, (size_t)fcopy);
                file[fcopy] = '\0';
                ok_loc = line_no > 0;
            }
        }
        if (!ok_loc && c2 >= 0 && studio_all_digits(prefix + c2 + 1, ptake - c2 - 1)) {
            /* file:line: message */
            line_no = atoi(prefix + c2 + 1);
            col_no = 1;
            int fcopy = c2 < CSA_MAX_PATH - 1 ? c2 : CSA_MAX_PATH - 1;
            memcpy(file, prefix, (size_t)fcopy);
            file[fcopy] = '\0';
            ok_loc = line_no > 0;
        }
        if (!ok_loc) continue;
        StudioDiag dg;
        memset(&dg, 0, sizeof dg);
        if (file[0] == '/') snprintf(dg.file, sizeof dg.file, "%s", file);
        else studio_join_path(dg.file, (int)sizeof dg.file, base_dir != NULL ? base_dir : "", file);
        dg.line = line_no;
        dg.col = col_no;
        dg.severity = sev;
        const char *msg = mark + 2;
        while (*msg == ' ') msg++;
        /* skip the severity word and a following ": " */
        const char *colon = strstr(msg, ": ");
        if (colon != NULL) msg = colon + 2;
        snprintf(dg.message, sizeof dg.message, "%s", msg);
        if (n < max_diags) diags[n++] = dg;
    }
    return n;
}

void studio_diag_print(const StudioDiag *d, int json) {
    if (d == NULL) return;
    const char *sev = d->severity == 1 ? "error" : (d->severity == 2 ? "warning" : "note");
    if (json) {
        char ef[CSA_MAX_PATH * 2];
        char em[1024];
        studio_json_escape(d->file, ef, (int)sizeof ef);
        studio_json_escape(d->message, em, (int)sizeof em);
        printf("{\"file\":\"%s\",\"line\":%d,\"col\":%d,\"severity\":\"%s\",\"message\":\"%s\"}\n",
               ef, d->line, d->col, sev, em);
    } else {
        printf("%s:%d:%d: %s: %s\n", d->file, d->line, d->col, sev, d->message);
    }
}

int studio_run_check(const char *file_or_dir, const char *base_dir, StudioDiag *diags, int max_diags, char *raw, int raw_cap) {
    if (diags == NULL) return 0;
    if (raw != NULL && raw_cap > 0) raw[0] = '\0';
    char cmd[1024];
    struct stat st;
    const char *cplus = studio_cplus();
    if (stat(file_or_dir, &st) == 0 && S_ISDIR(st.st_mode)) {
        StudioConfig cfg;
        studio_config_load(file_or_dir, &cfg);
        snprintf(cmd, sizeof cmd, "cd '%s' && %s 2>&1", file_or_dir, cfg.build_cmd);
    } else {
        char cwd[CSA_MAX_PATH];
        cwd[0] = '\0';
        if (base_dir != NULL) snprintf(cwd, sizeof cwd, "%s", base_dir);
        else {
            snprintf(cwd, sizeof cwd, "%s", file_or_dir);
            char *slash = strrchr(cwd, '/');
            if (slash != NULL) *slash = '\0';
            else cwd[0] = '\0';
        }
        if (cwd[0] != '\0') snprintf(cmd, sizeof cmd, "cd '%s' && '%s' check '%s' --default --no-werror 2>&1", cwd, cplus, file_or_dir);
        else snprintf(cmd, sizeof cmd, "'%s' check '%s' --default --no-werror 2>&1", cplus, file_or_dir);
    }
    char *out = (char *)malloc(CSA_PROC_CAP);
    if (out == NULL) return 0;
    int exit_code = 0;
    studio_run_capture(NULL, cmd, out, CSA_PROC_CAP, &exit_code, 60000);
    if (raw != NULL && raw_cap > 0) snprintf(raw, (size_t)raw_cap, "%s", out);
    const char *parse_dir = base_dir;
    if (parse_dir == NULL && stat(file_or_dir, &st) == 0 && S_ISDIR(st.st_mode)) parse_dir = file_or_dir;
    int n = studio_parse_diagnostics(out, parse_dir, diags, max_diags);
    free(out);
    return n;
}

/* ================= JSON helpers ================= */

int studio_json_escape(const char *in, char *out, int out_cap) {
    if (out == NULL || out_cap <= 0) return 0;
    out[0] = '\0';
    if (in == NULL) return 0;
    int o = 0;
    for (int i = 0; in[i] != '\0'; i++) {
        unsigned char c = (unsigned char)in[i];
        char tmp[8];
        if (c == '"') snprintf(tmp, sizeof tmp, "\\\"");
        else if (c == '\\') snprintf(tmp, sizeof tmp, "\\\\");
        else if (c == '\n') snprintf(tmp, sizeof tmp, "\\n");
        else if (c == '\r') snprintf(tmp, sizeof tmp, "\\r");
        else if (c == '\t') snprintf(tmp, sizeof tmp, "\\t");
        else if (c < 0x20) snprintf(tmp, sizeof tmp, "\\u%04x", (unsigned)c);
        else snprintf(tmp, sizeof tmp, "%c", (char)c);
        int tl = (int)strlen(tmp);
        if (o + tl >= out_cap) break;
        memcpy(out + o, tmp, (size_t)tl);
        o += tl;
        out[o] = '\0';
    }
    return o;
}

const char *studio_skip_ws(const char *p) {
    if (p == NULL) return NULL;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

const char *studio_json_skip_value(const char *p) {
    if (p == NULL) return NULL;
    p = studio_skip_ws(p);
    if (*p == '"') {
        p++;
        while (*p != '\0') {
            if (*p == '\\' && p[1] != '\0') p += 2;
            else if (*p == '"') return p + 1;
            else p++;
        }
        return p;
    }
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p != '\0') {
            if (*p == '"') {
                p = studio_json_skip_value(p);
                if (p == NULL) return NULL;
                continue;
            }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                depth--;
                if (depth == 0) return p + 1;
            }
            p++;
        }
        return p;
    }
    while (*p != '\0' && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') p++;
    return p;
}

static const char *studio_json_find_key(const char *json, const char *key) {
    if (json == NULL || key == NULL) return NULL;
    char pat[160];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    size_t pl = strlen(pat);
    const char *p = json;
    while ((p = strstr(p, pat)) != NULL) {
        const char *q = studio_skip_ws(p + pl);
        if (q != NULL && *q == ':') return q + 1;
        p += pl;
    }
    return NULL;
}

int studio_json_get_int(const char *json, const char *key, int *out) {
    const char *v = studio_json_find_key(json, key);
    if (v == NULL) return 0;
    v = studio_skip_ws(v);
    if (*v != '-' && (*v < '0' || *v > '9')) return 0;
    char tmp[32];
    int k = 0;
    while ((*v == '-' || (*v >= '0' && *v <= '9')) && k < 31) tmp[k++] = *v++;
    tmp[k] = '\0';
    if (out != NULL) *out = atoi(tmp);
    return 1;
}

int studio_json_get_string(const char *json, const char *key, char *out, int out_cap) {
    if (out == NULL || out_cap <= 0) return 0;
    out[0] = '\0';
    const char *v = studio_json_find_key(json, key);
    if (v == NULL) return 0;
    v = studio_skip_ws(v);
    if (*v != '"') return 0;
    v++;
    int o = 0;
    while (*v != '\0' && *v != '"') {
        char c = *v;
        if (c == '\\' && v[1] != '\0') {
            v++;
            char e = *v;
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else if (e == '"') c = '"';
            else if (e == '\\') c = '\\';
            else if (e == '/') c = '/';
            else if (e == 'u') {
                unsigned code = 0;
                for (int h = 1; h <= 4; h++) {
                    char hc = v[h];
                    code <<= 4;
                    if (hc >= '0' && hc <= '9') code |= (unsigned)(hc - '0');
                    else if (hc >= 'a' && hc <= 'f') code |= (unsigned)(hc - 'a' + 10);
                    else if (hc >= 'A' && hc <= 'F') code |= (unsigned)(hc - 'A' + 10);
                }
                v += 4;
                if (code < 0x80) c = (char)code;
                else c = '?';
            } else c = e;
        }
        if (o + 2 < out_cap) {
            out[o++] = c;
            out[o] = '\0';
        }
        v++;
    }
    out[o] = '\0';
    return 1;
}

int studio_json_get_raw(const char *json, const char *key, char *out, int out_cap) {
    if (out == NULL || out_cap <= 0) return 0;
    out[0] = '\0';
    const char *v = studio_json_find_key(json, key);
    if (v == NULL) return 0;
    v = studio_skip_ws(v);
    const char *e = studio_json_skip_value(v);
    if (e == NULL) return 0;
    int n = (int)(e - v);
    if (n > out_cap - 1) n = out_cap - 1;
    memcpy(out, v, (size_t)n);
    out[n] = '\0';
    return 1;
}

/* ================= themes ================= */

static const StudioTheme CSA_THEMES[3] = {
    {
        "dark",
        {30, 32, 40}, {23, 25, 32}, {35, 38, 48}, {48, 52, 64}, {220, 223, 228},
        {130, 136, 150}, {97, 175, 239}, {198, 120, 221}, {55, 66, 92}, {255, 255, 255},
        {198, 120, 221}, {229, 192, 123}, {152, 195, 121}, {209, 154, 102}, {120, 126, 140},
        {86, 182, 194}, {97, 175, 239}, {170, 178, 190}, {224, 108, 117}, {229, 192, 123}, {152, 195, 121}
    },
    {
        "midnight",
        {15, 22, 38}, {11, 17, 30}, {22, 32, 52}, {34, 48, 76}, {214, 222, 235},
        {120, 138, 165}, {86, 156, 214}, {199, 146, 234}, {40, 62, 100}, {255, 255, 255},
        {199, 146, 234}, {110, 190, 220}, {140, 200, 130}, {230, 170, 100}, {100, 118, 145},
        {230, 170, 100}, {86, 156, 214}, {170, 180, 200}, {240, 100, 110}, {240, 200, 110}, {130, 210, 140}
    },
    {
        "paper",
        {247, 245, 240}, {235, 232, 225}, {250, 248, 243}, {205, 200, 190}, {40, 42, 48},
        {120, 120, 128}, {56, 120, 190}, {150, 80, 170}, {214, 224, 240}, {20, 20, 24},
        {160, 60, 160}, {180, 110, 40}, {40, 130, 80}, {170, 100, 40}, {150, 150, 140},
        {150, 80, 40}, {40, 100, 180}, {90, 90, 100}, {190, 60, 60}, {150, 110, 20}, {40, 130, 80}
    }
};

int studio_theme_count(void) {
    return 3;
}

const StudioTheme *studio_theme_get(int index) {
    if (index < 0 || index >= 3) index = 0;
    return &CSA_THEMES[index];
}

int studio_theme_find(const char *name) {
    if (name == NULL) return 0;
    for (int i = 0; i < 3; i++) {
        if (strcmp(CSA_THEMES[i].name, name) == 0) return i;
    }
    return -1;
}

void studio_theme_print(const StudioTheme *t) {
    if (t == NULL) return;
    printf("theme=%s\n", t->name);
    printf("bg=%d,%d,%d panel=%d,%d,%d text=%d,%d,%d accent=%d,%d,%d\n",
           t->bg[0], t->bg[1], t->bg[2], t->panel[0], t->panel[1], t->panel[2],
           t->text[0], t->text[1], t->text[2], t->accent[0], t->accent[1], t->accent[2]);
    printf("syntax=keyword:%d,%d,%d type:%d,%d,%d string:%d,%d,%d number:%d,%d,%d comment:%d,%d,%d preproc:%d,%d,%d function:%d,%d,%d\n",
           t->syn_kw[0], t->syn_kw[1], t->syn_kw[2], t->syn_type[0], t->syn_type[1], t->syn_type[2],
           t->syn_str[0], t->syn_str[1], t->syn_str[2], t->syn_num[0], t->syn_num[1], t->syn_num[2],
           t->syn_com[0], t->syn_com[1], t->syn_com[2], t->syn_pre[0], t->syn_pre[1], t->syn_pre[2],
           t->syn_fn[0], t->syn_fn[1], t->syn_fn[2]);
    printf("status=error:%d,%d,%d warning:%d,%d,%d ok:%d,%d,%d\n",
           t->err[0], t->err[1], t->err[2], t->warn[0], t->warn[1], t->warn[2], t->ok[0], t->ok[1], t->ok[2]);
}

/* ================= project config ================= */

static int studio_file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static int studio_dir_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int studio_config_load(const char *dir, StudioConfig *cfg) {
    if (cfg == NULL) return 0;
    memset(cfg, 0, sizeof(StudioConfig));
    if (dir == NULL) dir = ".";
    snprintf(cfg->dir, sizeof cfg->dir, "%s", dir);
    snprintf(cfg->name, sizeof cfg->name, "%s", studio_basename(dir));
    snprintf(cfg->theme, sizeof cfg->theme, "dark");
    char path[CSA_MAX_PATH];
    studio_join_path(path, (int)sizeof path, dir, ".cstudio.json");
    int found = 0;
    if (studio_file_exists(path)) found = 1;
    else {
        studio_join_path(path, (int)sizeof path, dir, ".cstudio/config");
        if (studio_file_exists(path)) found = 1;
    }
    if (found) {
        int len = 0;
        CPLUS_NULLABLE char *buf = studio_slurp(path, &len);
        if (buf != NULL) {
            studio_json_get_string(buf, "name", cfg->name, (int)sizeof cfg->name);
            studio_json_get_string(buf, "entry", cfg->entry, (int)sizeof cfg->entry);
            studio_json_get_string(buf, "build", cfg->build_cmd, (int)sizeof cfg->build_cmd);
            studio_json_get_string(buf, "test", cfg->test_cmd, (int)sizeof cfg->test_cmd);
            studio_json_get_string(buf, "lsp", cfg->lsp_cmd, (int)sizeof cfg->lsp_cmd);
            studio_json_get_string(buf, "theme", cfg->theme, (int)sizeof cfg->theme);
            free(buf);
        }
    }
    if (cfg->entry[0] == '\0') {
        studio_join_path(path, (int)sizeof path, dir, "src/main.cp");
        if (studio_file_exists(path)) snprintf(cfg->entry, sizeof cfg->entry, "src/main.cp");
        else {
            studio_join_path(path, (int)sizeof path, dir, "main.cp");
            if (studio_file_exists(path)) snprintf(cfg->entry, sizeof cfg->entry, "main.cp");
        }
    }
    if (cfg->build_cmd[0] == '\0') {
        studio_join_path(path, (int)sizeof path, dir, "build.sh");
        if (studio_file_exists(path)) snprintf(cfg->build_cmd, sizeof cfg->build_cmd, "./build.sh");
        else if (cfg->entry[0] != '\0') snprintf(cfg->build_cmd, sizeof cfg->build_cmd, "c+ build %s -o bin/app", cfg->entry);
        else snprintf(cfg->build_cmd, sizeof cfg->build_cmd, "true");
    }
    if (cfg->test_cmd[0] == '\0') {
        studio_join_path(path, (int)sizeof path, dir, "test.sh");
        if (studio_file_exists(path)) snprintf(cfg->test_cmd, sizeof cfg->test_cmd, "./test.sh");
        else {
            studio_join_path(path, (int)sizeof path, dir, "tests");
            if (studio_dir_exists(path)) snprintf(cfg->test_cmd, sizeof cfg->test_cmd, "python3 -m unittest discover -s tests");
            else snprintf(cfg->test_cmd, sizeof cfg->test_cmd, "true");
        }
    }
    return 1;
}

void studio_config_print(const StudioConfig *cfg) {
    if (cfg == NULL) return;
    printf("name=%s\n", cfg->name);
    printf("dir=%s\n", cfg->dir);
    printf("entry=%s\n", cfg->entry);
    printf("build=%s\n", cfg->build_cmd);
    printf("test=%s\n", cfg->test_cmd);
    printf("lsp=%s\n", cfg->lsp_cmd[0] != '\0' ? cfg->lsp_cmd : "(built-in)");
    printf("theme=%s\n", cfg->theme);
}

/* ================= project scan + search ================= */

static int studio_skip_dir(const char *name) {
    if (name[0] == '.') return 1;
    if (strcmp(name, "bin") == 0 || strcmp(name, "dist") == 0 || strcmp(name, "build") == 0) return 1;
    if (strcmp(name, "node_modules") == 0 || strcmp(name, "__pycache__") == 0) return 1;
    if (strcmp(name, "target") == 0 || strcmp(name, ".git") == 0) return 1;
    return 0;
}

static void studio_scan_rec(const char *root, const char *rel, char files[][CSA_MAX_PATH], int *count, int max_files) {
    char full[CSA_MAX_PATH];
    studio_join_path(full, (int)sizeof full, root, rel[0] != '\0' ? rel : ".");
    CPLUS_NULLABLE DIR *dp = opendir(full);
    if (dp == NULL) return;
    char names[512][160];
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL && n < 512) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        snprintf(names[n], sizeof names[n], "%s", ent->d_name);
        n++;
    }
    closedir(dp);
    /* insertion sort names */
    for (int a = 1; a < n; a++) {
        char key[160];
        snprintf(key, sizeof key, "%s", names[a]);
        int b = a - 1;
        while (b >= 0 && strcmp(names[b], key) > 0) {
            snprintf(names[b + 1], sizeof names[b + 1], "%s", names[b]);
            b--;
        }
        snprintf(names[b + 1], sizeof names[b + 1], "%s", key);
    }
    for (int a = 0; a < n && *count < max_files; a++) {
        char child_rel[CSA_MAX_PATH];
        char child_full[CSA_MAX_PATH];
        if (rel[0] != '\0') studio_join_path(child_rel, (int)sizeof child_rel, rel, names[a]);
        else snprintf(child_rel, sizeof child_rel, "%s", names[a]);
        studio_join_path(child_full, (int)sizeof child_full, root, child_rel);
        struct stat st;
        if (stat(child_full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (studio_skip_dir(names[a])) continue;
            studio_scan_rec(root, child_rel, files, count, max_files);
        } else if (S_ISREG(st.st_mode)) {
            if (st.st_size > 4 * 1024 * 1024) continue;
            snprintf(files[*count], CSA_MAX_PATH, "%s", child_rel);
            (*count)++;
        }
    }
}

int studio_scan_project_flat(const char *dir, char files[][CSA_MAX_PATH], int max_files) {
    if (dir == NULL || files == NULL) return 0;
    int count = 0;
    studio_scan_rec(dir, "", files, &count, max_files);
    return count;
}

static int studio_file_is_text(const char *path) {
    static const char *const exts[] = {
        ".cp", ".hp", ".h", ".c", ".md", ".txt", ".json", ".sh", ".py", ".ps1", ".yml", ".yaml", ".toml", ".cfg", ".ini", ".html", ".css", ".js", ".m", NULL
    };
    for (int i = 0; exts[i] != NULL; i++) {
        if (studio_ends_with(path, exts[i])) return 1;
    }
    return 0;
}

int studio_search_project(const char *dir, const char *query, char *out, int out_cap, int *hits) {
    if (hits != NULL) *hits = 0;
    if (dir == NULL || query == NULL || out == NULL || out_cap <= 0) return 0;
    out[0] = '\0';
    int ql = (int)strlen(query);
    if (ql <= 0) return 0;
    static char files[CSA_MAX_FILES][CSA_MAX_PATH];
    int n = studio_scan_project_flat(dir, files, CSA_MAX_FILES);
    int o = 0;
    int total = 0;
    for (int i = 0; i < n; i++) {
        if (!studio_file_is_text(files[i])) continue;
        char full[CSA_MAX_PATH];
        studio_join_path(full, (int)sizeof full, dir, files[i]);
        int len = 0;
        CPLUS_NULLABLE char *buf = studio_slurp(full, &len);
        if (buf == NULL) continue;
        int line_no = 1;
        int p = 0;
        while (p <= len) {
            int ls = p;
            while (p < len && buf[p] != '\n') p++;
            int ll = p - ls;
            int match = 0;
            if (ll >= ql) {
                for (int k = 0; k + ql <= ll; k++) {
                    int m = 0;
                    while (m < ql && studio_char_lower((unsigned char)buf[ls + k + m]) == studio_char_lower((unsigned char)query[m])) m++;
                    if (m == ql) {
                        match = 1;
                        break;
                    }
                }
            }
            if (match) {
                char snippet[240];
                int take = ll < 200 ? ll : 200;
                memcpy(snippet, buf + ls, (size_t)take);
                snippet[take] = '\0';
                studio_sanitize_line(snippet);
                char rec[512];
                snprintf(rec, sizeof rec, "%s:%d: %s\n", files[i], line_no, snippet);
                int rl = (int)strlen(rec);
                if (o + rl < out_cap - 1) {
                    memcpy(out + o, rec, (size_t)rl);
                    o += rl;
                    out[o] = '\0';
                }
                total++;
                if (total >= 500) break;
            }
            if (p >= len) break;
            p++;
            line_no++;
        }
        free(buf);
        if (total >= 500) break;
    }
    if (hits != NULL) *hits = total;
    return total;
}
