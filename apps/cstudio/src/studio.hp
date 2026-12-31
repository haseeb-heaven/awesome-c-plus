/* cstudio - native development studio (IDE) written in C+.
 * Shared constants, forward declarations and free helper interfaces.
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

typedef struct StudioDiag StudioDiag;
typedef struct StudioSymbol StudioSymbol;
typedef struct StudioToken StudioToken;
typedef struct StudioTheme StudioTheme;
typedef struct StudioConfig StudioConfig;
typedef struct StudioDoc StudioDoc;
typedef struct StudioProc StudioProc;
typedef struct StudioPty StudioPty;
typedef struct StudioLspClient StudioLspClient;
typedef struct StudioLldb StudioLldb;

/* ---------- symbols (outline) ---------- */
/* kind: 0 function, 1 struct/class, 2 enum, 3 define, 4 typedef */
class StudioSymbol {
public:
    char name[96];
    char signature[160];
    int kind;
    int line;
    int col;

    StudioSymbol() {
        this->reset();
    }

    void reset() {
        this->name[0] = 0;
        this->signature[0] = 0;
        this->kind = 0;
        this->line = 0;
        this->col = 0;
    }
};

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

class StudioToken {
public:
    int start;
    int len;
    int kind;

    StudioToken() {
        this->start = 0;
        this->len = 0;
        this->kind = TK_PLAIN;
    }
};

/* ---------- lexer / symbols ---------- */
int studio_is_keyword(const char *word);
int studio_is_typeword(const char *word);
int studio_lex(const char *src, int len, StudioToken *out, int max_tokens);
int studio_symbols(const char *src, int len, StudioSymbol *out, int max_syms);
const char *studio_symbol_kind_name(int kind);
int studio_bracket_match(const char *src, int len, int pos, int *out);

/* ---------- diagnostics ---------- */
int studio_parse_diagnostics(const char *out, const char *base_dir, StudioDiag *diags, int max_diags);
const char *studio_cplus(void);
int studio_run_check(const char *file_or_dir, const char *base_dir, StudioDiag *diags, int max_diags, char *raw, int raw_cap);

/* ---------- files / search ---------- */
int studio_scan_project_flat(const char *dir, char files[][CSA_MAX_PATH], int max_files);
int studio_search_project(const char *dir, const char *query, char *out, int out_cap, int *hits);

/* ---------- themes lookup ---------- */
int studio_theme_count(void);
const StudioTheme *studio_theme_get(int index);
int studio_theme_find(const char *name);

/* ---------- json helpers ---------- */
int studio_json_escape(const char *in, char *out, int out_cap);
int studio_json_get_int(const char *json, const char *key, int *out);
int studio_json_get_string(const char *json, const char *key, char *out, int out_cap);
int studio_json_get_raw(const char *json, const char *key, char *out, int out_cap);
const char *studio_skip_ws(const char *p);
const char *studio_json_skip_value(const char *p);

/* ---------- processes / pty / lsp / debugger helpers ---------- */
int studio_run_capture(const char *dir, const char *cmd, char *out, int out_cap, int *exit_code, int timeout_ms);
int studio_lsp_server_run(void);
int studio_lsp_probe(const char *file, const char *server_cmd);
int studio_debug_prepare(const char *dir, const char *entry, char *out_bin, int out_cap);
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
CPLUS_NULLABLE StudioDoc *studio_doc_new(void);

#endif
