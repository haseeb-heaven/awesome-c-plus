/* code-editor wasm facade — the browser build's view of the shared core.
 *
 * It includes the same src/editor_core.hp classes the native GTK4 editor uses
 * (TextBuffer, UndoHistory, TextSearch, LanguageMap, SyntaxHighlighter) and
 * exposes them as a small stateful facade the C wrapper
 * (wasm/editor_wasm.c) re-exports to web/code-editor.js:
 *
 *   documents       up to 8 buffers with names, language detection per name
 *   editing         insert / erase / replace, undo / redo
 *   search          literal find, backward find, count, index, replace-all
 *   go to line      line/column <-> offset
 *   rendering       visible rows as text + one highlight style byte per cell
 *
 * No file IO: the page loads samples and downloads saved documents itself.
 */
#include "../src/editor_core.hp"

#define EDT_WASM_MAX_DOCS 8
#define EDT_WASM_LINE_MAX 2048

class EditorCore {
    CPLUS_NULLABLE TextBuffer *bufs[EDT_WASM_MAX_DOCS];
    CPLUS_NULLABLE UndoHistory *hists[EDT_WASM_MAX_DOCS];
    CPLUS_NULLABLE char *names[EDT_WASM_MAX_DOCS];
    CPLUS_NULLABLE int *states[EDT_WASM_MAX_DOCS];
    int state_count[EDT_WASM_MAX_DOCS];
    int state_version[EDT_WASM_MAX_DOCS];
    int versions[EDT_WASM_MAX_DOCS];
    int langs[EDT_WASM_MAX_DOCS];
    int count;
    int active;
    TextSearch search;
    LanguageMap languages;
    SyntaxHighlighter highlighter;

    EditorCore(void) {
        self->count = 0;
        self->active = 0;
    }

    void drop(void) {
        int i;
        for (i = 0; i < self->count; i++) {
            if (self->bufs[i] != nullptr) {
                self->bufs[i]->drop();
                free(self->bufs[i]);
                self->bufs[i] = nullptr;
            }
            if (self->hists[i] != nullptr) {
                self->hists[i]->drop();
                free(self->hists[i]);
                self->hists[i] = nullptr;
            }
            if (self->names[i] != nullptr) {
                free(self->names[i]);
                self->names[i] = nullptr;
            }
            if (self->states[i] != nullptr) {
                free(self->states[i]);
                self->states[i] = nullptr;
            }
        }
        self->count = 0;
    }

    char *dup_string(const char *text) {
        int n = text == nullptr ? 0 : (int)strlen(text);
        char *copy = (char *)malloc((size_t)n + 1u);
        if (copy == nullptr)
            return nullptr;
        if (n > 0)
            memcpy(copy, text, (size_t)n);
        copy[n] = 0;
        return copy;
    }

    CPLUS_NULLABLE TextBuffer *buffer_at(int idx) {
        if (idx < 0 || idx >= self->count)
            return nullptr;
        return self->bufs[idx];
    }

    int init(void) {
        if (self->count != 0)
            return self->count;
        return 0;
    }

    int doc_count(void) { return self->count; }
    int active_doc(void) { return self->active; }

    int select_doc(int idx) {
        if (idx < 0 || idx >= self->count)
            return 0;
        self->active = idx;
        return 1;
    }

    int new_doc(const char *name, const char *text, int len) {
        int idx;
        TextBuffer *buf;
        UndoHistory *hist;
        if (self->count >= EDT_WASM_MAX_DOCS)
            return -1;
        idx = self->count;
        buf = (TextBuffer *)calloc(1, sizeof(TextBuffer));
        hist = (UndoHistory *)calloc(1, sizeof(UndoHistory));
        if (buf == nullptr || hist == nullptr) {
            if (buf != nullptr)
                free(buf);
            if (hist != nullptr)
                free(hist);
            return -1;
        }
        self->bufs[idx] = buf;
        self->hists[idx] = hist;
        self->names[idx] = self->dup_string(name != nullptr ? name : "Untitled");
        self->states[idx] = nullptr;
        self->state_count[idx] = 0;
        self->state_version[idx] = -1;
        self->versions[idx] = 0;
        self->langs[idx] = self->languages.from_path(name);
        if (text != nullptr && len > 0)
            buf->set(text, len);
        self->count++;
        self->active = idx;
        return idx;
    }

    int close_doc(int idx) {
        int i;
        if (idx < 0 || idx >= self->count)
            return 0;
        if (self->bufs[idx] != nullptr) {
            self->bufs[idx]->drop();
            free(self->bufs[idx]);
        }
        if (self->hists[idx] != nullptr) {
            self->hists[idx]->drop();
            free(self->hists[idx]);
        }
        if (self->names[idx] != nullptr)
            free(self->names[idx]);
        if (self->states[idx] != nullptr)
            free(self->states[idx]);
        for (i = idx + 1; i < self->count; i++) {
            self->bufs[i - 1] = self->bufs[i];
            self->hists[i - 1] = self->hists[i];
            self->names[i - 1] = self->names[i];
            self->states[i - 1] = self->states[i];
            self->state_count[i - 1] = self->state_count[i];
            self->state_version[i - 1] = self->state_version[i];
            self->versions[i - 1] = self->versions[i];
            self->langs[i - 1] = self->langs[i];
        }
        self->count--;
        if (self->active >= self->count)
            self->active = self->count > 0 ? self->count - 1 : 0;
        return 1;
    }

    const char *doc_name(int idx) {
        if (idx < 0 || idx >= self->count || self->names[idx] == nullptr)
            return "";
        return self->names[idx];
    }

    const char *doc_text(int idx) {
        TextBuffer *b = self->buffer_at(idx);
        if (b == nullptr)
            return "";
        return b->c_str();
    }

    int doc_len(int idx) {
        TextBuffer *b = self->buffer_at(idx);
        return b == nullptr ? 0 : b->length();
    }

    const char *doc_lang(int idx) {
        if (idx < 0 || idx >= self->count)
            return "plain";
        return self->languages.id_string(self->langs[idx]);
    }

    const char *doc_lang_name(int idx) {
        if (idx < 0 || idx >= self->count)
            return "Plain Text";
        return self->languages.display_name(self->langs[idx]);
    }

    int doc_lang_id(int idx) {
        if (idx < 0 || idx >= self->count)
            return EDT_LANG_PLAIN;
        return self->langs[idx];
    }

    int line_count(int idx) {
        TextBuffer *b = self->buffer_at(idx);
        return b == nullptr ? 0 : b->line_count();
    }

    int touch(int idx) {
        if (idx < 0 || idx >= self->count)
            return 0;
        self->versions[idx]++;
        return 1;
    }

    int do_insert(int idx, int offset, const char *text, int len) {
        TextBuffer *b = self->buffer_at(idx);
        UndoHistory *h;
        if (b == nullptr || text == nullptr || len <= 0)
            return 0;
        h = self->hists[idx];
        if (h->apply_insert(b, offset, text, len)) {
            self->touch(idx);
            return offset + len;
        }
        return 0;
    }

    int do_erase(int idx, int offset, int len) {
        TextBuffer *b = self->buffer_at(idx);
        UndoHistory *h;
        if (b == nullptr || len <= 0)
            return 0;
        h = self->hists[idx];
        if (h->apply_erase(b, offset, len)) {
            self->touch(idx);
            return offset;
        }
        return offset;
    }

    int do_replace(int idx, int offset, int len, const char *text, int tlen) {
        TextBuffer *b = self->buffer_at(idx);
        UndoHistory *h;
        if (b == nullptr)
            return 0;
        h = self->hists[idx];
        h->replace_span(b, offset, len, text, tlen);
        self->touch(idx);
        return offset + tlen;
    }

    int do_undo(int idx) {
        TextBuffer *b = self->buffer_at(idx);
        UndoHistory *h;
        int at;
        if (b == nullptr)
            return -1;
        h = self->hists[idx];
        at = h->undo(b);
        if (at >= 0)
            self->touch(idx);
        return at;
    }

    int do_redo(int idx) {
        TextBuffer *b = self->buffer_at(idx);
        UndoHistory *h;
        int at;
        if (b == nullptr)
            return -1;
        h = self->hists[idx];
        at = h->redo(b);
        if (at >= 0)
            self->touch(idx);
        return at;
    }

    int can_undo(int idx) {
        if (idx < 0 || idx >= self->count)
            return 0;
        return self->hists[idx]->can_undo();
    }

    int can_redo(int idx) {
        if (idx < 0 || idx >= self->count)
            return 0;
        return self->hists[idx]->can_redo();
    }

    int find(int idx, const char *query, int from, int flags) {
        TextBuffer *b = self->buffer_at(idx);
        if (b == nullptr)
            return -1;
        return self->search.find_forward(b, query, from, flags);
    }

    int find_back(int idx, const char *query, int before, int flags) {
        TextBuffer *b = self->buffer_at(idx);
        if (b == nullptr)
            return -1;
        return self->search.find_backward(b, query, before, flags);
    }

    int count_matches(int idx, const char *query, int flags) {
        TextBuffer *b = self->buffer_at(idx);
        if (b == nullptr)
            return 0;
        return self->search.count(b, query, flags);
    }

    int index_of(int idx, const char *query, int offset, int flags) {
        TextBuffer *b = self->buffer_at(idx);
        if (b == nullptr)
            return 0;
        return self->search.index_of(b, query, offset, flags);
    }

    int replace_all(int idx, const char *query, const char *repl, int flags) {
        TextBuffer *b = self->buffer_at(idx);
        UndoHistory *h;
        int n;
        if (b == nullptr)
            return 0;
        h = self->hists[idx];
        n = h->replace_all(b, query, repl, flags);
        if (n > 0)
            self->touch(idx);
        return n;
    }

    int line_of(int idx, int offset) {
        TextBuffer *b = self->buffer_at(idx);
        return b == nullptr ? 0 : b->line_of_offset(offset);
    }

    int col_of(int idx, int offset) {
        TextBuffer *b = self->buffer_at(idx);
        return b == nullptr ? 0 : b->column_of_offset(offset);
    }

    int offset_at(int idx, int line, int col) {
        TextBuffer *b = self->buffer_at(idx);
        return b == nullptr ? 0 : b->offset_at(line, col);
    }

    /* Rebuilds the per-line highlighter state cache for document `idx`. */
    void ensure_states(int idx) {
        TextBuffer *b = self->buffer_at(idx);
        int lines;
        int i;
        int state = 0;
        int *arr;
        char line[EDT_WASM_LINE_MAX];
        unsigned char styles[EDT_WASM_LINE_MAX];
        if (b == nullptr)
            return;
        lines = b->line_count();
        if (self->state_version[idx] == self->versions[idx] &&
            self->state_count[idx] == lines && self->states[idx] != nullptr)
            return;
        arr = (int *)realloc((void *)self->states[idx],
                             (size_t)(lines + 1) * sizeof(int));
        if (arr == nullptr)
            return;
        self->states[idx] = arr;
        for (i = 0; i < lines; i++) {
            int n = b->copy_line(i, line, EDT_WASM_LINE_MAX);
            self->states[idx][i] = state;
            if (n > EDT_WASM_LINE_MAX - 1)
                n = EDT_WASM_LINE_MAX - 1;
            state = self->highlighter.classify_line(self->langs[idx], line, n,
                                                    state, styles);
        }
        self->states[idx][lines] = state;
        self->state_count[idx] = lines;
        self->state_version[idx] = self->versions[idx];
    }

    /* Fills `rows` visible lines from `first_line`: each row is `cols`
     * characters padded with spaces in out_text (stride cols + 1, NUL
     * terminated per row) and cols style bytes in out_styles. Returns how
     * many rows hold document text. */
    int render(int idx, int first_line, int rows, int cols, char *out_text,
               unsigned char *out_styles) {
        TextBuffer *b = self->buffer_at(idx);
        int r;
        int written = 0;
        char line[EDT_WASM_LINE_MAX];
        unsigned char styles[EDT_WASM_LINE_MAX];
        if (b == nullptr || out_text == nullptr || out_styles == nullptr)
            return 0;
        if (cols < 1 || rows < 1)
            return 0;
        if (cols > EDT_WASM_LINE_MAX - 1)
            cols = EDT_WASM_LINE_MAX - 1;
        self->ensure_states(idx);
        for (r = 0; r < rows; r++) {
            int line_index = first_line + r;
            int stride = cols + 1;
            int k;
            int n;
            int state = 0;
            char *row = out_text + r * stride;
            unsigned char *st = out_styles + r * cols;
            for (k = 0; k < cols; k++) {
                row[k] = ' ';
                st[k] = EDT_STYLE_PLAIN;
            }
            row[cols] = 0;
            if (line_index < 0 || line_index >= b->line_count())
                continue;
            if (self->states[idx] != nullptr && line_index < self->state_count[idx])
                state = self->states[idx][line_index];
            n = b->copy_line(line_index, line, EDT_WASM_LINE_MAX);
            if (n > cols)
                n = cols;
            self->highlighter.classify_line(self->langs[idx], line, n, state,
                                            styles);
            for (k = 0; k < n; k++) {
                row[k] = line[k];
                st[k] = styles[k];
            }
            written++;
        }
        return written;
    }
};

static EditorCore g_core;

int edt_init(void) { return g_core.init() + 1; }
int edt_doc_count(void) { return g_core.doc_count(); }
int edt_active(void) { return g_core.active_doc(); }
int edt_select(int idx) { return g_core.select_doc(idx); }
int edt_new_doc(const char *name, const char *text, int len) {
    return g_core.new_doc(name, text, len);
}
int edt_close_doc(int idx) { return g_core.close_doc(idx); }
const char *edt_doc_name(int idx) { return g_core.doc_name(idx); }
const char *edt_doc_text(int idx) { return g_core.doc_text(idx); }
int edt_doc_len(int idx) { return g_core.doc_len(idx); }
const char *edt_doc_lang(int idx) { return g_core.doc_lang(idx); }
const char *edt_doc_lang_name(int idx) { return g_core.doc_lang_name(idx); }
int edt_doc_lang_id(int idx) { return g_core.doc_lang_id(idx); }
int edt_line_count(int idx) { return g_core.line_count(idx); }
int edt_insert(int idx, int offset, const char *text, int len) {
    return g_core.do_insert(idx, offset, text, len);
}
int edt_erase(int idx, int offset, int len) {
    return g_core.do_erase(idx, offset, len);
}
int edt_replace(int idx, int offset, int len, const char *text, int tlen) {
    return g_core.do_replace(idx, offset, len, text, tlen);
}
int edt_undo(int idx) { return g_core.do_undo(idx); }
int edt_redo(int idx) { return g_core.do_redo(idx); }
int edt_can_undo(int idx) { return g_core.can_undo(idx); }
int edt_can_redo(int idx) { return g_core.can_redo(idx); }
int edt_find(int idx, const char *query, int from, int flags) {
    return g_core.find(idx, query, from, flags);
}
int edt_find_back(int idx, const char *query, int before, int flags) {
    return g_core.find_back(idx, query, before, flags);
}
int edt_count(int idx, const char *query, int flags) {
    return g_core.count_matches(idx, query, flags);
}
int edt_index_of(int idx, const char *query, int offset, int flags) {
    return g_core.index_of(idx, query, offset, flags);
}
int edt_replace_all(int idx, const char *query, const char *repl, int flags) {
    return g_core.replace_all(idx, query, repl, flags);
}
int edt_line_of(int idx, int offset) { return g_core.line_of(idx, offset); }
int edt_col_of(int idx, int offset) { return g_core.col_of(idx, offset); }
int edt_offset_at(int idx, int line, int col) {
    return g_core.offset_at(idx, line, col);
}
int edt_render(int idx, int first_line, int rows, int cols, char *out_text,
               unsigned char *out_styles) {
    return g_core.render(idx, first_line, rows, cols, out_text, out_styles);
}
