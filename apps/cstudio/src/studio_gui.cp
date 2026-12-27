/* cstudio GUI: native SDL3 IDE shell.
 * Explorer, tabbed highlighted editor, outline, problems, output, pty terminal,
 * LLDB debug panel, LSP diagnostics, themes and build/test integration.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/stat.h>
#include "cplus/cplus.h"
#include "studio.h"
#include "stdlib/gfx_sdl3.hp"
#include "stdlib/input.hp"

#define GUI_TOPBAR_H 30
#define GUI_STATUS_H 24
#define GUI_EXPLORER_W 212
#define GUI_RIGHT_W 252
#define GUI_TABBAR_H 24
#define GUI_LINE_H 16
#define GUI_CHAR_W 8
#define GUI_PANEL_H 188
#define GUI_TEXT_X 58

enum { PANEL_OUTPUT = 0, PANEL_TERMINAL = 1, PANEL_DEBUG = 2 };

typedef struct {
    StudioConfig cfg;
    char files[CSA_MAX_FILES][CSA_MAX_PATH];
    int nfiles;
    int file_scroll;
    CPLUS_NULLABLE StudioDoc *docs[CSA_MAX_TABS];
    int ndocs;
    int active;
    StudioSymbol syms[CSA_MAX_SYMBOLS];
    int nsyms;
    CPLUS_NULLABLE StudioDoc *syms_doc;
    int syms_len;
    StudioDiag diags[CSA_MAX_DIAGS];
    int ndiags;
    int theme_idx;
    const StudioTheme *theme;
    int panel;
    char output[CSA_PROC_CAP];
    int output_len;
    char status[256];
    int build_state;
    int test_state;
    StudioProc build_proc;
    int build_running;
    StudioProc test_proc;
    int test_running;
    StudioPty pty;
    int pty_started;
    int term_focus;
    StudioLldb lldb;
    int debug_ready;
    CPLUS_NULLABLE StudioDoc *pending_doc;
    StudioLspClient lsp;
    int lsp_started;
    int lsp_init_id;
    int lsp_ready;
    int lsp_dirty;
    long long lsp_last_edit;
    char lsp_buf[CSASTUDIO_RESP_CAP];
    int find_open;
    int replace_open;
    int find_focus;
    char find_q[128];
    char repl_q[128];
    int outline_warn;
} Gui;

static Gui G;
static CPLUS_NULLABLE StudioToken *g_tokens;
static CPLUS_NULLABLE StudioDoc *g_tok_doc;
static int g_tok_len;
static int g_tok_count;
static int g_running = 1;
static int g_win_w = 1400;
static int g_win_h = 880;
static int g_click_editor = -1;
static int g_click_line = -1;
static CPLUS_NULLABLE SDL_Window *g_window = NULL;

/* ================= drawing helpers ================= */

static void gui_col(cplus_gfx_window *g, const unsigned char c[3]) {
    cplus_gfx_color(g, (unsigned char)c[0], (unsigned char)c[1], (unsigned char)c[2]);
}

static void gui_text(cplus_gfx_window *g, int x, int y, const unsigned char c[3], const char *s) {
    if (s == NULL) return;
    gui_col(g, c);
    cplus_gfx_text(g, (float)x, (float)y, s);
}

static void gui_box(cplus_gfx_window *g, int x, int y, int w, int h, const unsigned char c[3]) {
    cplus_gfx_rect(g, x, y, w, h, (unsigned char)c[0], (unsigned char)c[1], (unsigned char)c[2]);
}

static int gui_in(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}

static int gui_text_w(const char *s) {
    return s != NULL ? (int)strlen(s) * GUI_CHAR_W : 0;
}

static void gui_button(cplus_gfx_window *g, int x, int y, int w, const char *label, const unsigned char *bg, const unsigned char *fg) {
    gui_box(g, x, y, w, 20, bg);
    gui_text(g, x + 7, y + 6, fg, label);
}

static const unsigned char *gui_tok_color(const StudioTheme *t, int kind) {
    if (kind == TK_KEYWORD) return t->syn_kw;
    if (kind == TK_TYPE) return t->syn_type;
    if (kind == TK_STRING) return t->syn_str;
    if (kind == TK_NUMBER) return t->syn_num;
    if (kind == TK_COMMENT) return t->syn_com;
    if (kind == TK_PREPROC) return t->syn_pre;
    if (kind == TK_FUNC) return t->syn_fn;
    if (kind == TK_PUNCT) return t->syn_punct;
    return t->text;
}

/* ================= document / state helpers ================= */

static void gui_set_status(const char *msg) {
    snprintf(G.status, sizeof G.status, "%s", msg != NULL ? msg : "");
}

static StudioDoc *gui_active_doc(void) {
    if (G.active < 0 || G.active >= G.ndocs) return NULL;
    return G.docs[G.active];
}

static int gui_doc_already_open(const char *path) {
    for (int i = 0; i < G.ndocs; i++) {
        if (G.docs[i] != NULL && strcmp(G.docs[i]->path, path) == 0) return i;
    }
    return -1;
}

static void gui_apply_theme(const char *name) {
    int idx = studio_theme_find(name);
    if (idx < 0) idx = 0;
    G.theme_idx = idx;
    G.theme = studio_theme_get(idx);
}

static void gui_lsp_did_open(StudioDoc *d) {
    if (!G.lsp_started || !G.lsp_ready || d == NULL || d->path[0] == '\0') return;
    char *esc = (char *)malloc((size_t)d->len * 6 + 16);
    char *req = (char *)malloc(CSASTUDIO_RESP_CAP);
    if (esc != NULL && req != NULL) {
    studio_json_escape(d->data, esc, d->len * 6 + 15);
    snprintf(req, CSASTUDIO_RESP_CAP,
             "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"file://%s\",\"languageId\":\"cplus\",\"version\":1,\"text\":\"%s\"}}}",
             d->path, esc);
    studio_lsp_send(&G.lsp, req);
    }
    if (esc != NULL) free(esc);
    if (req != NULL) free(req);
}

static void gui_lsp_did_change(StudioDoc *d) {
    if (!G.lsp_started || !G.lsp_ready || d == NULL || d->path[0] == '\0') return;
    char *esc = (char *)malloc((size_t)d->len * 6 + 16);
    char *req = (char *)malloc(CSASTUDIO_RESP_CAP);
    if (esc != NULL && req != NULL) {
    studio_json_escape(d->data, esc, d->len * 6 + 15);
    snprintf(req, CSASTUDIO_RESP_CAP,
             "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"file://%s\",\"version\":2},\"contentChanges\":[{\"text\":\"%s\"}]}}",
             d->path, esc);
    studio_lsp_send(&G.lsp, req);
    }
    if (esc != NULL) free(esc);
    if (req != NULL) free(req);
}

static void gui_mark_edited(void) {
    G.lsp_dirty = 1;
    G.lsp_last_edit = studio_now_ms();
}

static void gui_remove_diags_for(const char *path) {
    int w = 0;
    for (int i = 0; i < G.ndiags; i++) {
        if (strcmp(G.diags[i].file, path) == 0) continue;
        G.diags[w++] = G.diags[i];
    }
    G.ndiags = w;
}

static void gui_add_diag(const char *file, int line, int col, int severity, const char *msg) {
    if (G.ndiags >= CSA_MAX_DIAGS) return;
    StudioDiag dg;
    memset(&dg, 0, sizeof dg);
    snprintf(dg.file, sizeof dg.file, "%s", file);
    dg.line = line;
    dg.col = col;
    dg.severity = severity;
    snprintf(dg.message, sizeof dg.message, "%s", msg);
    G.diags[G.ndiags++] = dg;
}

static void gui_jump_to(const char *path, int line, int col) {
    char abs_path[CSA_MAX_PATH];
    if (path[0] == '/') snprintf(abs_path, sizeof abs_path, "%s", path);
    else studio_join_path(abs_path, (int)sizeof abs_path, G.cfg.dir, path);
    struct stat st;
    if (stat(abs_path, &st) != 0) {
        /* debug info and compiler output use basenames: find the project file by name */
        const char *base = studio_basename(path);
        for (int i = 0; i < G.nfiles; i++) {
            if (strcmp(studio_basename(G.files[i]), base) == 0) {
                studio_join_path(abs_path, (int)sizeof abs_path, G.cfg.dir, G.files[i]);
                break;
            }
        }
    }
    int idx = gui_doc_already_open(abs_path);
    if (idx < 0) {
        if (G.ndocs >= CSA_MAX_TABS) return;
        CPLUS_NULLABLE StudioDoc *d = studio_doc_new();
        if (d == NULL) return;
        if (!studio_doc_load(d, abs_path)) {
            studio_doc_free(d);
            return;
        }
        G.docs[G.ndocs] = d;
        G.active = G.ndocs;
        G.ndocs++;
        gui_lsp_did_open(d);
    } else {
        G.active = idx;
    }
    StudioDoc *d = gui_active_doc();
    if (d == NULL) return;
    int ln = line > 0 ? line - 1 : 0;
    int c = col > 0 ? col - 1 : 0;
    d->cursor = studio_offset_of(d, ln, c);
    if (d->cursor > 0 && d->cursor >= d->len) d->cursor = d->len;
    G.panel = PANEL_OUTPUT;
}

static void gui_open_file(const char *rel_or_abs) {
    char abs_path[CSA_MAX_PATH];
    if (rel_or_abs[0] == '/') snprintf(abs_path, sizeof abs_path, "%s", rel_or_abs);
    else studio_join_path(abs_path, (int)sizeof abs_path, G.cfg.dir, rel_or_abs);
    int idx = gui_doc_already_open(abs_path);
    if (idx >= 0) {
        G.active = idx;
        return;
    }
    if (G.ndocs >= CSA_MAX_TABS) {
        gui_set_status("tab limit reached (16)");
        return;
    }
    CPLUS_NULLABLE StudioDoc *d = studio_doc_new();
    if (d == NULL) return;
    if (!studio_doc_load(d, abs_path)) {
        studio_doc_free(d);
        gui_set_status("cannot open file");
        return;
    }
    G.docs[G.ndocs] = d;
    G.active = G.ndocs;
    G.ndocs++;
    gui_lsp_did_open(d);
}

/* ================= project / build / test / debug ================= */

static void gui_open_project(const char *path) {
    char dir[CSA_MAX_PATH];
    snprintf(dir, sizeof dir, "%s", path);
    struct stat st;
    if (stat(path, &st) == 0 && !S_ISDIR(st.st_mode)) {
        char *slash = strrchr(dir, '/');
        if (slash != NULL) {
            *slash = '\0';
            if (dir[0] == '\0') snprintf(dir, sizeof dir, "/");
        } else snprintf(dir, sizeof dir, ".");
    }
    studio_config_load(dir, &G.cfg);
    gui_apply_theme(G.cfg.theme);
    G.nfiles = studio_scan_project_flat(G.cfg.dir, G.files, CSA_MAX_FILES);
    if (stat(path, &st) == 0 && !S_ISDIR(st.st_mode)) {
        gui_open_file(path);
    } else if (G.cfg.entry[0] != '\0') {
        gui_open_file(G.cfg.entry);
    } else if (G.nfiles > 0) {
        gui_open_file(G.files[0]);
    }
    char title[512];
    snprintf(title, sizeof title, "cstudio - %s", G.cfg.name);
    if (g_window != NULL) SDL_SetWindowTitle(g_window, title);
    char msg[256];
    snprintf(msg, sizeof msg, "opened %s (%d files)", G.cfg.name, G.nfiles);
    gui_set_status(msg);
}

static void gui_start_build(int run_tests) {
    const char *cmd = run_tests ? G.cfg.test_cmd : G.cfg.build_cmd;
    if (!run_tests && G.build_running) return;
    if (run_tests && G.test_running) return;
    G.output[0] = '\0';
    G.output_len = 0;
    if (run_tests) {
        if (!studio_proc_start(&G.test_proc, G.cfg.dir, cmd)) {
            gui_set_status("cannot start tests");
            return;
        }
        G.test_running = 1;
        G.test_state = 1;
        gui_set_status("running tests...");
    } else {
        if (!studio_proc_start(&G.build_proc, G.cfg.dir, cmd)) {
            gui_set_status("cannot start build");
            return;
        }
        G.build_running = 1;
        G.build_state = 1;
        gui_set_status("building...");
    }
    G.panel = PANEL_OUTPUT;
}

static void gui_build_finished(int rc, const char *out) {
    snprintf(G.output, sizeof G.output, "%s", out);
    G.output_len = (int)strlen(G.output);
    if (rc == 0) {
        G.build_state = 2;
        G.ndiags = 0;
        gui_set_status("BUILD OK");
        return;
    }
    G.build_state = 3;
    StudioDiag parsed[CSA_MAX_DIAGS];
    int n = studio_parse_diagnostics(out, G.cfg.dir, parsed, CSA_MAX_DIAGS);
    G.ndiags = 0;
    for (int i = 0; i < n; i++) G.diags[G.ndiags++] = parsed[i];
    int errors = 0;
    for (int i = 0; i < n; i++) if (G.diags[i].severity == 1) errors++;
    char msg[160];
    snprintf(msg, sizeof msg, "BUILD FAILED - %d error%s, %d diagnostics", errors, errors == 1 ? "" : "s", n);
    gui_set_status(msg);
}

static void gui_debug_start(void) {
    StudioDoc *d = gui_active_doc();
    if (d == NULL) {
        gui_set_status("debug: no active file");
        return;
    }
    int line = 0;
    int col = 0;
    studio_cursor_line_col(d, d->cursor, &line, &col);
    if (G.debug_ready) {
        studio_lldb_close(&G.lldb);
        G.debug_ready = 0;
    }
    gui_set_status("debug: building with line tables...");
    char bin[CSA_MAX_PATH];
    if (!studio_debug_prepare(G.cfg.dir, G.cfg.entry, bin, (int)sizeof bin)) {
        gui_set_status("debug: build failed (see output)");
        G.panel = PANEL_DEBUG;
        return;
    }
    if (!studio_lldb_start(&G.lldb, bin)) {
        gui_set_status("debug: cannot start lldb");
        G.panel = PANEL_DEBUG;
        return;
    }
    G.debug_ready = 1;
    studio_lldb_break(&G.lldb, d->name, line + 1);
    studio_lldb_run(&G.lldb, 20000);
    studio_lldb_refresh_stop(&G.lldb);
    G.panel = PANEL_DEBUG;
    if (G.lldb.stopped) {
        char msg[256];
        snprintf(msg, sizeof msg, "debug: stopped at %s:%d in %s", G.lldb.stop_file, G.lldb.stop_line, G.lldb.stop_func);
        gui_set_status(msg);
        gui_jump_to(G.lldb.stop_file, G.lldb.stop_line, 1);
        G.panel = PANEL_DEBUG;
    } else {
        gui_set_status("debug: process ran to exit (breakpoint not hit)");
    }
}

static void gui_debug_step(const char *cmd) {
    if (!G.debug_ready) return;
    studio_lldb_step(&G.lldb, cmd, 15000);
    studio_lldb_refresh_stop(&G.lldb);
    if (G.lldb.stopped) {
        char msg[256];
        snprintf(msg, sizeof msg, "debug: stopped at %s:%d in %s", G.lldb.stop_file, G.lldb.stop_line, G.lldb.stop_func);
        gui_set_status(msg);
        gui_jump_to(G.lldb.stop_file, G.lldb.stop_line, 1);
        G.panel = PANEL_DEBUG;
    } else {
        gui_set_status("debug: process exited");
    }
}

static void gui_term_start(void) {
    const char *sh = getenv("SHELL");
    if (sh == NULL || sh[0] == '\0') sh = "/bin/bash";
    if (studio_pty_start(&G.pty, G.cfg.dir, sh, 140, 12)) {
        G.pty_started = 1;
        G.term_focus = 1;
    }
}

static void gui_lsp_start(void) {
    char cmd[CSA_MAX_PATH + 32];
    if (G.cfg.lsp_cmd[0] != '\0') snprintf(cmd, sizeof cmd, "%s", G.cfg.lsp_cmd);
    else snprintf(cmd, sizeof cmd, "'%s' --lsp", g_csa_self);
    if (!studio_lsp_spawn(&G.lsp, G.cfg.dir, cmd)) {
        gui_set_status("lsp: cannot start language server");
        return;
    }
    G.lsp_started = 1;
    G.lsp_ready = 0;
    G.lsp_init_id = 0;
    studio_lsp_send_request(&G.lsp, "initialize", "{\"processId\":null,\"rootUri\":null,\"capabilities\":{}}", &G.lsp_init_id);
}

static void gui_handle_lsp_message(char *msg) {
    if (strstr(msg, "\"method\":\"textDocument/publishDiagnostics\"") != NULL) {
        char uri[768];
        uri[0] = '\0';
        studio_json_get_string(msg, "uri", uri, (int)sizeof uri);
        char path[CSA_MAX_PATH];
        snprintf(path, sizeof path, "%s", uri);
        if (strncmp(path, "file://", 7) == 0) {
            memmove(path, path + 7, strlen(path + 7) + 1);
        }
        char *raw = (char *)malloc(65536);
        if (raw == NULL) return;
        if (studio_json_get_raw(msg, "diagnostics", raw, 65536)) {
            gui_remove_diags_for(path);
            int roff = 0;
            while (raw[roff] != '\0') {
                const char *cur = raw + roff;
                const char *ob = strchr(cur, '{');
                if (ob == NULL) break;
                const char *end = studio_json_skip_value(ob);
                if (end == NULL) break;
                int ll = (int)(end - ob);
                if (ll > 1000 || ll < 0) break;
                char item[1024];
                memcpy(item, ob, (size_t)ll);
                item[ll] = '\0';
                int line = 0;
                int sev = 1;
                char text[512];
                text[0] = '\0';
                studio_json_get_int(item, "line", &line);
                studio_json_get_int(item, "severity", &sev);
                studio_json_get_string(item, "message", text, (int)sizeof text);
                if (text[0] != '\0' && strstr(item, "\"range\"") != NULL) {
                    gui_add_diag(path, line + 1, 1, sev == 2 ? 2 : (sev == 3 ? 3 : 1), text);
                }
                roff = (int)(end - raw);
            }
            if (G.panel == PANEL_OUTPUT) {
                char st[200];
                snprintf(st, sizeof st, "LSP diagnostics: %d", G.ndiags);
                gui_set_status(st);
            }
        }
        free(raw);
        return;
    }
    int rid = 0;
    if (studio_json_get_int(msg, "id", &rid) && rid == G.lsp_init_id) {
        G.lsp_ready = 1;
        studio_lsp_send(&G.lsp, "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}");
        for (int i = 0; i < G.ndocs; i++) gui_lsp_did_open(G.docs[i]);
    }
}

static void gui_poll_lsp(void) {
    if (!G.lsp_started) return;
    for (int guard = 0; guard < 8; guard++) {
        int r = studio_lsp_read(&G.lsp, G.lsp_buf, (int)sizeof G.lsp_buf, 0);
        if (r != 1) break;
        gui_handle_lsp_message(G.lsp_buf);
    }
    if (G.lsp_ready && G.lsp_dirty && studio_now_ms() - G.lsp_last_edit > 900) {
        G.lsp_dirty = 0;
        StudioDoc *d = gui_active_doc();
        if (d != NULL) gui_lsp_did_change(d);
    }
}

/* ================= outlines and diagnostics ================= */

static void gui_refresh_symbols(void) {
    StudioDoc *d = gui_active_doc();
    if (d == NULL) {
        G.nsyms = 0;
        G.syms_doc = NULL;
        G.syms_len = -1;
        return;
    }
    if (d == G.syms_doc && d->len == G.syms_len) return;
    G.syms_doc = d;
    G.syms_len = d->len;
    G.nsyms = studio_symbols(d->data, d->len, G.syms, CSA_MAX_SYMBOLS);
}

static void gui_refresh_tokens(void) {
    StudioDoc *d = gui_active_doc();
    if (d == NULL) {
        g_tok_count = 0;
        g_tok_doc = NULL;
        g_tok_len = -1;
        return;
    }
    if (d == g_tok_doc && d->len == g_tok_len) return;
    g_tok_doc = d;
    g_tok_len = d->len;
    g_tok_count = studio_lex(d->data, d->len, g_tokens, 200000);
}

/* ================= editor interaction ================= */

static void gui_editor_key(cplus_gfx_window *g, SDL_Keycode key, SDL_Keymod mod) {
    (void)g;
    StudioDoc *d = gui_active_doc();
    if (d == NULL) return;
    int cmd_mod = ((mod & SDL_KMOD_GUI) != 0 || (mod & SDL_KMOD_CTRL) != 0);
    (void)cmd_mod;
    if (key == SDLK_BACKSPACE) {
        if (studio_backspace(d)) gui_mark_edited();
    } else if (key == SDLK_DELETE) {
        if (studio_delete_fwd(d)) gui_mark_edited();
    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
        if (studio_insert_text(d, "\n", 1)) gui_mark_edited();
    } else if (key == SDLK_TAB) {
        if (studio_insert_text(d, "    ", 4)) gui_mark_edited();
    } else if (key == SDLK_LEFT) {
        if (d->cursor > 0) d->cursor--;
    } else if (key == SDLK_RIGHT) {
        if (d->cursor < d->len) d->cursor++;
    } else if (key == SDLK_UP) {
        studio_move_vertical(d, -1);
    } else if (key == SDLK_DOWN) {
        studio_move_vertical(d, 1);
    } else if (key == SDLK_HOME) {
        studio_move_home(d);
    } else if (key == SDLK_END) {
        studio_move_end(d);
    } else if (key == SDLK_PAGEUP) {
        int line = 0;
        int col = 0;
        studio_cursor_line_col(d, d->cursor, &line, &col);
        int tgt = line - 20;
        if (tgt < 0) tgt = 0;
        d->cursor = studio_offset_of(d, tgt, col);
    } else if (key == SDLK_PAGEDOWN) {
        int line = 0;
        int col = 0;
        studio_cursor_line_col(d, d->cursor, &line, &col);
        int tgt = line + 20;
        if (tgt >= studio_line_count(d)) tgt = studio_line_count(d) - 1;
        d->cursor = studio_offset_of(d, tgt, col);
    }
}

static void gui_editor_text(const char *t) {
    StudioDoc *d = gui_active_doc();
    if (d == NULL || t == NULL || t[0] == '\0') return;
    if (studio_insert_text(d, t, (int)strlen(t))) gui_mark_edited();
}

static void gui_find_next(int back) {
    StudioDoc *d = gui_active_doc();
    if (d == NULL || G.find_q[0] == '\0') return;
    int at = 0;
    int ok = 0;
    if (back) {
        if (d->cursor > 0) ok = studio_find(d, G.find_q, d->cursor - 1, &at, 1);
        else ok = studio_find(d, G.find_q, 0, &at, 1);
    } else {
        ok = studio_find(d, G.find_q, d->cursor + 1, &at, 1);
    }
    if (ok) {
        d->cursor = at;
        char msg[200];
        snprintf(msg, sizeof msg, "match at offset %d", at);
        gui_set_status(msg);
    } else {
        gui_set_status("no match");
    }
}

static void gui_find_replace_step(void) {
    StudioDoc *d = gui_active_doc();
    if (d == NULL || G.find_q[0] == '\0') return;
    int at = d->cursor;
    int found = 0;
    int mlen = (int)strlen(G.find_q);
    if (d->cursor + mlen <= d->len) {
        int k = 0;
        while (k < mlen && d->data[at + k] == G.find_q[k]) k++;
        if (k == mlen) found = 1;
    }
    if (!found) {
        gui_find_next(0);
        return;
    }
    int pos = 0;
    if (studio_replace_one(d, G.find_q, G.repl_q, d->cursor, &pos)) {
        gui_mark_edited();
        gui_set_status("replaced");
        gui_find_next(0);
    }
}

/* ================= mouse interaction ================= */

static void gui_mouse_down(int mx, int my) {
    /* top bar buttons */
    if (my >= 0 && my < GUI_TOPBAR_H) {
        StudioDoc *d = gui_active_doc();
        if (gui_in(mx, my, 250, 4, 52, 22)) {
            if (d != NULL && studio_doc_save(d)) {
                gui_set_status("saved");
                if (G.lsp_ready) gui_lsp_did_change(d);
            } else if (d != NULL) gui_set_status("save failed");
        } else if (gui_in(mx, my, 308, 4, 60, 22)) {
            gui_start_build(0);
        } else if (gui_in(mx, my, 374, 4, 52, 22)) {
            gui_start_build(1);
        } else if (gui_in(mx, my, 432, 4, 62, 22)) {
            gui_debug_start();
        } else if (gui_in(mx, my, 500, 4, 62, 22)) {
            int nt = (G.theme_idx + 1) % studio_theme_count();
            gui_apply_theme(studio_theme_get(nt)->name);
            char msg[128];
            snprintf(msg, sizeof msg, "theme: %s", G.theme->name);
            gui_set_status(msg);
        } else if (gui_in(mx, my, 568, 4, 52, 22)) {
            G.find_open = !G.find_open;
            G.replace_open = 0;
            G.find_focus = 1;
        }
        return;
    }
    int panel_y = g_win_h - GUI_STATUS_H - GUI_PANEL_H;
    /* bottom panel tabs */
    if (my >= panel_y && my < panel_y + 22) {
        if (gui_in(mx, my, 8, panel_y + 2, 64, 18)) {
            G.panel = PANEL_OUTPUT;
            return;
        }
        if (gui_in(mx, my, 78, panel_y + 2, 76, 18)) {
            G.panel = PANEL_TERMINAL;
            if (!G.pty_started) gui_term_start();
            else G.term_focus = 1;
            return;
        }
        if (gui_in(mx, my, 160, panel_y + 2, 58, 18)) {
            G.panel = PANEL_DEBUG;
            return;
        }
    }
    if (my >= panel_y && my < g_win_h - GUI_STATUS_H) {
        if (G.panel == PANEL_TERMINAL) {
            G.term_focus = 1;
            return;
        }
        return;
    }
    /* right sidebar */
    if (mx >= g_win_w - GUI_RIGHT_W && my >= GUI_TOPBAR_H && my < panel_y) {
        int row = (my - (GUI_TOPBAR_H + 22)) / GUI_LINE_H;
        int half = (panel_y - GUI_TOPBAR_H) / 2;
        if (my < GUI_TOPBAR_H + half) {
            if (row >= 0 && row < G.nsyms) {
                StudioDoc *d = gui_active_doc();
                if (d != NULL) {
                    d->cursor = studio_offset_of(d, G.syms[row].line - 1, G.syms[row].col - 1);
                    gui_set_status(G.syms[row].name);
                }
            }
        } else {
            int prow = (my - (GUI_TOPBAR_H + half + 22)) / GUI_LINE_H;
            if (prow >= 0 && prow < G.ndiags) {
                gui_jump_to(G.diags[prow].file, G.diags[prow].line, G.diags[prow].col);
                char msg[256];
                snprintf(msg, sizeof msg, "diagnostic: %s:%d: %s", studio_basename(G.diags[prow].file), G.diags[prow].line, G.diags[prow].message);
                gui_set_status(msg);
            }
        }
        return;
    }
    /* explorer */
    if (mx < GUI_EXPLORER_W && my >= GUI_TOPBAR_H && my < panel_y) {
        int row = (my - (GUI_TOPBAR_H + 22)) / GUI_LINE_H + G.file_scroll;
        if (row >= 0 && row < G.nfiles) {
            gui_open_file(G.files[row]);
            char msg[256];
            snprintf(msg, sizeof msg, "opened %s", G.files[row]);
            gui_set_status(msg);
        }
        return;
    }
    /* editor tabs */
    int tab_y = GUI_TOPBAR_H;
    if (my >= tab_y && my < tab_y + GUI_TABBAR_H && mx >= GUI_EXPLORER_W && mx < g_win_w - GUI_RIGHT_W) {
        int tx = GUI_EXPLORER_W + 4;
        for (int i = 0; i < G.ndocs; i++) {
            int tw = gui_text_w(G.docs[i]->name) + 34;
            if (mx >= tx && mx < tx + tw) {
                if (mx >= tx + tw - 16) {
                    /* close tab */
                    studio_doc_free(G.docs[i]);
                    for (int k = i; k < G.ndocs - 1; k++) G.docs[k] = G.docs[k + 1];
                    G.ndocs--;
                    if (G.active >= G.ndocs) G.active = G.ndocs - 1;
                    if (G.active < 0) G.active = 0;
                    return;
                }
                G.active = i;
                return;
            }
            tx += tw + 2;
        }
        return;
    }
    /* editor body */
    int ed_x = GUI_EXPLORER_W;
    int ed_top = GUI_TOPBAR_H + GUI_TABBAR_H;
    if (mx >= ed_x && mx < g_win_w - GUI_RIGHT_W && my >= ed_top && my < panel_y) {
        StudioDoc *d = gui_active_doc();
        if (d == NULL) return;
        int row = (my - ed_top) / GUI_LINE_H;
        int line = d->view_top + row;
        int col = (mx - (ed_x + GUI_TEXT_X)) / GUI_CHAR_W;
        if (col < 0) col = 0;
        if (line >= studio_line_count(d)) line = studio_line_count(d) - 1;
        d->cursor = studio_offset_of(d, line, col);
    }
}

/* ================= rendering ================= */

static int gui_strip_ansi(const char *src, int len, char *dst, int cap) {
    int o = 0;
    for (int i = 0; i < len && o < cap - 2; i++) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == 0x1b) {
            int j = i + 1;
            if (j < len && src[j] == '[') {
                j++;
                while (j < len && !(src[j] >= '@' && src[j] <= '~')) j++;
                i = j;
            } else if (j < len) {
                i = j;
            }
            continue;
        }
        if (ch == '\r') continue;
        if (ch == '\b') {
            if (o > 0) o--;
            continue;
        }
        if (ch < 32 && ch != '\n' && ch != '\t') continue;
        dst[o++] = (char)(ch == '\t' ? ' ' : ch);
    }
    dst[o] = '\0';
    return o;
}

static void gui_render_editor(cplus_gfx_window *g, int ed_x, int ed_top, int ed_w, int ed_h) {
    const StudioTheme *T = G.theme;
    StudioDoc *d = gui_active_doc();
    int rows = ed_h / GUI_LINE_H;
    if (rows < 1) rows = 1;
    gui_refresh_tokens();
    if (d == NULL) {
        gui_text(g, ed_x + 20, ed_top + 20, T->dim, "No file open. Pick a file in the explorer.");
        return;
    }
    int cur_line = 0;
    int cur_col = 0;
    studio_cursor_line_col(d, d->cursor, &cur_line, &cur_col);
    if (cur_line < d->view_top) d->view_top = cur_line;
    if (cur_line >= d->view_top + rows) d->view_top = cur_line - rows + 1;
    if (d->view_top < 0) d->view_top = 0;

    SDL_Rect clip;
    clip.x = (float)ed_x;
    clip.y = (float)ed_top;
    clip.w = (float)ed_w;
    clip.h = (float)ed_h;
    SDL_SetRenderClipRect(g->renderer, &clip);

    int gutter_w = GUI_TEXT_X - 4;
    gui_box(g, ed_x, ed_top, gutter_w, ed_h, T->panel);
    gui_box(g, ed_x + gutter_w, ed_top, 1, ed_h, T->border);

    int line_count = studio_line_count(d);
    for (int r = 0; r < rows; r++) {
        int line = d->view_top + r;
        if (line >= line_count) break;
        int y = ed_top + r * GUI_LINE_H;
        int ls = 0;
        int le = 0;
        studio_line_bounds(d, line, &ls, &le);
        int ll = le - ls;
        if (line == cur_line) {
            gui_box(g, ed_x + gutter_w + 1, y - 1, ed_w - gutter_w - 1, GUI_LINE_H, T->panel2);
        }
        /* diagnostics markers on this line */
        int dsev = 0;
        for (int k = 0; k < G.ndiags; k++) {
            if (G.diags[k].line == line + 1 && strcmp(G.diags[k].file, d->path) == 0) {
                if (G.diags[k].severity == 1) dsev = 1;
                else if (dsev == 0) dsev = 2;
            }
        }
        char num[16];
        snprintf(num, sizeof num, "%4d", line + 1);
        const unsigned char *nc = dsev == 1 ? T->err : (dsev == 2 ? T->warn : T->dim);
        gui_text(g, ed_x + 6, y, nc, num);
        if (dsev != 0) {
            gui_box(g, ed_x + gutter_w - 6, y + 4, 3, 9, dsev == 1 ? T->err : T->warn);
        }
        if (ll <= 0) continue;

        char linetext[CSA_LINE_BUF];
        unsigned char lkinds[CSA_LINE_BUF];
        int take = ll < CSA_LINE_BUF - 1 ? ll : CSA_LINE_BUF - 1;
        memcpy(linetext, d->data + ls, (size_t)take);
        linetext[take] = '\0';
        for (int k = 0; k < take; k++) lkinds[k] = (unsigned char)TK_PLAIN;
        for (int ti = 0; ti < g_tok_count; ti++) {
            int ts = g_tokens[ti].start;
            int te = ts + g_tokens[ti].len;
            if (te <= ls) continue;
            if (ts >= le) break;
            int a = ts < ls ? ls : ts;
            int b = te > le ? le : te;
            if (b > ls + take) b = ls + take;
            for (int k = a; k < b; k++) {
                int idx = k - ls;
                if (idx >= 0 && idx < take) lkinds[idx] = (unsigned char)g_tokens[ti].kind;
            }
        }
        int tx = ed_x + GUI_TEXT_X;
        int i = 0;
        while (i < take) {
            int j = i + 1;
            while (j < take && lkinds[j] == lkinds[i]) j++;
            int run = j - i;
            char runbuf[CSA_LINE_BUF];
            memcpy(runbuf, linetext + i, (size_t)run);
            runbuf[run] = '\0';
            for (int k = 0; k < run; k++) {
                if (runbuf[k] == '\t') runbuf[k] = ' ';
                if ((unsigned char)runbuf[k] < 32) runbuf[k] = ' ';
            }
            gui_text(g, tx + i * GUI_CHAR_W, y, gui_tok_color(T, lkinds[i]), runbuf);
            i = j;
        }
        if (line == cur_line) {
            int cx = tx + cur_col * GUI_CHAR_W;
            gui_box(g, cx, y - 1, 2, GUI_LINE_H, T->cursor);
        }
    }
    SDL_SetRenderClipRect(g->renderer, NULL);
    gui_box(g, ed_x, ed_top + ed_h - 1, ed_w, 1, T->border);
}

static void gui_render_panels(cplus_gfx_window *g) {
    const StudioTheme *T = G.theme;
    int w = g_win_w;
    int h = g_win_h;
    int panel_y = h - GUI_STATUS_H - GUI_PANEL_H;
    int ed_x = GUI_EXPLORER_W;
    int ed_right = w - GUI_RIGHT_W;
    int inner_h = panel_y - GUI_TOPBAR_H;
    int half = inner_h / 2;

    /* top bar */
    gui_box(g, 0, 0, w, GUI_TOPBAR_H, T->panel2);
    gui_text(g, 10, 9, T->accent, "cstudio");
    gui_text(g, 80, 9, T->text, G.cfg.name[0] != '\0' ? G.cfg.name : "no project");
    gui_button(g, 250, 4, 52, "SAVE", T->panel, T->text);
    gui_button(g, 308, 4, 60, G.build_state == 1 ? "BUILD*" : "BUILD", G.build_state == 2 ? T->ok : T->accent, T->bg);
    gui_button(g, 374, 4, 52, "TEST", T->panel, T->text);
    gui_button(g, 432, 4, 62, "DEBUG", T->panel, T->text);
    gui_button(g, 500, 4, 62, "THEME", T->panel, T->text);
    gui_button(g, 568, 4, 52, "FIND", T->panel, T->text);
    gui_text(g, w - 140, 9, T->dim, T->name);

    /* explorer */
    gui_box(g, 0, GUI_TOPBAR_H, GUI_EXPLORER_W, panel_y - GUI_TOPBAR_H, T->panel);
    gui_box(g, GUI_EXPLORER_W - 1, GUI_TOPBAR_H, 1, panel_y - GUI_TOPBAR_H, T->border);
    gui_text(g, 8, GUI_TOPBAR_H + 6, T->dim, "EXPLORER");
    int erows = (panel_y - GUI_TOPBAR_H - 26) / GUI_LINE_H;
    if (erows < 1) erows = 1;
    if (g_click_editor >= 0) {
        int target = g_click_editor;
        if (target < G.file_scroll) G.file_scroll = target;
        if (target >= G.file_scroll + erows) G.file_scroll = target - erows + 1;
        g_click_editor = -1;
    }
    for (int i = 0; i < erows && i + G.file_scroll < G.nfiles; i++) {
        int fi = i + G.file_scroll;
        int y = GUI_TOPBAR_H + 22 + i * GUI_LINE_H;
        StudioDoc *ad = gui_active_doc();
        char full[CSA_MAX_PATH];
        studio_join_path(full, (int)sizeof full, G.cfg.dir, G.files[fi]);
        int is_cur = ad != NULL && strcmp(ad->path, full) == 0;
        if (is_cur) gui_box(g, 0, y - 1, GUI_EXPLORER_W - 1, GUI_LINE_H, T->sel);
        const char *nm = G.files[fi];
        int nl = (int)strlen(nm);
        if (nl > 26) nm += nl - 26;
        const unsigned char *fc = T->text;
        if (studio_ends_with(G.files[fi], ".cp") || studio_ends_with(G.files[fi], ".hp")) fc = T->syn_fn;
        else if (studio_ends_with(G.files[fi], ".md")) fc = T->syn_str;
        else if (studio_ends_with(G.files[fi], ".sh")) fc = T->syn_kw;
        gui_text(g, 10, y, fc, nm);
    }
    gui_text(g, 8, panel_y - 16, T->dim, "click to open");

    /* right sidebar */
    int rx = w - GUI_RIGHT_W;
    gui_box(g, rx, GUI_TOPBAR_H, GUI_RIGHT_W, inner_h, T->panel);
    gui_box(g, rx, GUI_TOPBAR_H, 1, inner_h, T->border);
    gui_text(g, rx + 8, GUI_TOPBAR_H + 6, T->dim, "OUTLINE");
    int orows = (half - 26) / GUI_LINE_H;
    for (int i = 0; i < orows && i < G.nsyms; i++) {
        int y = GUI_TOPBAR_H + 22 + i * GUI_LINE_H;
        const char *kn = studio_symbol_kind_name(G.syms[i].kind);
        const unsigned char *kc = G.syms[i].kind == 0 ? T->syn_fn : T->syn_type;
        char line[160];
        snprintf(line, sizeof line, "%-4s %s", kn[0] == 'f' ? "fn" : (kn[0] == 's' ? "st" : (kn[0] == 'e' ? "en" : (kn[0] == 'd' ? "def" : "ty"))), G.syms[i].name);
        gui_text(g, rx + 8, y, kc, line);
    }
    gui_box(g, rx, GUI_TOPBAR_H + half, GUI_RIGHT_W, 1, T->border);
    gui_text(g, rx + 8, GUI_TOPBAR_H + half + 6, T->dim, "PROBLEMS");
    int prows = (inner_h - half - 26) / GUI_LINE_H;
    if (prows < 1) prows = 1;
    if (G.ndiags == 0) {
        gui_text(g, rx + 8, GUI_TOPBAR_H + half + 24, T->ok, "no problems");
    }
    for (int i = 0; i < prows && i < G.ndiags; i++) {
        int y = GUI_TOPBAR_H + half + 22 + i * GUI_LINE_H;
        const unsigned char *dc = G.diags[i].severity == 1 ? T->err : (G.diags[i].severity == 2 ? T->warn : T->dim);
        char line[256];
        snprintf(line, sizeof line, "%c %s:%d %s", G.diags[i].severity == 1 ? 'E' : (G.diags[i].severity == 2 ? 'W' : 'N'),
                 studio_basename(G.diags[i].file), G.diags[i].line, G.diags[i].message);
        if ((int)strlen(line) > 36) line[36] = '\0';
        gui_text(g, rx + 8, y, dc, line);
    }

    /* tabs */
    gui_box(g, ed_x, GUI_TOPBAR_H, ed_right - ed_x, GUI_TABBAR_H, T->panel2);
    int tx = ed_x + 4;
    for (int i = 0; i < G.ndocs; i++) {
        int tw = gui_text_w(G.docs[i]->name) + 34;
        if (tx + tw > ed_right) break;
        if (i == G.active) {
            gui_box(g, tx, GUI_TOPBAR_H + 2, tw, GUI_TABBAR_H - 2, T->bg);
            gui_box(g, tx, GUI_TOPBAR_H + 2, tw, 2, T->accent);
        }
        char lbl[200];
        snprintf(lbl, sizeof lbl, "%s%s", G.docs[i]->name, G.docs[i]->dirty ? " *" : "");
        gui_text(g, tx + 8, GUI_TOPBAR_H + 7, i == G.active ? T->text : T->dim, lbl);
        gui_text(g, tx + tw - 14, GUI_TOPBAR_H + 7, T->dim, "x");
        tx += tw + 2;
    }

    /* bottom panel */
    gui_box(g, 0, panel_y, w, GUI_PANEL_H, T->panel);
    gui_box(g, 0, panel_y, w, 1, T->border);
    gui_box(g, 0, panel_y + 1, w, 20, T->panel2);
    gui_box(g, 8, panel_y + 2, 64, 18, G.panel == PANEL_OUTPUT ? T->accent : T->panel2);
    gui_text(g, 16, panel_y + 7, G.panel == PANEL_OUTPUT ? T->bg : T->text, "OUTPUT");
    gui_box(g, 78, panel_y + 2, 76, 18, G.panel == PANEL_TERMINAL ? T->accent : T->panel2);
    gui_text(g, 86, panel_y + 7, G.panel == PANEL_TERMINAL ? T->bg : T->text, "TERMINAL");
    gui_box(g, 160, panel_y + 2, 58, 18, G.panel == PANEL_DEBUG ? T->accent : T->panel2);
    gui_text(g, 168, panel_y + 7, G.panel == PANEL_DEBUG ? T->bg : T->text, "DEBUG");
    int cy = panel_y + 24;
    int crows = (GUI_PANEL_H - 28) / GUI_LINE_H;
    if (crows < 1) crows = 1;
    if (G.panel == PANEL_OUTPUT) {
        /* last crows lines of output (ANSI colours stripped) */
        static char clean_empty[1] = {0};
        CPLUS_NULLABLE char *heap_clean = (CPLUS_NULLABLE char *)malloc(CSA_PROC_CAP);
        const char *clean = clean_empty;
        if (heap_clean != NULL) {
            gui_strip_ansi(G.output, G.output_len, heap_clean, CSA_PROC_CAP);
            clean = heap_clean;
        }
        const char *lines[64];
        int nlines = 0;
        int loff = 0;
        while (clean[loff] != '\0' && nlines < 64) {
            const char *lp = clean + loff;
            lines[nlines++] = lp;
            const char *nl = strchr(lp, '\n');
            if (nl == NULL) break;
            loff = (int)(nl - clean) + 1;
        }
        int start = nlines > crows ? nlines - crows : 0;
        for (int i = start; i < nlines; i++) {
            char lb[256];
            const char *e = strchr(lines[i], '\n');
            int ll = e != NULL ? (int)(e - lines[i]) : (int)strlen(lines[i]);
            if (ll > 170) ll = 170;
            memcpy(lb, lines[i], (size_t)ll);
            lb[ll] = '\0';
            const unsigned char *lc = T->text;
            if (strstr(lb, "error") != NULL) lc = T->err;
            else if (strstr(lb, "warning") != NULL) lc = T->warn;
            else if (strstr(lb, "OK") != NULL || strstr(lb, "PASS") != NULL || strstr(lb, "Ran ") != NULL) lc = T->ok;
            gui_text(g, 10, cy + (i - start) * GUI_LINE_H, lc, lb);
        }
        if (nlines == 0 && !G.build_running && !G.test_running) {
            gui_text(g, 10, cy, T->dim, "Press BUILD or TEST (top bar) to run the project.");
        }
        if (heap_clean != NULL) free(heap_clean);
    } else if (G.panel == PANEL_TERMINAL) {
        char *clean = (char *)malloc(CSA_PROC_CAP);
        if (clean != NULL) {
            gui_strip_ansi(G.pty.out, G.pty.out_len, clean, CSA_PROC_CAP);
            const char *lines[64];
            int nlines = 0;
            int loff2 = 0;
            while (clean[loff2] != '\0' && nlines < 64) {
                const char *lp = clean + loff2;
                lines[nlines++] = lp;
                const char *nl = strchr(lp, '\n');
                if (nl == NULL) break;
                loff2 = (int)(nl - clean) + 1;
            }
            int start = nlines > crows ? nlines - crows : 0;
            for (int i = start; i < nlines; i++) {
                char lb[256];
                const char *e = strchr(lines[i], '\n');
                int ll = e != NULL ? (int)(e - lines[i]) : (int)strlen(lines[i]);
                if (ll > 170) ll = 170;
                memcpy(lb, lines[i], (size_t)ll);
                lb[ll] = '\0';
                gui_text(g, 10, cy + (i - start) * GUI_LINE_H, T->text, lb);
            }
            free(clean);
        }
        if (G.term_focus) gui_text(g, w - 240, panel_y + 7, T->ok, "terminal focused - Esc to release");
        else gui_text(g, w - 210, panel_y + 7, T->dim, "click terminal to type");
        if (G.pty.done) gui_text(g, w - 420, panel_y + 7, T->warn, "shell exited - click terminal to restart");
    } else {
        int y = cy;
        if (G.debug_ready && G.lldb.stopped) {
            char hd[256];
            snprintf(hd, sizeof hd, "STOPPED at %s:%d in %s   (F5 continue, F10 step over, F11 step in)", G.lldb.stop_file, G.lldb.stop_line, G.lldb.stop_func);
            gui_text(g, 10, y, T->warn, hd);
            y += GUI_LINE_H;
            gui_text(g, 10, y, T->dim, "locals:");
            y += GUI_LINE_H;
            char *v = G.lldb.vars;
            while (*v != '\0' && y < panel_y + GUI_PANEL_H - GUI_LINE_H) {
                char *nl = strchr(v, '\n');
                int ll = nl != NULL ? (int)(nl - v) : (int)strlen(v);
                if (ll > 160) ll = 160;
                char lb[200];
                memcpy(lb, v, (size_t)ll);
                lb[ll] = '\0';
                gui_text(g, 18, y, T->text, lb);
                y += GUI_LINE_H;
                if (nl == NULL) break;
                v = nl + 1;
            }
        } else if (G.debug_ready && !G.lldb.stopped) {
            gui_text(g, 10, y, T->dim, "debugger session ended; press DEBUG to start a new session");
        } else {
            gui_text(g, 10, y, T->dim, "No debug session. Put the cursor on a line and press DEBUG.");
            y += GUI_LINE_H;
            gui_text(g, 10, y, T->dim, "cstudio builds a line-accurate debug binary and drives LLDB.");
        }
    }

    /* status bar */
    gui_box(g, 0, h - GUI_STATUS_H, w, GUI_STATUS_H, T->panel2);
    gui_box(g, 0, h - GUI_STATUS_H, w, 1, T->border);
    StudioDoc *ad = gui_active_doc();
    char st[1024];
    int ln = 0;
    int col = 0;
    if (ad != NULL) studio_cursor_line_col(ad, ad->cursor, &ln, &col);
    const char *lang = "text";
    if (ad != NULL && (studio_ends_with(ad->name, ".cp") || studio_ends_with(ad->name, ".hp") || studio_ends_with(ad->name, ".h"))) lang = "C+";
    const char *lsp_txt = G.lsp_started ? (G.lsp_ready ? "ready" : "starting") : "off";
    snprintf(st, sizeof st, "%s%s   Ln %d, Col %d   %s   |   %s   |   LSP %s   |   theme: %s",
             ad != NULL ? ad->name : "untitled", (ad != NULL && ad->dirty) ? " *" : "",
             ln + 1, col + 1, lang,
             G.status[0] != '\0' ? G.status : "ready",
             lsp_txt, T->name);
    gui_text(g, 8, h - GUI_STATUS_H + 8, T->text, st);
}

/* ================= main loop ================= */

int studio_gui_run(const char *path) {
    cplus_gfx_window g = {0};
    if (!cplus_gfx_open(&g, "cstudio", g_win_w, g_win_h)) {
        fprintf(stderr, "cstudio: cannot open SDL3 window\n");
        return 1;
    }
    SDL_StartTextInput(g.window);
    g_window = g.window;
    memset(&G, 0, sizeof G);
    G.active = -1;
    G.theme = studio_theme_get(0);
    G.active = 0;
    g_tokens = (CPLUS_NULLABLE StudioToken *)malloc(sizeof(StudioToken) * 200000);
    if (g_tokens == NULL) {
        cplus_gfx_close(&g);
        return 1;
    }
    g_win_w = 1400;
    g_win_h = 880;
    SDL_GetWindowSize(g.window, &g_win_w, &g_win_h);
    gui_open_project(path);
    gui_lsp_start();
    g_running = 1;

    while (g_running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                g_running = 0;
            } else if (ev.type == SDL_EVENT_WINDOW_RESIZED) {
                g_win_w = ev.window.data1;
                g_win_h = ev.window.data2;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                gui_mouse_down((int)ev.button.x, (int)ev.button.y);
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                const char *t = ev.text.text;
                if (t == NULL || t[0] == '\0') continue;
                if (G.find_open && G.find_focus == 1) {
                    size_t l = strlen(G.find_q);
                    if (l + strlen(t) < sizeof G.find_q - 1) strcat(G.find_q, t);
                } else if (G.find_open && G.find_focus == 2) {
                    size_t l = strlen(G.repl_q);
                    if (l + strlen(t) < sizeof G.repl_q - 1) strcat(G.repl_q, t);
                } else if (G.panel == PANEL_TERMINAL && G.term_focus) {
                    studio_pty_write(&G.pty, t, (int)strlen(t));
                } else {
                    gui_editor_text(t);
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                SDL_Keymod mod = SDL_GetModState();
                int cmd_mod = ((mod & SDL_KMOD_GUI) != 0 || (mod & SDL_KMOD_CTRL) != 0);
                if (cmd_mod) {
                    StudioDoc *d = gui_active_doc();
                    if (key == SDLK_S) {
                        if (d != NULL && studio_doc_save(d)) {
                            gui_set_status("saved");
                            if (G.lsp_ready) gui_lsp_did_change(d);
                        }
                    } else if (key == SDLK_Q) {
                        g_running = 0;
                    } else if (key == SDLK_F) {
                        G.find_open = 1;
                        G.replace_open = 0;
                        G.find_focus = 1;
                    } else if (key == SDLK_H) {
                        G.find_open = 1;
                        G.replace_open = 1;
                        G.find_focus = 1;
                    } else if (key == SDLK_R && G.find_open && G.replace_open) {
                        gui_find_replace_step();
                    } else if (key == SDLK_B) {
                        gui_start_build(0);
                    } else if (key == SDLK_T) {
                        gui_start_build(1);
                    } else if (key == SDLK_D) {
                        gui_debug_start();
                    } else if (key == SDLK_Z) {
                        if (d != NULL) {
                            if ((mod & SDL_KMOD_SHIFT) != 0) studio_redo(d);
                            else studio_undo(d);
                            gui_mark_edited();
                        }
                    } else if (key == SDLK_W) {
                        if (G.ndocs > 0 && d != NULL) {
                            int i = G.active;
                            studio_doc_free(G.docs[i]);
                            for (int k = i; k < G.ndocs - 1; k++) G.docs[k] = G.docs[k + 1];
                            G.ndocs--;
                            if (G.active >= G.ndocs) G.active = G.ndocs - 1;
                            if (G.active < 0) G.active = 0;
                        }
                    }
                    continue;
                }
                if (key == SDLK_F5) {
                    gui_debug_step("continue");
                    continue;
                }
                if (key == SDLK_F10) {
                    gui_debug_step("thread step-over");
                    continue;
                }
                if (key == SDLK_F11) {
                    gui_debug_step("thread step-in");
                    continue;
                }
                if (G.find_open) {
                    if (key == SDLK_ESCAPE) {
                        G.find_open = 0;
                        G.find_focus = 0;
                    } else if (key == SDLK_TAB && G.replace_open) {
                        G.find_focus = G.find_focus == 1 ? 2 : 1;
                    } else if (key == SDLK_BACKSPACE) {
                        char *field = G.find_focus == 1 ? G.find_q : G.repl_q;
                        size_t l = strlen(field);
                        if (l > 0) field[l - 1] = '\0';
                    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                        gui_find_next(0);
                    } else if (key == SDLK_UP) {
                        gui_find_next(1);
                    } else if (key == SDLK_DOWN) {
                        gui_find_next(0);
                    }
                    continue;
                }
                if (G.panel == PANEL_TERMINAL && G.term_focus) {
                    if (key == SDLK_ESCAPE) {
                        G.term_focus = 0;
                        continue;
                    }
                    if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                        studio_pty_write(&G.pty, "\r", 1);
                    } else if (key == SDLK_BACKSPACE) {
                        studio_pty_write(&G.pty, "\x7f", 1);
                    } else if (key == SDLK_TAB) {
                        studio_pty_write(&G.pty, "\t", 1);
                    } else if (key == SDLK_UP) {
                        studio_pty_write(&G.pty, "\x1b[A", 3);
                    } else if (key == SDLK_DOWN) {
                        studio_pty_write(&G.pty, "\x1b[B", 3);
                    } else if (key == SDLK_LEFT) {
                        studio_pty_write(&G.pty, "\x1b[D", 3);
                    } else if (key == SDLK_RIGHT) {
                        studio_pty_write(&G.pty, "\x1b[C", 3);
                    } else if (key == SDLK_C && (mod & SDL_KMOD_CTRL) != 0) {
                        studio_pty_write(&G.pty, "\x03", 1);
                    } else if (key == SDLK_D && (mod & SDL_KMOD_CTRL) != 0) {
                        studio_pty_write(&G.pty, "\x04", 1);
                    }
                    continue;
                }
                if (key == SDLK_ESCAPE) {
                    G.find_open = 0;
                    continue;
                }
                gui_editor_key(&g, key, mod);
            }
        }

        /* poll background jobs */
        if (G.build_running) {
            studio_proc_update(&G.build_proc);
            if (G.build_proc.done) {
                G.build_running = 0;
                gui_build_finished(G.build_proc.exit_code, G.build_proc.out);
            }
        }
        if (G.test_running) {
            studio_proc_update(&G.test_proc);
            if (G.test_proc.done) {
                G.test_running = 0;
                snprintf(G.output, sizeof G.output, "%s", G.test_proc.out);
                G.output_len = (int)strlen(G.output);
                if (G.test_proc.exit_code == 0) {
                    G.test_state = 2;
                    gui_set_status("TEST PASS");
                } else {
                    G.test_state = 3;
                    gui_set_status("TEST FAILED");
                }
            }
        }
        if (G.pty_started) studio_pty_update(&G.pty);
        gui_poll_lsp();
        gui_refresh_symbols();

        /* draw */
        cplus_gfx_clear(&g, G.theme->bg[0], G.theme->bg[1], G.theme->bg[2]);
        int panel_y = g_win_h - GUI_STATUS_H - GUI_PANEL_H;
        int ed_x = GUI_EXPLORER_W;
        int ed_top = GUI_TOPBAR_H + GUI_TABBAR_H;
        int ed_w = g_win_w - GUI_RIGHT_W - GUI_EXPLORER_W;
        int ed_h = panel_y - ed_top;

        gui_box(&g, ed_x, ed_top, ed_w, ed_h, G.theme->bg);
        gui_render_editor(&g, ed_x, ed_top, ed_w, ed_h);
        gui_render_panels(&g);

        /* find bar overlay at the bottom of the editor */
        if (G.find_open) {
            StudioDoc *d = gui_active_doc();
            (void)d;
            int fy = panel_y - 46;
            gui_box(&g, ed_x, fy, ed_w, 46, G.theme->panel2);
            gui_box(&g, ed_x, fy, ed_w, 1, G.theme->border);
            char fq[220];
            snprintf(fq, sizeof fq, "Find: %s%s", G.find_q, G.find_focus == 1 ? "_" : "");
            gui_text(&g, ed_x + 10, fy + 7, G.find_focus == 1 ? G.theme->text : G.theme->dim, fq);
            if (G.replace_open) {
                char rq[220];
                snprintf(rq, sizeof rq, "Replace: %s%s", G.repl_q, G.find_focus == 2 ? "_" : "");
                gui_text(&g, ed_x + 300, fy + 7, G.find_focus == 2 ? G.theme->text : G.theme->dim, rq);
            }
            gui_text(&g, ed_x + 10, fy + 26, G.theme->dim, "Enter next  Up prev  Tab switch field  Cmd+R replace  Esc close");
        }
        cplus_gfx_present(&g);
        SDL_Delay(16);
    }

    /* shutdown */
    if (G.build_running) studio_proc_kill(&G.build_proc);
    if (G.test_running) studio_proc_kill(&G.test_proc);
    if (G.pty_started) studio_pty_close(&G.pty);
    if (G.debug_ready) studio_lldb_close(&G.lldb);
    if (G.lsp_started) studio_lsp_close(&G.lsp);
    for (int i = 0; i < G.ndocs; i++) studio_doc_free(G.docs[i]);
    free(g_tokens);
    cplus_gfx_close(&g);
    return 0;
}
