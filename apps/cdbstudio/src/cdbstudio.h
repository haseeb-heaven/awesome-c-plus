/*
 * cdbstudio.h — public types and core API of cdbstudio, a desktop database
 * studio for SQLite files and CSV files (SQLite-backed in memory, written back
 * on save). The engine lives in cdb_core.hp, the SDL3 UI in cdb_gui.hp and
 * the CLI entry point in cdbstudio.cp.
 */
#ifndef CDBSTUDIO_H
#define CDBSTUDIO_H

#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>
#include "cplus/cplus.h"

#define CDB_VERSION "1.0.0"
#define CDB_QUERY_ROW_LIMIT 200000
#define CDB_BROWSE_ROW_LIMIT 5000
#define CDB_HISTORY_KEEP 500
#define CDB_PATH_MAX 1024

/* ---------- growable byte buffer ---------- */

typedef struct {
    CPLUS_NULLABLE char *data;
    size_t len;
    size_t cap;
} CdbBuf;

void cdb_buf_init(CdbBuf *b);
void cdb_buf_free(CdbBuf *b);
int cdb_buf_reserve(CdbBuf *b, size_t extra);
int cdb_buf_append(CdbBuf *b, const char *s, size_t n);
int cdb_buf_puts(CdbBuf *b, const char *s);
int cdb_buf_putc(CdbBuf *b, char c);
CPLUS_NULLABLE char *cdb_buf_take(CdbBuf *b);

/* ---------- schema metadata ---------- */

typedef struct {
    CPLUS_NULLABLE char *name;
    char type[32];
    int notnull;
    int pk;
    CPLUS_NULLABLE char *dflt; /* NULL when the column has no default */
} CdbColumn;

typedef struct {
    CPLUS_NULLABLE CdbColumn *items;
    int count;
} CdbColumnList;

typedef struct {
    CPLUS_NULLABLE char *name;
    char kind[16]; /* "table" or "view" */
    long long rows; /* -1 when the row count could not be read */
    int ncols;
} CdbTableInfo;

typedef struct {
    CPLUS_NULLABLE CdbTableInfo *items;
    int count;
} CdbTableList;

/* ---------- result set ---------- */

typedef struct {
    CPLUS_NULLABLE char **cols;          /* ncols column names */
    CPLUS_NULLABLE char **cells;         /* nrows * ncols, malloc'd (NULL for SQL NULL) */
    CPLUS_NULLABLE unsigned char *nulls; /* nrows * ncols, 1 when the cell is SQL NULL */
    CPLUS_NULLABLE long long *rowids;    /* nrows rowids when has_rowid (table browse) */
    int ncols;
    int nrows;
    int cap_rows;
    int has_rowid;
    int truncated;
    int rows_changed;
    double elapsed_ms;
} CdbResult;

/* ---------- connection ---------- */

typedef enum { CDB_KIND_SQLITE = 0, CDB_KIND_CSV = 1 } CdbKind;

typedef struct {
    CPLUS_NULLABLE sqlite3 *db;
    CdbKind kind;
    char path[CDB_PATH_MAX];
    char table[256]; /* CSV connections: the single imported table name */
    int dirty;       /* CSV connection has un-saved in-memory changes */
    int read_only;
} CdbConn;

/* ---------- query history ---------- */

typedef struct {
    CPLUS_NULLABLE char *sql;
    CPLUS_NULLABLE char *ts;
    int ok;
    double ms;
    int rows;
} CdbHistEntry;

typedef struct {
    CPLUS_NULLABLE CdbHistEntry *items;
    int count;
    int cap;
} CdbHistList;

/* ---------- engine API (cdb_core.hp) ---------- */

int cdb_open(CdbConn *c, const char *target, char *err, size_t errlen);
int cdb_open_ex(CdbConn *c, const char *target, int allow_create, char *err,
                size_t errlen);
void cdb_close(CdbConn *c);
int cdb_tables(CdbConn *c, CdbTableList *list, char *err, size_t errlen);
void cdb_tables_free(CdbTableList *list);
int cdb_table_columns(CdbConn *c, const char *table, CdbColumnList *cols,
                      char *err, size_t errlen);
void cdb_columns_free(CdbColumnList *cols);
CPLUS_NULLABLE char *cdb_table_ddl(CdbConn *c, const char *table);
int cdb_query(CdbConn *c, const char *sql, CdbResult *res, char *err,
              size_t errlen);
void cdb_result_free(CdbResult *res);
int cdb_table_data(CdbConn *c, const char *table, CdbResult *res, char *err,
                   size_t errlen);
int cdb_update_cell(CdbConn *c, const char *table, long long rowid,
                    const char *col, const char *value, int is_null, char *err,
                    size_t errlen);
int cdb_insert_row(CdbConn *c, const char *table, long long *new_rowid,
                   char *err, size_t errlen);
int cdb_delete_row(CdbConn *c, const char *table, long long rowid, char *err,
                   size_t errlen);
int cdb_import_csv(CdbConn *c, const char *csv_path, const char *table,
                   long long *rows_in, char *err, size_t errlen);
int cdb_save_csv(CdbConn *c, char *err, size_t errlen);
int cdb_result_to_csv(const CdbResult *res, const char *path, char *err,
                      size_t errlen);
int cdb_result_to_json(const CdbResult *res, const char *path, char *err,
                       size_t errlen);
void cdb_table_name_from_path(const char *path, char *out, size_t outlen);

/* ---------- history API ---------- */

int cdb_history_path(char *out, size_t outlen, const char *override_path);
int cdb_history_load(const char *path, CdbHistList *list);
void cdb_history_free(CdbHistList *list);
int cdb_history_append(const char *path, const char *sql, int ok, double ms,
                       int rows);
int cdb_history_clear(const char *path);

/* ---------- GUI API (cdb_gui.hp) ---------- */

int cdb_run_gui(const char *db_path, const char *initial_sql, int tab,
                int frames);
int cdb_render_frame(const char *db_path, const char *initial_sql, int tab,
                     const char *out_bmp, int scale);

#endif
