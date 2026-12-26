/*
 * smoo_core.h — headless core of smoo: piece-table text buffer, undo/redo
 * history, find/replace, syntax classification, workspace tree and recent
 * files. Compiled in C+'s default checked mode.
 */
#ifndef SMOO_CORE_H
#define SMOO_CORE_H
#include <stdint.h>
#include <stddef.h>
#include "cplus/cplus.h"

#define SMOO_PAGE_BYTES 65536
#define SMOO_UNDO_DEPTH 256
#define SMOO_ADD_CHUNK 65536
#define SMOO_SRC_ORIG 0
#define SMOO_SRC_ADD 1
#define SMOO_PATH_MAX 1024
#define SMOO_EOL_LF 0
#define SMOO_EOL_CRLF 1
#define SMOO_TREE_MAX 2048

typedef struct SmooPage {
    struct SmooPage *CPLUS_NULLABLE next;
    uint32_t used;
    uint32_t cap;
    CPLUS_NULLABLE unsigned char *data;
} SmooPage;

typedef struct {
    CPLUS_NULLABLE SmooPage *head;
    CPLUS_NULLABLE SmooPage *tail;
    uint32_t pages;
    uint64_t bytes;
} SmooArena;

typedef struct {
    uint32_t start;
    uint32_t len;
    uint8_t src;
} SmooPiece;

typedef struct {
    uint32_t npieces;
    uint32_t add_len;
    uint32_t total_len;
    CPLUS_NULLABLE SmooPiece *pieces;
} SmooSnapshot;

typedef struct {
    CPLUS_NULLABLE unsigned char *data;
} SmooChunk;

typedef struct SmooDoc {
    SmooArena arena;
    CPLUS_NULLABLE unsigned char *orig;
    uint32_t orig_len;
    CPLUS_NULLABLE SmooChunk *chunks;
    uint32_t nchunks;
    uint32_t chunks_cap;
    uint32_t add_len;
    CPLUS_NULLABLE SmooPiece *pieces;
    uint32_t npieces;
    uint32_t pieces_cap;
    uint32_t total_len;
    CPLUS_NULLABLE SmooSnapshot *undo;
    int undo_count;
    int undo_cap;
    CPLUS_NULLABLE SmooSnapshot *redo;
    int redo_count;
    int redo_cap;
    CPLUS_NULLABLE uint32_t *line_starts;
    uint32_t nlines;
    uint32_t line_cap;
    int lines_valid;
    int eol;
    int group_open;
    int group_pushed;
    uint32_t version;
    CPLUS_NULLABLE char *name_hint;
    int st_lines;
    int st_words;
    int st_chars;
    int st_valid;
    CPLUS_NULLABLE char *scache;
    uint32_t scache_len;
    uint32_t scache_ver;
    int scache_valid;
    CPLUS_NULLABLE char *scache_low;
    uint32_t scache_low_ver;
    int scache_low_valid;
} SmooDoc;

/* ------------------------------------------------------------- documents */
CPLUS_NULLABLE SmooDoc *smoo_doc_new(void);
void smoo_doc_free(CPLUS_NULLABLE SmooDoc *d);
CPLUS_NULLABLE SmooDoc *smoo_doc_from_file(const char *path);
int smoo_doc_load_file(SmooDoc *d, const char *path);
int smoo_doc_save_file(const SmooDoc *d, const char *path);
/* Crash-safe save: writes a temp file in the target directory, fsyncs it,
 * renames it over the target and fsyncs the directory. When `backup` is set
 * and the target exists, the previous contents are copied to "<path>~".
 * Returns 1 on success; on failure returns 0 and writes a reason into `err`. */
int smoo_doc_save_file_ex(const SmooDoc *d, const char *path, int backup, CPLUS_NULLABLE char *err, int errcap);
int smoo_path_writable(const char *path);
int smoo_doc_set_text(CPLUS_NULLABLE SmooDoc *d, CPLUS_NULLABLE const char *text, uint32_t len);
uint32_t smoo_to_string(const SmooDoc *d, char *out, uint32_t cap);
int smoo_doc_set_eol(SmooDoc *d, int eol);
int smoo_doc_detect_eol(const char *buf, uint32_t len);

/* --------------------------------------------------------------- editing */
int smoo_insert(CPLUS_NULLABLE SmooDoc *d, uint32_t pos, CPLUS_NULLABLE const char *text, uint32_t len);
int smoo_delete(CPLUS_NULLABLE SmooDoc *d, uint32_t pos, uint32_t len);
int smoo_replace_at(SmooDoc *d, uint32_t pos, uint32_t old_len, CPLUS_NULLABLE const char *text, uint32_t new_len);
void smoo_undo_begin(SmooDoc *d);
void smoo_undo_end(SmooDoc *d);
int smoo_undo(CPLUS_NULLABLE SmooDoc *d);
int smoo_redo(CPLUS_NULLABLE SmooDoc *d);
int smoo_can_undo(const SmooDoc *d);
int smoo_can_redo(const SmooDoc *d);
uint32_t smoo_copy_range(const SmooDoc *d, uint32_t pos, uint32_t len, CPLUS_NULLABLE char *out, uint32_t cap);
uint32_t smoo_char_at(const SmooDoc *d, uint32_t pos);

/* ----------------------------------------------------------- line access */
void smoo_ensure_lines(SmooDoc *d);
uint32_t smoo_line_count(SmooDoc *d);
uint32_t smoo_line_of(SmooDoc *d, uint32_t pos);
uint32_t smoo_line_start(SmooDoc *d, uint32_t line);
uint32_t smoo_line_end(SmooDoc *d, uint32_t line);
uint32_t smoo_pos_of_line_col(SmooDoc *d, uint32_t line, uint32_t col);
void smoo_stats_bytes(CPLUS_NULLABLE const char *text, size_t len, CPLUS_NULLABLE int *lines, CPLUS_NULLABLE int *words, CPLUS_NULLABLE int *chars);
void smoo_doc_stats(SmooDoc *d, CPLUS_NULLABLE int *lines, CPLUS_NULLABLE int *words, CPLUS_NULLABLE int *chars);

/* ----------------------------------------------------------- find/replace */
typedef struct {
    uint32_t pos;
    uint32_t len;
    int index;
    int total;
} SmooMatch;

int smoo_find(const SmooDoc *d, const char *q, uint32_t from, int backward, int wrap, int ignore_case, CPLUS_NULLABLE uint32_t *out_pos);
int smoo_find_from(const SmooDoc *d, const char *q, uint32_t from, int backward, int wrap, int ignore_case, CPLUS_NULLABLE SmooMatch *out);
int smoo_count_matches(const SmooDoc *d, const char *q, int ignore_case);
int smoo_replace_all(SmooDoc *d, const char *q, const char *repl, int ignore_case);
int smoo_replace_one(SmooDoc *d, uint32_t pos, const char *q, const char *repl);

/* ------------------------------------------------------------ regex engine */
typedef struct {
    uint32_t pos;
    uint32_t len;
    uint32_t gpos[10];
    uint32_t glen[10];
    int ngroups;
    int index;
    int total;
} SmooRegexMatch;

int smoo_regex_valid(const char *pattern);
int smoo_regex_find_from(const SmooDoc *d, const char *pattern, uint32_t from, int backward, int wrap, int icase, CPLUS_NULLABLE SmooRegexMatch *out);
int smoo_regex_count(const SmooDoc *d, const char *pattern, int icase);
int smoo_regex_replace_all(SmooDoc *d, const char *pattern, const char *repl, int icase);
int smoo_regex_replace_one(SmooDoc *d, uint32_t pos, const char *pattern, const char *repl, int icase);

/* ----------------------------------------------------------- line operations */
typedef enum {
    SMOO_LINEOP_DUPLICATE = 1,
    SMOO_LINEOP_MOVE_UP,
    SMOO_LINEOP_MOVE_DOWN,
    SMOO_LINEOP_COMMENT,
    SMOO_LINEOP_INDENT,
    SMOO_LINEOP_OUTDENT,
    SMOO_LINEOP_DELETE,
    SMOO_LINEOP_TRIM
} SmooLineOp;

const char *smoo_comment_prefix(const char *path);
int smoo_line_op(SmooDoc *d, int op, uint32_t sel_lo, uint32_t sel_hi, const char *comment_prefix, int tab_width, CPLUS_NULLABLE uint32_t *out_lo, CPLUS_NULLABLE uint32_t *out_hi);

/* --------------------------------------------------------------- settings */
#define SMOO_MAX_SESSION_FILES 16
typedef struct {
    int theme;
    int font_pt;
    int wrap;
    int sidebar;
    int restore_session;
    int tab_width;
    int find_regex;
    int active_tab;
    char workspace[SMOO_PATH_MAX];
    int nsession;
    char session[SMOO_MAX_SESSION_FILES][SMOO_PATH_MAX];
} SmooSettings;

void smoo_settings_defaults(SmooSettings *s);
int smoo_settings_load(SmooSettings *s);
int smoo_settings_save(const SmooSettings *s);
void smoo_settings_path(char *out, int cap);
int smoo_theme_from_name(const char *name);
const char *smoo_theme_name(int theme);

/* ---------------------------------------------------------------- PNG output */
int smoo_write_png(const char *path, int w, int h, const unsigned char *rgba);

/* ----------------------------------------------------- syntax highlighting */
typedef enum {
    SMOO_LANG_TEXT = 0,
    SMOO_LANG_C,
    SMOO_LANG_PYTHON,
    SMOO_LANG_JS,
    SMOO_LANG_JSON,
    SMOO_LANG_MARKDOWN,
    SMOO_LANG_SHELL,
    SMOO_LANG_COUNT
} SmooLang;

typedef enum {
    SMOO_ST_NORMAL = 0,
    SMOO_ST_KEYWORD,
    SMOO_ST_STRING,
    SMOO_ST_COMMENT,
    SMOO_ST_NUMBER,
    SMOO_ST_TYPE,
    SMOO_ST_PREPROC,
    SMOO_ST_HEADING,
    SMOO_ST_COUNT
} SmooStyle;

SmooLang smoo_lang_from_path(const char *path);
const char *smoo_lang_name(SmooLang lang);
int smoo_hl_line(SmooLang lang, CPLUS_NULLABLE const char *line, int len, int state_in, CPLUS_NULLABLE uint8_t *styles, CPLUS_NULLABLE int *state_out);

/* ----------------------------------------------------------- workspace tree */
typedef struct {
    char name[256];
    char path[SMOO_PATH_MAX];
    int is_dir;
    int depth;
} SmooTreeEntry;

typedef struct {
    char name[256];
    char path[SMOO_PATH_MAX];
    int is_dir;
} SmooDirEntry;

int smoo_dir_list(const char *dir, CPLUS_NULLABLE SmooDirEntry *out, int max);
int smoo_tree_build(const char *root, CPLUS_NULLABLE SmooTreeEntry *out, int max, int max_depth);
int smoo_path_is_dir(const char *path);
const char *smoo_basename_ptr(const char *path);
void smoo_parent_dir(const char *path, char *out, int cap);
void smoo_join_path(const char *a, const char *b, char *out, int cap);
int smoo_mkdirs(const char *dir);

/* ------------------------------------------------------------ recent files */
int smoo_recent_load(CPLUS_NULLABLE char *out, int entry_cap, int max);
void smoo_recent_add(const char *path);
void smoo_recent_remove(const char *path);

/* -------------------------------------------------------------- benchmarks */
int smoo_bench_run(const char *path, int iterations);
int smoo_bench_ui_run(const char *path, int frames);

CPLUS_NULLABLE const char *smoo_selftest_run(void);
void smoo_run_gui(CPLUS_NULLABLE const char *path, CPLUS_NULLABLE const char *folder);
void smoo_gui_set_screenshot(const char *out, const char *scene);
void smoo_gui_add_file(const char *path);

#endif
