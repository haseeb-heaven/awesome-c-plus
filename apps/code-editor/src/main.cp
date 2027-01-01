/* C+ code editor — GTK4 + GtkSourceView desktop editor in Modern C+.
 *
 *   Interactive:  code-editor [options] [file ...]
 *   Headless:     code-editor --selftest
 *   Smoke:        code-editor --smoke <data-dir> <sample> <saved> <shot> [light-shot] [explorer-root]
 *
 * The window, tabs, explorer, find/replace bar, go-to-line bar and status bar
 * come from the thin GTK4 shell in gtk4_ui.c (through gtk_app.hp). Every editor
 * decision — find/replace matching, go-to-line offsets, language detection,
 * undo grouping for replace-all, status text, shortcuts and the theme — lives
 * in this C+ class and in the shared editor_core.hp classes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cplus/cplus.h"
#include "editor_core.hp"
#include "gtk_app.hp"

#define EDT_WASM_BENCH_LINE 512

/* argv is a pointer parameter with an unverifiable extent, so a direct
 * subscript is rejected by the C+ analyser. Copy the slot out instead. */
static const char *argument(int argc, char **argv, int index) {
    const char *value = "";
    if (index < 0 || index >= argc)
        return "";
    __builtin_memcpy(&value, argv + index, sizeof(value));
    return value != (const char *)0 ? value : "";
}

static void on_action(void *userdata, int action);

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

class CodeEditorApp {
    EditorShell shell;
    TextBuffer scratch;
    TextSearch search;
    UndoHistory history;
    LanguageMap langs;
    char theme_name[16];
    int last_match;
    int last_match_len;
    int last_total;
    int last_index;
    int last_replaced;
    int last_goto_line;
    int selftest_failed;
    int selftest_passed;

    CodeEditorApp(void) {
        strcpy(self->theme_name, "light");
        self->last_match = -1;
        self->last_match_len = 0;
        self->last_total = 0;
        self->last_index = 0;
        self->last_replaced = 0;
        self->last_goto_line = 0;
        self->selftest_failed = 0;
        self->selftest_passed = 0;
    }

    /* ------------------------------------------------------------ helpers */

    void basename_of(char *out, int cap, const char *path) {
        int n;
        int i;
        int start = 0;
        int k = 0;
        if (cap <= 0)
            return;
        out[0] = 0;
        if (path == nullptr)
            return;
        n = (int)strlen(path);
        for (i = 0; i < n; i++) {
            if (path[i] == '/')
                start = i + 1;
        }
        for (i = start; i < n && k < cap - 1; i++) {
            out[k] = path[i];
            k++;
        }
        out[k] = 0;
    }

    void load_scratch(void) {
        EditorShell *sh = &self->shell;
        const char *text = sh->text();
        self->scratch.set_text(text);
    }

    int find_flags(void) {
        EditorShell *sh = &self->shell;
        int flags = EDT_FIND_WRAP;
        if (sh->find_case_sensitive())
            flags = flags | EDT_FIND_CASE;
        return flags;
    }

    void update_status(void) {
        EditorShell *sh = &self->shell;
        char name[200];
        char left[600];
        char right[300];
        const char *path = sh->current_path();
        int line = sh->cursor_line() + 1;
        int col = sh->cursor_column() + 1;
        int tabs = sh->tab_count();
        int tab = sh->current_tab();
        if (path != (const char *)0 && path[0] != 0)
            self->basename_of(name, (int)sizeof name, path);
        else
            strcpy(name, "Untitled");
        snprintf(left, sizeof left, "%s%s    Ln %d, Col %d",
                 name, sh->is_dirty() ? " *" : "", line, col);
        snprintf(right, sizeof right, "%s  |  %s  |  tab %d/%d",
                 sh->language_name(), sh->current_theme(), tab + 1, tabs);
        sh->set_status(left, right);
        snprintf(left, sizeof left, "%s — C+ code editor", name);
        sh->set_title(left);
    }

    void select_match(int hit, int qlen) {
        EditorShell *sh = &self->shell;
        const char *query = sh->find_query();
        char status[64];
        int total;
        if (hit < 0) {
            sh->set_find_status("no matches");
            self->last_match = -1;
            self->last_match_len = 0;
            self->last_total = 0;
            self->last_index = 0;
            return;
        }
        total = self->search.count(&self->scratch, query,
                                   self->find_flags() & ~EDT_FIND_WRAP);
        self->last_match = hit;
        self->last_match_len = qlen;
        self->last_total = total;
        self->last_index = self->search.index_of(&self->scratch, query, hit, 0);
        snprintf(status, sizeof status, "%d of %d", self->last_index, total);
        sh->set_find_status(status);
        sh->select_range(hit, hit + qlen);
        self->update_status();
    }

    void find_refresh(void) {
        EditorShell *sh = &self->shell;
        const char *query = sh->find_query();
        int qlen = (int)strlen(query);
        int hit;
        if (qlen <= 0) {
            sh->set_find_status("");
            self->last_match = -1;
            self->last_total = 0;
            self->last_index = 0;
            return;
        }
        self->load_scratch();
        hit = self->search.find_forward(&self->scratch, query,
                                        sh->cursor_offset(), self->find_flags());
        if (hit < 0) {
            self->select_match(-1, qlen);
            return;
        }
        self->select_match(hit, qlen);
    }

    void find_step(int forward) {
        EditorShell *sh = &self->shell;
        const char *query = sh->find_query();
        int qlen = (int)strlen(query);
        int cursor;
        int before;
        int hit;
        if (qlen <= 0) {
            sh->show_find_bar(1);
            return;
        }
        self->load_scratch();
        cursor = sh->cursor_offset();
        if (forward) {
            hit = self->search.find_forward(&self->scratch, query, cursor,
                                            self->find_flags());
        } else {
            before = cursor > qlen ? cursor - qlen : 0;
            hit = self->search.find_backward(&self->scratch, query, before,
                                             self->find_flags());
        }
        if (hit < 0) {
            sh->set_find_status("no matches");
            return;
        }
        self->select_match(hit, qlen);
    }

    void replace_one(void) {
        EditorShell *sh = &self->shell;
        const char *query = sh->find_query();
        const char *repl = sh->replace_query();
        int qlen = (int)strlen(query);
        int rlen = (int)strlen(repl);
        int from;
        int current = -1;
        int hit;
        char msg[128];
        if (qlen <= 0) {
            sh->show_find_bar(2);
            return;
        }
        self->load_scratch();
        from = sh->cursor_offset();
        if (from >= qlen) {
            int probe = self->search.find_forward(&self->scratch, query,
                                                  from - qlen, 0);
            if (probe == from - qlen)
                current = probe;
        }
        if (current < 0)
            current = self->search.find_forward(&self->scratch, query, from,
                                                self->find_flags());
        if (current < 0) {
            sh->set_find_status("no matches");
            return;
        }
        sh->replace_range(current, current + qlen, repl);
        self->last_replaced = 1;
        sh->set_find_status("replaced 1");
        self->load_scratch();
        hit = self->search.find_forward(&self->scratch, query, current + rlen,
                                        self->find_flags());
        if (hit >= 0)
            self->select_match(hit, qlen);
        else
            sh->goto_offset(current + rlen);
        snprintf(msg, sizeof msg, "replaced 1 match with \"%s\"", repl);
        sh->append_output(msg);
        self->update_status();
    }

    void replace_all(void) {
        EditorShell *sh = &self->shell;
        const char *query = sh->find_query();
        const char *repl = sh->replace_query();
        char msg[128];
        int n;
        int old_len;
        if ((int)strlen(query) <= 0) {
            sh->show_find_bar(2);
            return;
        }
        self->load_scratch();
        old_len = self->scratch.length();
        n = self->history.replace_all(&self->scratch, query, repl,
                                      self->find_flags() & ~EDT_FIND_WRAP);
        self->last_replaced = n;
        if (n > 0) {
            sh->replace_range(0, old_len, self->scratch.c_str());
            self->load_scratch();
        }
        snprintf(msg, sizeof msg, "replaced %d matches", n);
        sh->set_find_status(msg);
        sh->append_output(msg);
        self->update_status();
    }

    void goto_apply(void) {
        EditorShell *sh = &self->shell;
        const char *query = sh->goto_query();
        int line = atoi(query);
        int total;
        int offset;
        char msg[128];
        if (line <= 0) {
            sh->append_output("go to line: enter a line number above 0");
            return;
        }
        self->load_scratch();
        total = self->scratch.line_count();
        if (line > total)
            line = total;
        offset = self->scratch.offset_at(line - 1, 0);
        self->last_goto_line = line;
        sh->goto_offset(offset);
        sh->show_goto_bar(0);
        snprintf(msg, sizeof msg, "line %d of %d", line, total);
        sh->append_output(msg);
        self->update_status();
    }

    void toggle_theme(void) {
        EditorShell *sh = &self->shell;
        const char *now = sh->current_theme();
        if (strcmp(now, "dark") == 0)
            sh->set_theme("light");
        else
            sh->set_theme("dark");
        strcpy(self->theme_name, sh->current_theme());
        self->update_status();
    }

    void after_load(void) {
        EditorShell *sh = &self->shell;
        char msg[512];
        char name[200];
        const char *path = sh->current_path();
        self->basename_of(name, (int)sizeof name, path);
        self->load_scratch();
        snprintf(msg, sizeof msg, "loaded %s (%d bytes, %d lines, %s)",
                 name, self->scratch.length(), self->scratch.line_count(),
                 sh->language_name());
        sh->append_output(msg);
        sh->set_find_status("");
        self->last_match = -1;
        self->update_status();
    }

    void save_current_with_dialog(void) {
        EditorShell *sh = &self->shell;
        if ((int)strlen(sh->current_path()) > 0) {
            if (sh->save_current()) {
                sh->append_output("Saved.");
                self->update_status();
            } else {
                sh->append_output(sh->error());
            }
        } else {
            sh->show_save_dialog();
        }
    }

    /* --------------------------------------------------------------- actions */

    void handle(int action) {
        EditorShell *sh = &self->shell;
        char msg[256];
        switch (action) {
        case ED_ACTION_NEW:
            sh->new_tab();
            sh->append_output("New buffer.");
            self->last_match = -1;
            self->update_status();
            break;
        case ED_ACTION_OPEN:
            sh->show_open_dialog();
            break;
        case ED_ACTION_SAVE:
            self->save_current_with_dialog();
            break;
        case ED_ACTION_SAVE_AS:
            sh->show_save_dialog();
            break;
        case ED_ACTION_CLOSE_TAB:
            sh->request_close();
            break;
        case ED_ACTION_NEXT_TAB:
            sh->next_tab();
            break;
        case ED_ACTION_PREV_TAB:
            sh->prev_tab();
            break;
        case ED_ACTION_UNDO:
            sh->undo();
            self->update_status();
            break;
        case ED_ACTION_REDO:
            sh->redo();
            self->update_status();
            break;
        case ED_ACTION_FIND:
            sh->show_find_bar(1);
            self->find_refresh();
            break;
        case ED_ACTION_REPLACE:
            sh->show_find_bar(2);
            self->find_refresh();
            break;
        case ED_ACTION_FIND_NEXT:
            self->find_step(1);
            break;
        case ED_ACTION_FIND_PREV:
            self->find_step(0);
            break;
        case ED_ACTION_REPLACE_ONE:
            self->replace_one();
            break;
        case ED_ACTION_REPLACE_ALL:
            self->replace_all();
            break;
        case ED_ACTION_GOTO_LINE:
            sh->show_goto_bar(1);
            break;
        case ED_ACTION_GOTO_APPLY:
            self->goto_apply();
            break;
        case ED_ACTION_THEME:
            self->toggle_theme();
            break;
        case ED_ACTION_TOGGLE_EXPLORER:
            sh->toggle_explorer();
            break;
        case ED_ACTION_ABOUT:
            sh->show_about_dialog();
            break;
        case ED_ACTION_QUIT:
            sh->quit();
            break;
        case ED_ACTION_FILE_LOADED:
            self->after_load();
            break;
        case ED_ACTION_FILE_SAVED:
            snprintf(msg, sizeof msg, "saved %s", sh->current_path());
            sh->append_output(msg);
            self->update_status();
            break;
        case ED_ACTION_TAB_CHANGED:
            sh->set_find_status("");
            self->last_match = -1;
            self->load_scratch();
            self->update_status();
            break;
        case ED_ACTION_CURSOR_MOVED:
            self->update_status();
            break;
        case ED_ACTION_FIND_CHANGED:
            self->find_refresh();
            break;
        case ED_ACTION_DIRTY_CHANGED:
            self->update_status();
            break;
        case ED_ACTION_CONFIRM_SAVE:
            self->save_current_with_dialog();
            sh->close_current_tab();
            self->update_status();
            break;
        case ED_ACTION_CONFIRM_DISCARD:
            sh->close_current_tab();
            self->update_status();
            break;
        default:
            break;
        }
    }

    /* ---------------------------------------------------------------- chrome */

    int build_interface(const char *data_dir, const char *explorer_root) {
        EditorShell *sh = &self->shell;
        int fail = 0;
        fail += sh->set_data_dir(data_dir) ? 0 : 1;
        fail += sh->set_explorer_root(explorer_root) ? 0 : 1;

        fail += sh->add_menu("File", "New", ED_ACTION_NEW) ? 0 : 1;
        fail += sh->add_menu("File", "Open...", ED_ACTION_OPEN) ? 0 : 1;
        fail += sh->add_menu("File", "Save", ED_ACTION_SAVE) ? 0 : 1;
        fail += sh->add_menu("File", "Save As...", ED_ACTION_SAVE_AS) ? 0 : 1;
        fail += sh->add_menu("File", "Close Tab", ED_ACTION_CLOSE_TAB) ? 0 : 1;
        fail += sh->add_menu("File", "Quit", ED_ACTION_QUIT) ? 0 : 1;
        fail += sh->add_menu("Edit", "Undo", ED_ACTION_UNDO) ? 0 : 1;
        fail += sh->add_menu("Edit", "Redo", ED_ACTION_REDO) ? 0 : 1;
        fail += sh->add_menu("Edit", "Find...", ED_ACTION_FIND) ? 0 : 1;
        fail += sh->add_menu("Edit", "Find and Replace...", ED_ACTION_REPLACE) ? 0 : 1;
        fail += sh->add_menu("Edit", "Find Next", ED_ACTION_FIND_NEXT) ? 0 : 1;
        fail += sh->add_menu("Edit", "Find Previous", ED_ACTION_FIND_PREV) ? 0 : 1;
        fail += sh->add_menu("Edit", "Go to Line...", ED_ACTION_GOTO_LINE) ? 0 : 1;
        fail += sh->add_menu("View", "Toggle Theme", ED_ACTION_THEME) ? 0 : 1;
        fail += sh->add_menu("View", "Toggle Explorer", ED_ACTION_TOGGLE_EXPLORER) ? 0 : 1;
        fail += sh->add_menu("Help", "About", ED_ACTION_ABOUT) ? 0 : 1;

        fail += sh->add_toolbar_button("New", ED_ACTION_NEW) ? 0 : 1;
        fail += sh->add_toolbar_button("Open", ED_ACTION_OPEN) ? 0 : 1;
        fail += sh->add_toolbar_button("Save", ED_ACTION_SAVE) ? 0 : 1;
        fail += sh->add_toolbar_button("Find", ED_ACTION_FIND) ? 0 : 1;
        fail += sh->add_toolbar_button("Go To", ED_ACTION_GOTO_LINE) ? 0 : 1;
        fail += sh->add_toolbar_button("Theme", ED_ACTION_THEME) ? 0 : 1;
        return fail;
    }

    /* -------------------------------------------------------------- selftest */

    void check(int cond, const char *name) {
        if (cond) {
            self->selftest_passed++;
            printf("SELFTEST PASS %s\n", name);
        } else {
            self->selftest_failed++;
            printf("SELFTEST FAIL %s\n", name);
        }
    }

    int run_selftest(void) {
        TextBuffer buf = TextBuffer();
        UndoHistory hist = UndoHistory();
        TextSearch ts = TextSearch();
        SyntaxHighlighter hl = SyntaxHighlighter();
        LanguageMap lm = LanguageMap();
        unsigned char styles[256];
        int state;
        int hit;
        int offset;

        buf.set_text("alpha beta\ngamma delta\nepsilon\n");
        self->check(buf.length() == 31, "buffer length");
        self->check(buf.line_count() == 4, "buffer line count");
        self->check(buf.line_start(1) == 11, "line start");
        self->check(buf.line_end(1) == 22, "line end");
        self->check(buf.line_length(2) == 7, "line length");
        self->check(buf.line_of_offset(14) == 1, "line of offset");
        self->check(buf.column_of_offset(14) == 3, "column of offset");
        self->check(buf.offset_at(1, 4) == 15, "offset at line/column");
        self->check(buf.offset_at(9, 0) == buf.length(), "offset clamped to end");

        hist.apply_insert(&buf, 0, "# ", 2);
        self->check(strncmp(buf.c_str(), "# alpha", 7) == 0, "insert at offset");
        hist.undo(&buf);
        self->check(strncmp(buf.c_str(), "alpha", 5) == 0, "undo insert");
        hist.redo(&buf);
        self->check(strncmp(buf.c_str(), "# alpha", 7) == 0, "redo insert");
        hist.undo(&buf);

        hit = ts.find_forward(&buf, "line", 0, 0);
        self->check(hit == -1, "literal search miss");
        hit = ts.find_forward(&buf, "EPSILON", 0, EDT_FIND_CASE);
        self->check(hit == -1, "case-sensitive miss");
        hit = ts.find_forward(&buf, "EPSILON", 0, 0);
        self->check(hit == 23, "case-insensitive hit");
        self->check(ts.count(&buf, "a", 0) == 6, "match count");
        self->check(ts.index_of(&buf, "a", 0, 0) == 1, "match index");
        hit = ts.find_backward(&buf, "a", 11, EDT_FIND_WRAP);
        self->check(hit == 9, "backward wrap");
        hit = ts.find_forward(&buf, "beta", 0, EDT_FIND_WHOLE_WORD);
        self->check(hit == 6, "whole word hit");
        self->check(ts.find_forward(&buf, "lph", 0, EDT_FIND_WHOLE_WORD) == -1,
                    "whole word rejects substring");

        self->check(hist.replace_all(&buf, "a", "4", 0) == 6, "replace all count");
        self->check(strchr(buf.c_str(), 'a') == nullptr, "replace all applied");
        for (int i = 0; i < 6; i++)
            hist.undo(&buf);
        self->check(ts.count(&buf, "a", 0) == 6, "replace all undo restores");
        for (int i = 0; i < 6; i++)
            hist.redo(&buf);
        self->check(ts.count(&buf, "a", 0) == 0, "replace all redo");

        self->check(lm.from_path("src/main.cp") == EDT_LANG_CPLUS, "detect .cp");
        self->check(lm.from_path("a/b.hp") == EDT_LANG_CPLUS, "detect .hp");
        self->check(lm.from_path("tool.py") == EDT_LANG_PYTHON, "detect .py");
        self->check(lm.from_path("app.js") == EDT_LANG_JS, "detect .js");
        self->check(lm.from_path("data.json") == EDT_LANG_JSON, "detect .json");
        self->check(lm.from_path("README.md") == EDT_LANG_MARKDOWN, "detect .md");
        self->check(lm.from_path("run.sh") == EDT_LANG_SHELL, "detect .sh");
        self->check(lm.from_path("notes.txt") == EDT_LANG_PLAIN, "detect .txt");
        self->check(strcmp(lm.id_string(EDT_LANG_CPLUS), "cplus") == 0,
                    "language id");
        self->check(strcmp(lm.display_name(EDT_LANG_PYTHON), "Python") == 0,
                    "language name");

        state = hl.classify_line(EDT_LANG_CPLUS, "int main(void) { // hi", 21, 0,
                                 styles);
        self->check(styles[0] == EDT_STYLE_TYPE, "cplus type style");
        self->check(styles[4] == EDT_STYLE_FUNC, "cplus function style");
        self->check(styles[17] == EDT_STYLE_COMMENT, "cplus line comment");
        state = hl.classify_line(EDT_LANG_CPLUS, "/* open", 7, 0, styles);
        self->check(state == 1, "cplus block comment opens");
        self->check(styles[0] == EDT_STYLE_COMMENT, "cplus block comment style");
        state = hl.classify_line(EDT_LANG_CPLUS, " still */ return 0;", 19, state,
                                 styles);
        self->check(state == 0, "cplus block comment closes");
        self->check(styles[10] == EDT_STYLE_KEYWORD, "cplus keyword after comment");
        self->check(styles[17] == EDT_STYLE_NUMBER, "cplus number style");
        hl.classify_line(EDT_LANG_CPLUS, "#define MAX 4", 13, 0, styles);
        self->check(styles[0] == EDT_STYLE_PREPROC, "cplus preprocessor style");
        hl.classify_line(EDT_LANG_CPLUS, "char *s = \"str\";", 16, 0, styles);
        self->check(styles[10] == EDT_STYLE_STRING, "cplus string style");

        state = hl.classify_line(EDT_LANG_PYTHON, "s = \"\"\"doc", 10, 0, styles);
        self->check(state == 1, "python triple quote opens");
        state = hl.classify_line(EDT_LANG_PYTHON, "still doc", 9, state, styles);
        self->check(state == 1, "python triple quote carries");
        state = hl.classify_line(EDT_LANG_PYTHON, "end \"\"\"", 7, state, styles);
        self->check(state == 0, "python triple quote closes");
        hl.classify_line(EDT_LANG_PYTHON, "def run(x):  # note", 19, 0, styles);
        self->check(styles[0] == EDT_STYLE_KEYWORD, "python def keyword");
        self->check(styles[13] == EDT_STYLE_COMMENT, "python comment");

        hl.classify_line(EDT_LANG_JSON, "  \"name\": \"value\",", 18, 0, styles);
        self->check(styles[3] == EDT_STYLE_KEY, "json key style");
        self->check(styles[11] == EDT_STYLE_STRING, "json value style");

        state = hl.classify_line(EDT_LANG_MARKDOWN, "# Title", 7, 0, styles);
        self->check(state == 0 && styles[0] == EDT_STYLE_KEYWORD,
                    "markdown heading");
        state = hl.classify_line(EDT_LANG_MARKDOWN, "```c", 4, 0, styles);
        self->check(state == 1, "markdown fence opens");
        state = hl.classify_line(EDT_LANG_MARKDOWN, "int x;", 6, state, styles);
        self->check(state == 1 && styles[0] == EDT_STYLE_COMMENT,
                    "markdown fence body");

        hl.classify_line(EDT_LANG_JS, "const x = `tpl ${1}`;", 22, 0, styles);
        self->check(styles[0] == EDT_STYLE_KEYWORD, "js const keyword");
        self->check(styles[10] == EDT_STYLE_STRING, "js template string");
        hl.classify_line(EDT_LANG_SHELL, "for f in *.cp; do echo $f; done", 32, 0,
                         styles);
        self->check(styles[0] == EDT_STYLE_KEYWORD, "shell keyword");

        buf.set_text("");
        offset = buf.offset_at(4, 0);
        self->check(offset == 0, "goto line on empty buffer");
        buf.set_text("a\nb\nc\n");
        offset = buf.offset_at(2, 0);
        self->check(offset == 4, "goto line offset");

        printf("SELFTEST passed=%d failed=%d\n", self->selftest_passed,
               self->selftest_failed);
        printf("SELFTEST %d\n", self->selftest_failed);
        return self->selftest_failed == 0 ? 0 : 1;
    }

    /* ------------------------------------------------------------------ smoke */

    int run_smoke(const char *data_dir, const char *sample, const char *saved,
                  const char *shot, const char *light_shot,
                  const char *explorer_root) {
        EditorShell *sh = &self->shell;
        int fail = 0;
        int parts;
        int tab;
        int hit;
        int qlen;
        int ok;

        if (!sh->open("C+ code editor — smoke", 1280, 800)) {
            printf("CODE_EDITOR_SMOKE open=0\n");
            return 1;
        }
        fail += self->build_interface(data_dir, explorer_root);
        sh->set_action_handler(&on_action, self);

        parts = sh->parts();
        printf("part window=%d menubar=%d toolbar=%d tabs=%d editor=%d find=%d status=%d dialogs=%d\n",
               (parts & ED_PART_WINDOW) != 0, (parts & ED_PART_MENUBAR) != 0,
               (parts & ED_PART_TOOLBAR) != 0, (parts & ED_PART_TABS) != 0,
               (parts & ED_PART_EDITOR) != 0, (parts & ED_PART_FIND) != 0,
               (parts & ED_PART_STATUS) != 0, (parts & ED_PART_DIALOGS) != 0);
        if ((parts & ED_PARTS_ALL) != ED_PARTS_ALL)
            fail++;

        tab = sh->open_file(sample);
        if (tab < 0) {
            printf("open_file failed: %s\n", sh->error());
            fail++;
        }
        self->after_load();
        printf("opened=%s length=%d lines=%d lang=%s name=%s\n",
               sh->current_path(), self->scratch.length(),
               self->scratch.line_count(), sh->language_id(),
               sh->language_name());
        if (strcmp(sh->language_id(), "cplus") != 0)
            fail++;
        if (self->scratch.length() <= 0)
            fail++;

        /* find: count and select the first whole-word "class" */
        sh->show_find_bar(1);
        sh->set_find_query("class");
        self->find_refresh();
        printf("find count=%d first=%d index=%d\n", self->last_total,
               self->last_match, self->last_index);
        if (self->last_total < 1 || self->last_match < 0)
            fail++;
        printf("find_cursor offset=%d expect=%d\n", sh->cursor_offset(),
               self->last_match + self->last_match_len);
        if (sh->cursor_offset() != self->last_match + self->last_match_len)
            fail++;

        /* find next moves the selection forward */
        hit = self->last_match;
        self->find_step(1);
        printf("find_next moved=%d from=%d to=%d\n",
               self->last_match > hit ? 1 : 0, hit, self->last_match);
        if (self->last_match <= hit)
            fail++;

        /* replace one: "class" -> "klass", then undo */
        sh->show_find_bar(2);
        sh->set_find_query("class");
        sh->set_replace_query("klass");
        self->find_refresh();
        qlen = 5;
        hit = self->last_match;
        self->replace_one();
        self->load_scratch();
        ok = self->scratch.length() > 0 && self->search.count(&self->scratch, "klass", 0) == 1;
        printf("replace_one replaced=%d klass=%d at=%d\n", self->last_replaced, ok, hit);
        if (!ok)
            fail++;
        self->handle(ED_ACTION_UNDO);
        self->load_scratch();
        printf("undo restored_after_undo=%d\n",
               self->search.count(&self->scratch, "class", 0) >= 1 ? 1 : 0);
        if (self->search.count(&self->scratch, "class", 0) < 1)
            fail++;
        self->handle(ED_ACTION_REDO);
        self->load_scratch();
        printf("redo applied_again=%d\n",
               self->search.count(&self->scratch, "klass", 0) == 1 ? 1 : 0);
        if (self->search.count(&self->scratch, "klass", 0) != 1)
            fail++;
        self->handle(ED_ACTION_UNDO);
        self->load_scratch();

        /* replace all in the core, applied through one shim replace */
        sh->set_find_query("the");
        sh->set_find_query("the");
        self->replace_all();
        self->load_scratch();
        printf("replace_all count=%d remaining=%d\n", self->last_replaced,
               self->search.count(&self->scratch, "the", 0));
        if (self->last_replaced <= 0)
            fail++;
        self->handle(ED_ACTION_UNDO);
        self->load_scratch();
        printf("replace_all undo restored=%d\n",
               self->search.count(&self->scratch, "the", 0));
        if (self->search.count(&self->scratch, "the", 0) < 1)
            fail++;

        /* go to line */
        sh->show_goto_bar(1);
        sh->set_find_query("");
        self->goto_apply_from_text("12");
        printf("goto line=%d cursor_line=%d\n", self->last_goto_line,
               sh->cursor_line() + 1);
        if (self->last_goto_line != 12 || sh->cursor_line() != 11)
            fail++;

        /* second tab: new buffer, type, undo/redo */
        sh->new_tab();
        sh->set_text("int main(void) {\n    return 0;\n}\n", -1);
        sh->goto_offset(sh->length());
        sh->insert_at_cursor("// typed\n");
        self->load_scratch();
        printf("new_tab tabs=%d typed=%d\n", sh->tab_count(),
               strstr(sh->text(), "// typed") != (const char *)0 ? 1 : 0);
        if (sh->tab_count() != 2)
            fail++;
        if (strstr(sh->text(), "// typed") == (const char *)0)
            fail++;
        self->handle(ED_ACTION_UNDO);
        if (strstr(sh->text(), "// typed") != (const char *)0)
            fail++;
        self->handle(ED_ACTION_REDO);

        /* themes */
        sh->set_theme("dark");
        printf("theme dark=%s\n", sh->current_theme());
        if (strcmp(sh->current_theme(), "dark") != 0)
            fail++;
        sh->goto_tab(0);
        sh->mark_clean();
        sh->goto_offset(0);
        sh->set_find_query("class");
        self->find_refresh();
        self->update_status();
        sh->pump(80);
        if (!sh->save_screenshot(shot)) {
            printf("screenshot failed: %s\n", sh->error());
            fail++;
        }
        printf("shot=%s\n", shot);

        if (light_shot != nullptr && light_shot[0] != 0) {
            sh->set_theme("light");
            self->update_status();
            sh->pump(60);
            if (!sh->save_screenshot(light_shot)) {
                printf("light screenshot failed: %s\n", sh->error());
                fail++;
            }
            printf("light_shot=%s\n", light_shot);
            sh->set_theme("dark");
            self->update_status();
        }

        /* save a round trip of the second tab */
        sh->goto_tab(1);
        sh->set_text("saved by the C+ smoke test\nline two\n", -1);
        ok = sh->save_as(saved);
        printf("saved=%s ok=%d bytes=%d\n", saved, ok, sh->length());
        if (!ok)
            fail++;

        /* close the clean second tab and confirm the first stays open */
        sh->goto_tab(1);
        sh->close_current_tab();
        printf("tabs_after_close=%d\n", sh->tab_count());
        if (sh->tab_count() != 1)
            fail++;

        printf("CODE_EDITOR_SMOKE %d\n", fail);
        sh->close();
        return fail == 0 ? 0 : 1;
    }

    void goto_apply_from_text(const char *line_text) {
        EditorShell *sh = &self->shell;
        int line = atoi(line_text);
        int total;
        int offset;
        char msg[128];
        if (line <= 0) {
            sh->append_output("go to line: enter a line number above 0");
            return;
        }
        self->load_scratch();
        total = self->scratch.line_count();
        if (line > total)
            line = total;
        offset = self->scratch.offset_at(line - 1, 0);
        self->last_goto_line = line;
        sh->goto_offset(offset);
        sh->show_goto_bar(0);
        snprintf(msg, sizeof msg, "line %d of %d", line, total);
        sh->append_output(msg);
        self->update_status();
    }

    /* Headless benchmark of the shared core on a synthetic document of
     * `target_kb` kilobytes; prints one BENCH key=value line. */
    int run_bench(int target_kb) {
        TextBuffer doc = TextBuffer();
        TextBuffer work = TextBuffer();
        TextBuffer copy = TextBuffer();
        TextBuffer slice = TextBuffer();
        UndoHistory hist = UndoHistory();
        TextSearch ts = TextSearch();
        SyntaxHighlighter hl = SyntaxHighlighter();
        LanguageMap lm = LanguageMap();
        char line[128];
        char needle[64];
        char buf[EDT_WASM_BENCH_LINE];
        unsigned char styles[EDT_WASM_BENCH_LINE];
        int target = target_kb * 1024;
        int lines = target / 58 + 1;
        int i;
        double t0;
        double t1;
        double open_ms;
        double insert_us;
        double erase_us;
        double find_us;
        double count_ms;
        double replace_ms;
        double highlight_ms;
        double goto_us;
        double render_ms;
        int line_count;
        int total_bytes;
        int state = 0;
        int after_bytes;
        int r;
        (void)lm;

        for (i = 0; i < lines; i++) {
            snprintf(line, sizeof line,
                     "%05d: the quick brown fox jumps over the lazy dog and keeps running %d\n",
                     i, i);
            doc.insert_text(doc.length(), line);
        }
        total_bytes = doc.length();
        t0 = now_ms();
        work.set_text(doc.c_str());
        line_count = work.line_count();
        t1 = now_ms();
        open_ms = t1 - t0;
        hist.clear();

        t0 = now_ms();
        for (i = 0; i < 1000; i++) {
            int offset = (int)((unsigned long)i * 7919u % (unsigned long)work.length());
            hist.apply_insert(&work, offset, "x", 1);
        }
        t1 = now_ms();
        insert_us = (t1 - t0) * 1000.0 / 1000.0;

        t0 = now_ms();
        for (i = 0; i < 500; i++) {
            int offset = (int)((unsigned long)i * 104729u % (unsigned long)work.length());
            hist.apply_erase(&work, offset, 1);
        }
        t1 = now_ms();
        erase_us = (t1 - t0) * 1000.0 / 500.0;

        copy.set_text(doc.c_str());
        snprintf(needle, sizeof needle, "keeps running %d\n", lines - 1);
        t0 = now_ms();
        r = ts.find_forward(&copy, needle, 0, 0);
        t1 = now_ms();
        find_us = (t1 - t0) * 1000.0;

        t0 = now_ms();
        r = ts.count(&copy, "the quick", 0) + r;
        t1 = now_ms();
        count_ms = t1 - t0;

        /* replace-all is timed on a 100 KB slice so the multi-megabyte
         * documents do not dominate the run (a flat buffer moves the tail on
         * every replacement). */
        slice.set(doc.c_str(), total_bytes < 100 * 1024 ? total_bytes : 100 * 1024);
        t0 = now_ms();
        r = hist.replace_all(&slice, "lazy dog", "quick cat", 0);
        t1 = now_ms();
        replace_ms = t1 - t0;
        after_bytes = slice.length();

        copy.set_text(doc.c_str());
        t0 = now_ms();
        for (i = 0; i < line_count; i++) {
            int n = copy.copy_line(i, buf, EDT_WASM_BENCH_LINE);
            state = hl.classify_line(EDT_LANG_CPLUS, buf, n, state, styles);
        }
        t1 = now_ms();
        highlight_ms = t1 - t0;

        t0 = now_ms();
        for (i = 0; i < 1000; i++) {
            int offset = (int)((unsigned long)i * 6151u % (unsigned long)copy.length());
            int l = copy.line_of_offset(offset);
            int c = copy.column_of_offset(offset);
            r = copy.offset_at(l, c);
        }
        t1 = now_ms();
        goto_us = (t1 - t0) * 1000.0 / 1000.0;

        t0 = now_ms();
        for (int frame = 0; frame < 20; frame++) {
            for (int row = 0; row < 40; row++) {
                int line_index = (frame * 40 + row) % line_count;
                int n = copy.copy_line(line_index, buf, EDT_WASM_BENCH_LINE);
                state = hl.classify_line(EDT_LANG_CPLUS, buf, n, 0, styles);
                r = n + state;
            }
        }
        t1 = now_ms();
        render_ms = (t1 - t0) / 20.0;

        printf("BENCH size_kb=%d bytes=%d lines=%d open_ms=%.3f insert_us=%.3f erase_us=%.3f "
               "find_us=%.3f count_ms=%.3f replace_all_ms=%.3f highlight_ms=%.3f "
               "goto_us=%.3f render_frame_ms=%.3f after_bytes=%d checksum=%d\n",
               target_kb, total_bytes, line_count, open_ms, insert_us, erase_us,
               find_us, count_ms, replace_ms, highlight_ms, goto_us, render_ms,
               after_bytes, r);
        return 0;
    }

    int run_interactive(int argc, char **argv, const char *data_dir,
                        const char *explorer_root, const char *theme,
                        int line, int first_file) {
        EditorShell *sh = &self->shell;
        int fail = 0;
        int i;
        if (!sh->open("C+ code editor", 1280, 800)) {
            printf("cannot start GTK4 (no display?)\n");
            return 1;
        }
        fail += self->build_interface(data_dir, explorer_root);
        sh->set_action_handler(&on_action, self);
        if (theme != nullptr && theme[0] != 0)
            sh->set_theme(theme);
        for (i = first_file; i < argc; i++) {
            const char *path = argument(argc, argv, i);
            if (sh->open_file(path) >= 0)
                self->after_load();
            else
                sh->append_output(sh->error());
        }
        if (sh->tab_count() == 0)
            sh->new_tab();
        self->update_status();
        if (line > 0) {
            char num[16];
            snprintf(num, sizeof num, "%d", line);
            self->goto_apply_from_text(num);
        }
        sh->focus_editor();
        sh->run(argc, argv);
        sh->close();
        return fail == 0 ? 0 : 1;
    }
};

static void on_action(void *userdata, int action) {
    CodeEditorApp *app = (CodeEditorApp *)userdata;
    if (app == (CodeEditorApp *)0)
        return;
    app->handle(action);
}

/* ------------------------------------------------------------ entry point */

static const char *find_data_dir(const char *exe_hint) {
    static char resolved[512];
    static char candidate[4][512];
    const char *env = getenv("CODE_EDITOR_DATA");
    int count = 0;
    int i;
    if (env != nullptr && env[0] != 0) {
        snprintf(resolved, sizeof resolved, "%s", env);
        return resolved;
    }
    if (exe_hint != nullptr && exe_hint[0] != 0) {
        int len = (int)strlen(exe_hint);
        int cut = -1;
        for (i = 0; i < len; i++) {
            if (exe_hint[i] == '/')
                cut = i;
        }
        if (cut > 0 && count < 4) {
            snprintf(candidate[count], sizeof candidate[count], "%.*s/../data",
                     cut + 1, exe_hint);
            count++;
        }
    }
    if (count < 4) {
        snprintf(candidate[count], sizeof candidate[count], "apps/code-editor/data");
        count++;
    }
    if (count < 4) {
        snprintf(candidate[count], sizeof candidate[count], "data");
        count++;
    }
    for (i = 0; i < count; i++) {
        char probe[700];
        FILE *f;
        snprintf(probe, sizeof probe, "%s/language-specs/cplus.lang", candidate[i]);
        f = fopen(probe, "rb");
        if (f != nullptr) {
            fclose(f);
            snprintf(resolved, sizeof resolved, "%s", candidate[i]);
            return resolved;
        }
    }
    snprintf(resolved, sizeof resolved, "data");
    return resolved;
}

int main(int argc, char **argv) {
    const char *mode = argument(argc, argv, 1);
    const char *data_dir = nullptr;
    const char *explorer_root = ".";
    const char *theme = "light";
    int line = 0;
    int first_file = argc;

    if (strcmp(mode, "--selftest") == 0) {
        CodeEditorApp app = CodeEditorApp();
        return app.run_selftest();
    }
    if (strcmp(mode, "--help") == 0 || strcmp(mode, "-h") == 0) {
        printf("usage: code-editor [options] [file ...]\n");
        printf("  --data-dir <dir>   language specs and styles (default: ./data)\n");
        printf("  --theme dark|light start in the given theme\n");
        printf("  --line <n>         go to line n after opening\n");
        printf("  --selftest         headless core self-test\n");
        printf("  --smoke <data-dir> <sample> <saved> <shot.png> [light.png] [explorer-root]\n");
        printf("  --bench [kb]       headless core benchmark on a synthetic document\n");
        printf("  --version          print the version\n");
        return 0;
    }
    if (strcmp(mode, "--version") == 0) {
        printf("code-editor 1.0.0 (C+ 0.4.0-alpha, GTK4 + GtkSourceView)\n");
        return 0;
    }
    if (strcmp(mode, "--bench") == 0) {
        int kb = argc > 2 ? atoi(argument(argc, argv, 2)) : 500;
        if (kb < 1)
            kb = 500;
        CodeEditorApp app = CodeEditorApp();
        return app.run_bench(kb);
    }
    if (strcmp(mode, "--smoke") == 0) {
        if (argc < 6) {
            printf("usage: code-editor --smoke <data-dir> <sample> <saved> <shot.png> [light.png] [explorer-root]\n");
            return 2;
        }
        CodeEditorApp app = CodeEditorApp();
        const char *light = argc > 6 ? argument(argc, argv, 6) : "";
        const char *root = argc > 7 ? argument(argc, argv, 7) : ".";
        return app.run_smoke(argument(argc, argv, 2), argument(argc, argv, 3),
                             argument(argc, argv, 4), argument(argc, argv, 5),
                             light, root);
    }

    for (int i = 1; i < argc; i++) {
        const char *arg = argument(argc, argv, i);
        if (strcmp(arg, "--data-dir") == 0 && i + 1 < argc) {
            data_dir = argument(argc, argv, i + 1);
            i++;
        } else if (strcmp(arg, "--theme") == 0 && i + 1 < argc) {
            theme = argument(argc, argv, i + 1);
            i++;
        } else if (strcmp(arg, "--line") == 0 && i + 1 < argc) {
            line = atoi(argument(argc, argv, i + 1));
            i++;
        } else if (strcmp(arg, "--explorer-root") == 0 && i + 1 < argc) {
            explorer_root = argument(argc, argv, i + 1);
            i++;
        } else if (arg[0] == '-') {
            printf("code-editor: unknown option %s\n", arg);
            return 2;
        } else {
            first_file = i;
            break;
        }
    }
    if (data_dir == nullptr)
        data_dir = find_data_dir(argument(argc, argv, 0));
    {
        CodeEditorApp app = CodeEditorApp();
        return app.run_interactive(argc, argv, data_dir, explorer_root, theme,
                                   line, first_file);
    }
}
