/*
 * cody_wasm.cp — WebAssembly wrapper for the Cody code editor.
 *
 * The lowered source is apps/cody/wasm/cody_core_wasm.cp, which compiles the
 * same cody_core.cp the native SDL3 editor uses (piece-table buffer, undo,
 * find/replace + regex, highlighting, line ops, indent detection, bracket
 * matching). Every export below is called by web/cody.js: documents live in
 * the core, the browser draws rows from cp_render() and sends edits back.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include CP_LOWERED_SOURCE

#define CW_MAX_DOCS 8
#define CW_PATH_MAX 256
#define CW_LINE_MAX 4096

#define CW_FIND_ICASE 1
#define CW_FIND_REGEX 2
#define CW_FIND_BACKWARD 4
#define CW_FIND_WRAP 8

typedef struct {
    CodyDoc *doc;
    char path[CW_PATH_MAX];
    int lang;
    char *out;
    uint32_t out_cap;
    uint32_t out_ver;
    int *hl;
    int hl_n;
    uint32_t hl_ver;
} CwDoc;

static CwDoc g_docs[CW_MAX_DOCS];
static int g_ndocs = 0;
static char g_line[CW_LINE_MAX];
static uint8_t g_styles[CW_LINE_MAX];

/* ------------------------------------------------------------- helpers */

static void cw_doc_reset(CwDoc *d) {
    if (d->doc != NULL) cody_doc_free(d->doc);
    if (d->out != NULL) free(d->out);
    if (d->hl != NULL) free(d->hl);
    memset(d, 0, sizeof(*d));
}

static CwDoc *cw_at(int idx) {
    if (idx < 0 || idx >= g_ndocs) return NULL;
    if (g_docs[idx].doc == NULL) return NULL;
    return &g_docs[idx];
}

/* Highlight state before each line, rebuilt whenever the document changes. */
static void cw_hl_ensure(CwDoc *d) {
    if (d->hl_ver == d->doc->version && d->hl != NULL) return;
    int n = (int)cody_line_count(d->doc);
    int *arr = (int *)realloc(d->hl, (size_t)(n + 1) * sizeof(int));
    if (arr == NULL) return;
    d->hl = arr;
    d->hl_n = n;
    int state = 0;
    for (int i = 0; i < n; i++) {
        d->hl[i] = state;
        uint32_t ls = cody_line_start(d->doc, (uint32_t)i);
        uint32_t le = cody_line_end(d->doc, (uint32_t)i);
        uint32_t len = le - ls;
        if (len > CW_LINE_MAX - 1) len = CW_LINE_MAX - 1;
        cody_copy_range(d->doc, ls, len, g_line, CW_LINE_MAX);
        cody_hl_line((CodyLang)d->lang, g_line, (int)len, state, g_styles, &state);
    }
    d->hl[n] = state;
    d->hl_ver = d->doc->version;
}

/* ------------------------------------------------------------- exports */

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    for (int i = 0; i < g_ndocs; i++) cw_doc_reset(&g_docs[i]);
    g_ndocs = 0;
    return 1;
}

__attribute__((export_name("cp_alloc"))) void *cp_wasm_alloc(unsigned int bytes) { return malloc((size_t)bytes + 1); }
__attribute__((export_name("cp_free"))) void cp_wasm_free(void *p) { free(p); }

__attribute__((export_name("cp_doc_count"))) int cp_wasm_doc_count(void) { return g_ndocs; }

__attribute__((export_name("cp_open_doc"))) int cp_wasm_open_doc(const char *path, const char *text, int len) {
    if (g_ndocs >= CW_MAX_DOCS) return -1;
    CwDoc *d = &g_docs[g_ndocs];
    memset(d, 0, sizeof(*d));
    d->doc = cody_doc_new();
    if (d->doc == NULL) return -1;
    if (len > 0 && text != NULL) cody_doc_set_text(d->doc, text, (uint32_t)len);
    if (path != NULL) {
        snprintf(d->path, sizeof(d->path), "%s", path);
    }
    d->lang = (int)cody_lang_from_path(d->path);
    if (d->lang == (int)CODY_LANG_TEXT && d->doc->total_len > 2) {
        char head[80];
        uint32_t n = d->doc->total_len < sizeof(head) ? d->doc->total_len : (uint32_t)sizeof(head);
        n = cody_copy_range(d->doc, 0, n, head, (uint32_t)sizeof(head));
        d->lang = (int)cody_lang_detect(d->path, head, n);
    }
    g_ndocs++;
    return g_ndocs - 1;
}

__attribute__((export_name("cp_close_doc"))) void cp_wasm_close_doc(int idx) {
    if (idx < 0 || idx >= g_ndocs) return;
    cw_doc_reset(&g_docs[idx]);
    for (int i = idx + 1; i < g_ndocs; i++) g_docs[i - 1] = g_docs[i];
    g_ndocs--;
    memset(&g_docs[g_ndocs], 0, sizeof(CwDoc));
}

__attribute__((export_name("cp_doc_len"))) int cp_wasm_doc_len(int idx) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : (int)d->doc->total_len;
}

__attribute__((export_name("cp_doc_version"))) int cp_wasm_doc_version(int idx) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : (int)d->doc->version;
}

__attribute__((export_name("cp_text_ptr"))) const char *cp_wasm_text_ptr(int idx) {
    CwDoc *d = cw_at(idx);
    if (d == NULL) return "";
    if (d->out == NULL || d->out_cap < d->doc->total_len + 1 || d->out_ver != d->doc->version) {
        uint32_t cap = d->doc->total_len + 1;
        if (cap < 64) cap = 64;
        char *nb = (char *)realloc(d->out, cap);
        if (nb == NULL) return "";
        d->out = nb;
        d->out_cap = cap;
        cody_to_string(d->doc, d->out, cap);
        d->out_ver = d->doc->version;
    }
    return d->out;
}

__attribute__((export_name("cp_insert"))) int cp_wasm_insert(int idx, int pos, const char *text, int len) {
    CwDoc *d = cw_at(idx);
    if (d == NULL) return 0;
    return cody_insert(d->doc, (uint32_t)pos, text, (uint32_t)len);
}

__attribute__((export_name("cp_delete"))) int cp_wasm_delete(int idx, int pos, int len) {
    CwDoc *d = cw_at(idx);
    if (d == NULL) return 0;
    return cody_delete(d->doc, (uint32_t)pos, (uint32_t)len);
}

__attribute__((export_name("cp_undo"))) int cp_wasm_undo(int idx) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : cody_undo(d->doc);
}

__attribute__((export_name("cp_redo"))) int cp_wasm_redo(int idx) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : cody_redo(d->doc);
}

__attribute__((export_name("cp_can_undo"))) int cp_wasm_can_undo(int idx) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : cody_can_undo(d->doc);
}

__attribute__((export_name("cp_can_redo"))) int cp_wasm_can_redo(int idx) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : cody_can_redo(d->doc);
}

__attribute__((export_name("cp_line_count"))) int cp_wasm_line_count(int idx) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : (int)cody_line_count(d->doc);
}

__attribute__((export_name("cp_line_of"))) int cp_wasm_line_of(int idx, int pos) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : (int)cody_line_of(d->doc, (uint32_t)pos);
}

__attribute__((export_name("cp_line_start"))) int cp_wasm_line_start(int idx, int line) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : (int)cody_line_start(d->doc, (uint32_t)line);
}

__attribute__((export_name("cp_line_end"))) int cp_wasm_line_end(int idx, int line) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : (int)cody_line_end(d->doc, (uint32_t)line);
}

/* Byte offset of the start of a 1-based line + column. */
__attribute__((export_name("cp_goto"))) int cp_wasm_goto(int idx, int line, int col) {
    CwDoc *d = cw_at(idx);
    if (d == NULL) return 0;
    int n = (int)cody_line_count(d->doc);
    if (line < 1) line = 1;
    if (line > n) line = n;
    if (col < 0) col = 0;
    uint32_t ls = cody_line_start(d->doc, (uint32_t)(line - 1));
    uint32_t le = cody_line_end(d->doc, (uint32_t)(line - 1));
    uint32_t pos = ls + (uint32_t)col;
    if (pos > le) pos = le;
    if (pos > d->doc->total_len) pos = d->doc->total_len;
    return (int)pos;
}

/* Copy one line's bytes into out (NUL-terminated); returns the byte length. */
__attribute__((export_name("cp_line_text"))) int cp_wasm_line_text(int idx, int line, char *out, int cap) {
    CwDoc *d = cw_at(idx);
    if (d == NULL || out == NULL || cap <= 0) return 0;
    int n = (int)cody_line_count(d->doc);
    if (line < 0 || line >= n) { out[0] = '\0'; return 0; }
    uint32_t ls = cody_line_start(d->doc, (uint32_t)line);
    uint32_t le = cody_line_end(d->doc, (uint32_t)line);
    uint32_t len = le - ls;
    if (len > (uint32_t)cap - 1) len = (uint32_t)cap - 1;
    len = cody_copy_range(d->doc, ls, len, out, (uint32_t)cap);
    out[len] = '\0';
    return (int)len;
}

/*
 * Render `rows` display rows starting at `top_line`. Each row is exactly
 * `cols` cells: printable text (tabs expanded to spaces, padded) plus one
 * highlight style byte per cell. Returns the number of document rows written.
 */
__attribute__((export_name("cp_render"))) int cp_wasm_render(int idx, int top_line, int rows, int cols, char *out_text, uint8_t *out_styles) {
    CwDoc *d = cw_at(idx);
    if (d == NULL || cols <= 0 || rows <= 0) return 0;
    if (cols > CW_LINE_MAX) cols = CW_LINE_MAX;
    cw_hl_ensure(d);
    int n = (int)cody_line_count(d->doc);
    int written = 0;
    for (int r = 0; r < rows; r++) {
        char *trow = out_text + (size_t)r * (size_t)cols;
        uint8_t *srow = out_styles + (size_t)r * (size_t)cols;
        memset(trow, ' ', (size_t)cols);
        memset(srow, 0, (size_t)cols);
        int line = top_line + r;
        if (line < 0 || line >= n) continue;
        written++;
        uint32_t ls = cody_line_start(d->doc, (uint32_t)line);
        uint32_t le = cody_line_end(d->doc, (uint32_t)line);
        uint32_t len = le - ls;
        if (len > CW_LINE_MAX - 1) len = CW_LINE_MAX - 1;
        cody_copy_range(d->doc, ls, len, g_line, CW_LINE_MAX);
        int state = (d->hl != NULL && line < d->hl_n) ? d->hl[line] : 0;
        int state_out = state;
        cody_hl_line((CodyLang)d->lang, g_line, (int)len, state, g_styles, &state_out);
        int c = 0;
        for (uint32_t k = 0; k < len && c < cols; k++) {
            unsigned char ch = (unsigned char)g_line[k];
            uint8_t st = g_styles[k];
            if (ch == '\t') {
                int tw = 4 - (c % 4);
                for (int j = 0; j < tw && c < cols; j++) {
                    trow[c] = ' ';
                    srow[c] = 0;
                    c++;
                }
                continue;
            }
            if (ch < 32 || ch > 126) ch = ' ';
            trow[c] = (char)ch;
            srow[c] = st;
            c++;
        }
    }
    return written;
}

/* Find: flags = CW_FIND_ICASE | CW_FIND_REGEX | CW_FIND_BACKWARD | CW_FIND_WRAP.
 * out_i32 receives [pos, len, index, total, ok]. */
__attribute__((export_name("cp_find"))) int cp_wasm_find(int idx, const char *q, int from, int flags, int *out_i32) {
    CwDoc *d = cw_at(idx);
    if (out_i32 != NULL) { out_i32[0] = 0; out_i32[1] = 0; out_i32[2] = 0; out_i32[3] = 0; out_i32[4] = 0; }
    if (d == NULL || q == NULL || q[0] == '\0') return 0;
    int icase = (flags & CW_FIND_ICASE) ? 1 : 0;
    int backward = (flags & CW_FIND_BACKWARD) ? 1 : 0;
    int wrap = (flags & CW_FIND_WRAP) ? 1 : 0;
    if (flags & CW_FIND_REGEX) {
        if (!cody_regex_valid(q)) return 0;
        CodyRegexMatch rm;
        if (!cody_regex_find_from(d->doc, q, (uint32_t)from, backward, wrap, icase, &rm)) return 0;
        if (out_i32 != NULL) {
            out_i32[0] = (int)rm.pos;
            out_i32[1] = (int)rm.len;
            out_i32[2] = rm.index;
            out_i32[3] = rm.total;
            out_i32[4] = 1;
        }
        return 1;
    }
    CodyMatch m;
    if (!cody_find_from(d->doc, q, (uint32_t)from, backward, wrap, icase, &m)) return 0;
    if (out_i32 != NULL) {
        out_i32[0] = (int)m.pos;
        out_i32[1] = (int)m.len;
        out_i32[2] = m.index;
        out_i32[3] = m.total;
        out_i32[4] = 1;
    }
    return 1;
}

__attribute__((export_name("cp_count"))) int cp_wasm_count(int idx, const char *q, int flags) {
    CwDoc *d = cw_at(idx);
    if (d == NULL || q == NULL || q[0] == '\0') return 0;
    int icase = (flags & CW_FIND_ICASE) ? 1 : 0;
    if (flags & CW_FIND_REGEX) {
        if (!cody_regex_valid(q)) return 0;
        return cody_regex_count(d->doc, q, icase);
    }
    return cody_count_matches(d->doc, q, icase);
}

/* Replace one (all == 0) or every match; returns the number of replacements. */
__attribute__((export_name("cp_replace"))) int cp_wasm_replace(int idx, const char *q, const char *repl, int flags, int all) {
    CwDoc *d = cw_at(idx);
    if (d == NULL || q == NULL || q[0] == '\0') return 0;
    int icase = (flags & CW_FIND_ICASE) ? 1 : 0;
    int regex = (flags & CW_FIND_REGEX) ? 1 : 0;
    if (regex && !cody_regex_valid(q)) return 0;
    if (all) {
        if (regex) return cody_regex_replace_all(d->doc, q, repl != NULL ? repl : "", icase);
        return cody_replace_all(d->doc, q, repl != NULL ? repl : "", icase);
    }
    int before = regex ? cody_regex_count(d->doc, q, icase) : cody_count_matches(d->doc, q, icase);
    if (before <= 0) return 0;
    int after = 0;
    if (regex) {
        after = cody_regex_replace_one(d->doc, 0, q, repl != NULL ? repl : "", icase);
        if (!after) {
            CodyRegexMatch rm;
            if (cody_regex_find_from(d->doc, q, 0, 0, 0, icase, &rm)) after = cody_regex_replace_one(d->doc, rm.pos, q, repl != NULL ? repl : "", icase);
        }
    } else {
        CodyMatch m;
        if (cody_find_from(d->doc, q, 0, 0, 1, icase, &m)) after = cody_replace_one(d->doc, m.pos, q, repl != NULL ? repl : "");
    }
    return after;
}

/* Line operation on [lo, hi) byte range; out_i32 receives the new selection. */
__attribute__((export_name("cp_lineop"))) int cp_wasm_lineop(int idx, int op, int lo, int hi, int tab_width, int *out_i32) {
    CwDoc *d = cw_at(idx);
    if (d == NULL) return 0;
    uint32_t olo = (uint32_t)lo, ohi = (uint32_t)hi;
    int ok = cody_line_op(d->doc, op, (uint32_t)lo, (uint32_t)hi, cody_comment_prefix(d->path), tab_width, &olo, &ohi);
    if (out_i32 != NULL) {
        out_i32[0] = (int)olo;
        out_i32[1] = (int)ohi;
    }
    return ok;
}

__attribute__((export_name("cp_indent"))) int cp_wasm_indent(int idx, int *out_i32) {
    CwDoc *d = cw_at(idx);
    if (d == NULL) return 0;
    int tabs = 0, width = 4;
    int r = cody_doc_indent(d->doc, &tabs, &width);
    if (out_i32 != NULL) {
        out_i32[0] = tabs;
        out_i32[1] = width;
    }
    return r;
}

__attribute__((export_name("cp_bracket"))) int cp_wasm_bracket(int idx, int pos, int *out_i32) {
    CwDoc *d = cw_at(idx);
    if (out_i32 != NULL) { out_i32[0] = 0; out_i32[1] = 0; }
    if (d == NULL) return 0;
    uint32_t o = 0, c = 0;
    int ok = cody_match_bracket(d->doc, (uint32_t)pos, &o, &c);
    if (ok && out_i32 != NULL) {
        out_i32[0] = (int)o;
        out_i32[1] = (int)c;
    }
    return ok;
}

__attribute__((export_name("cp_stats"))) void cp_wasm_stats(int idx, int *out_i32) {
    CwDoc *d = cw_at(idx);
    if (out_i32 == NULL) return;
    out_i32[0] = 0; out_i32[1] = 0; out_i32[2] = 0;
    if (d == NULL) return;
    int lines = 0, words = 0, chars = 0;
    cody_doc_stats(d->doc, &lines, &words, &chars);
    out_i32[0] = lines;
    out_i32[1] = words;
    out_i32[2] = chars;
}

__attribute__((export_name("cp_lang"))) int cp_wasm_lang(int idx) {
    CwDoc *d = cw_at(idx);
    return d == NULL ? 0 : d->lang;
}

__attribute__((export_name("cp_lang_name"))) const char *cp_wasm_lang_name(int lang) {
    return cody_lang_name((CodyLang)lang);
}

__attribute__((export_name("cp_detect_lang"))) int cp_wasm_detect_lang(const char *path) {
    return (int)cody_lang_detect(path, "", 0);
}
