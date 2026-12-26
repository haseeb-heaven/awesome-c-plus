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
} SmooDoc;

/* ------------------------------------------------------------- documents */
CPLUS_NULLABLE SmooDoc *smoo_doc_new(void);
void smoo_doc_free(CPLUS_NULLABLE SmooDoc *d);
CPLUS_NULLABLE SmooDoc *smoo_doc_from_file(const char *path);
int smoo_doc_load_file(SmooDoc *d, const char *path);
int smoo_doc_save_file(const SmooDoc *d, const char *path);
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

CPLUS_NULLABLE const char *smoo_selftest_run(void);
void smoo_run_gui(CPLUS_NULLABLE const char *path, CPLUS_NULLABLE const char *folder);

#endif
