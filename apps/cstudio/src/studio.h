/* cstudio - native development studio (IDE) written in C+.
 * Shared types and module interfaces.
 */
#ifndef CSTUDIO_STUDIO_H
#define CSTUDIO_STUDIO_H

#include <stddef.h>
#include <stdint.h>

#define CSA_VERSION "0.1.0"
#define CSA_MAX_PATH 1024
#define CSA_MAX_TABS 16
#define CSA_MAX_FILES 1024
#define CSA_MAX_SYMBOLS 1024
#define CSA_MAX_DIAGS 256
#define CSA_MAX_THEMES 4
#define CSA_UNDO_DEPTH 64
#define CSA_PROC_CAP 131072
#define CSA_LINE_BUF 2048
#define CSASTUDIO_RESP_CAP 262144
#define CSASTUDIO_DIAG_CAP 262144
#define CSASTUDIO_LSP_READ_CAP 524288

/* ---------- diagnostics ---------- */
typedef struct {
    char file[CSA_MAX_PATH];
    int line;
    int col;
    int severity; /* 1 error, 2 warning, 3 note */
    char message[512];
} StudioDiag;

/* ---------- symbols (outline) ---------- */
/* kind: 0 function, 1 struct/class, 2 enum, 3 define, 4 typedef */
typedef struct {
    char name[96];
    char signature[160];
    int kind;
    int line;
    int col;
} StudioSymbol;

/* ---------- tokens ---------- */
enum {
    TK_PLAIN = 0,
    TK_KEYWORD = 1,
    TK_TYPE = 2,
    TK_STRING = 3,
    TK_NUMBER = 4,
    TK_COMMENT = 5,
    TK_PREPROC = 6,
    TK_FUNC = 7,
    TK_PUNCT = 8,
    TK_DIRECTIVE = 9
};

typedef struct {
    int start;
    int len;
    int kind;
} StudioToken;

/* ---------- themes ---------- */
typedef struct {
    char name[32];
    unsigned char bg[3];
    unsigned char panel[3];
    unsigned char panel2[3];
    unsigned char border[3];
    unsigned char text[3];
    unsigned char dim[3];
    unsigned char accent[3];
    unsigned char accent2[3];
    unsigned char sel[3];
    unsigned char cursor[3];
    unsigned char syn_kw[3];
    unsigned char syn_type[3];
    unsigned char syn_str[3];
    unsigned char syn_num[3];
    unsigned char syn_com[3];
    unsigned char syn_pre[3];
    unsigned char syn_fn[3];
    unsigned char syn_punct[3];
    unsigned char err[3];
    unsigned char warn[3];
    unsigned char ok[3];
} StudioTheme;

/* ---------- project config ---------- */
typedef struct {
    char name[96];
    char dir[CSA_MAX_PATH];
    char entry[256];
    char build_cmd[512];
    char test_cmd[512];
    char lsp_cmd[256];
    char theme[32];
} StudioConfig;

/* ---------- document ---------- */
typedef struct {
    char *data;
    int len;
    int cap;
    int cursor;
    int dirty;
    int view_top;
    int undo_n;
    int redo_n;
    char *undo[CSA_UNDO_DEPTH];
    int undo_len[CSA_UNDO_DEPTH];
    char *redo[CSA_UNDO_DEPTH];
    int redo_len[CSA_UNDO_DEPTH];
    char path[CSA_MAX_PATH];
    char name[160];
} StudioDoc;

/* ---------- child process with captured output ---------- */
typedef struct {
    int pid;
    int fd;
    int active;
    int exit_code;
    int done;
    char out[CSA_PROC_CAP];
    int out_len;
} StudioProc;

/* ---------- pty terminal ---------- */
typedef struct {
    int pid;
    int fd;
    int active;
    int done;
    int exit_code;
    char out[CSA_PROC_CAP];
    int out_len;
} StudioPty;

/* ---------- LSP client ---------- */
typedef struct {
    int pid;
    int wfd;
    int rfd;
    int active;
    int next_id;
    char buf[CSA_PROC_CAP];
    int buf_len;
} StudioLspClient;

/* ---------- debugger (LLDB) ---------- */
typedef struct {
    int pid;
    int wfd;
    int rfd;
    int active;
    int stopped;
    int ready;
    char buf[131072];
    int buf_len;
    char stop_file[256];
    int stop_line;
    char stop_func[160];
    char vars[8192];
    char bt[16384];
    char last_out[8192];
} StudioLldb;

/* ---------- text buffer ---------- */
CPLUS_NULLABLE StudioDoc *studio_doc_new(void);
void studio_doc_free(CPLUS_NULLABLE StudioDoc *d);
int studio_doc_load(StudioDoc *d, const char *path);
int studio_doc_save(StudioDoc *d);
int studio_doc_save_as(StudioDoc *d, const char *path);
int studio_doc_set_text(StudioDoc *d, const char *text, int len);
int studio_insert_text(StudioDoc *d, const char *text, int len);
int studio_backspace(StudioDoc *d);
int studio_delete_fwd(StudioDoc *d);
int studio_undo(StudioDoc *d);
int studio_redo(StudioDoc *d);
void studio_cursor_line_col(const StudioDoc *d, int offset, int *line, int *col);
int studio_offset_of(const StudioDoc *d, int line, int col);
int studio_line_count(const StudioDoc *d);
void studio_line_bounds(const StudioDoc *d, int line, int *start, int *end);
int studio_line_len(const StudioDoc *d, int line);
void studio_move_vertical(StudioDoc *d, int dir);
void studio_move_home(StudioDoc *d);
void studio_move_end(StudioDoc *d);
int studio_find(const StudioDoc *d, const char *needle, int from, int *out_pos, int wrap);
int studio_replace_one(StudioDoc *d, const char *needle, const char *repl, int from, int *out_pos);
int studio_replace_all(StudioDoc *d, const char *needle, const char *repl);

/* ---------- lexer / symbols ---------- */
int studio_is_keyword(const char *word);
int studio_is_typeword(const char *word);
int studio_lex(const char *src, int len, StudioToken *out, int max_tokens);
int studio_symbols(const char *src, int len, StudioSymbol *out, int max_syms);
const char *studio_symbol_kind_name(int kind);
int studio_bracket_match(const char *src, int len, int pos, int *out);

/* ---------- diagnostics ---------- */
int studio_parse_diagnostics(const char *out, const char *base_dir, StudioDiag *diags, int max_diags);
void studio_diag_print(const StudioDiag *d, int json);
const char *studio_cplus(void);
int studio_run_check(const char *file_or_dir, const char *base_dir, StudioDiag *diags, int max_diags, char *raw, int raw_cap);

/* ---------- project config / files ---------- */
int studio_config_load(const char *dir, StudioConfig *cfg);
void studio_config_print(const StudioConfig *cfg);
int studio_scan_project_flat(const char *dir, char files[][CSA_MAX_PATH], int max_files);
int studio_search_project(const char *dir, const char *query, char *out, int out_cap, int *hits);

/* ---------- themes ---------- */
int studio_theme_count(void);
const StudioTheme *studio_theme_get(int index);
int studio_theme_find(const char *name);
void studio_theme_print(const StudioTheme *t);

/* ---------- json helpers ---------- */
int studio_json_escape(const char *in, char *out, int out_cap);
int studio_json_get_int(const char *json, const char *key, int *out);
int studio_json_get_string(const char *json, const char *key, char *out, int out_cap);
int studio_json_get_raw(const char *json, const char *key, char *out, int out_cap);
const char *studio_skip_ws(const char *p);
const char *studio_json_skip_value(const char *p);

/* ---------- processes / pty / lsp / debugger ---------- */
int studio_proc_start(StudioProc *p, const char *dir, const char *cmd);
int studio_proc_update(StudioProc *p);
void studio_proc_kill(StudioProc *p);
int studio_run_capture(const char *dir, const char *cmd, char *out, int out_cap, int *exit_code, int timeout_ms);
int studio_pty_start(StudioPty *p, const char *dir, const char *cmd, int cols, int rows);
int studio_pty_update(StudioPty *p);
void studio_pty_write(StudioPty *p, const char *data, int len);
void studio_pty_resize(StudioPty *p, int cols, int rows);
void studio_pty_close(StudioPty *p);
int studio_lsp_spawn(StudioLspClient *c, const char *dir, const char *cmd);
int studio_lsp_send(StudioLspClient *c, const char *body);
int studio_lsp_send_request(StudioLspClient *c, const char *method, const char *params, int *out_id);
int studio_lsp_read(StudioLspClient *c, char *out, int out_cap, int timeout_ms);
void studio_lsp_close(StudioLspClient *c);
int studio_lsp_server_run(void);
int studio_lsp_probe(const char *file, const char *server_cmd);
int studio_debug_prepare(const char *dir, const char *entry, char *out_bin, int out_cap);
int studio_lldb_start(StudioLldb *dbg, const char *binary);
int studio_lldb_cmd(StudioLldb *dbg, const char *cmd, int timeout_ms);
int studio_lldb_break(StudioLldb *dbg, const char *file, int line);
int studio_lldb_run(StudioLldb *dbg, int timeout_ms);
int studio_lldb_step(StudioLldb *dbg, const char *cmd, int timeout_ms);
int studio_lldb_refresh_stop(StudioLldb *dbg);
void studio_lldb_close(StudioLldb *dbg);
int studio_debug_probe(const char *project_dir, const char *file, int line);

/* ---------- GUI ---------- */
int studio_gui_run(const char *path);

/* ---------- misc ---------- */
extern char g_csa_self[CSA_MAX_PATH];
CPLUS_NULLABLE char *studio_slurp(const char *path, int *out_len);
long long studio_now_ms(void);
const char *studio_basename(const char *path);
void studio_join_path(char *out, int cap, const char *a, const char *b);
int studio_ends_with(const char *s, const char *suffix);
void studio_sanitize_line(char *s);

#endif
