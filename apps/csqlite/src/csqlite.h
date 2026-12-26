/* csqlite.h — public C API for csqlite, the embedded relational SQL database
 * written in C+.
 *
 * The API mirrors the shape of SQLite's C API so an embedding application can
 * open a single-file database, run SQL, and use prepared statements with
 * bound parameters.  A CLI (`csqlite`) is built on the same engine.
 *
 * Build a linkable library object with:
 *   c+ -c src/csqlite_lib.cp --release --sanitize=none -o bin/csqlite.o
 * and link it with the C+ runtime archive shipped in the SDK:
 *   cc app.c bin/csqlite.o "$CPLUS_SDK/lib/libcplus_runtime.a" -o app
 */
#ifndef CSQLITE_H
#define CSQLITE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct csqlite csqlite;
typedef struct csqlite_stmt csqlite_stmt;

/* Result codes (same numeric values as SQLite's primary codes). */
#define CSQLITE_OK        0
#define CSQLITE_ERROR     1
#define CSQLITE_BUSY      5
#define CSQLITE_READONLY 8
#define CSQLITE_ROW     100
#define CSQLITE_DONE    101

/* Column value storage classes. */
#define CSQLITE_INTEGER 1
#define CSQLITE_FLOAT   2
#define CSQLITE_TEXT    3
#define CSQLITE_BLOB    4
#define CSQLITE_NULL    5

/* Open flags for csqlite_open_v2(). */
#define CSQLITE_OPEN_READONLY  0x01
#define CSQLITE_OPEN_READWRITE 0x02
#define CSQLITE_OPEN_CREATE    0x04

/* Lifecycle.  csqlite_open() opens read-write and creates the file when it
 * does not exist.  csqlite_open_v2() takes explicit flags. */
int  csqlite_open(const char *path, csqlite **out);
int  csqlite_open_v2(const char *path, csqlite **out, int flags);
int  csqlite_close(csqlite *db);

/* One-shot execution of one or more `;`-separated statements.  On failure
 * *errmsg receives a malloc'd message the caller must free() (or NULL). */
int  csqlite_exec(csqlite *db, const char *sql, char **errmsg);

/* Prepared statements. */
int  csqlite_prepare(csqlite *db, const char *sql, csqlite_stmt **stmt);
int  csqlite_bind_int64(csqlite_stmt *stmt, int index, int64_t value);
int  csqlite_bind_double(csqlite_stmt *stmt, int index, double value);
int  csqlite_bind_text(csqlite_stmt *stmt, int index, const char *value, int len);
int  csqlite_bind_blob(csqlite_stmt *stmt, int index, const void *value, int len);
int  csqlite_bind_null(csqlite_stmt *stmt, int index);
int  csqlite_step(csqlite_stmt *stmt);
int  csqlite_reset(csqlite_stmt *stmt);
int  csqlite_finalize(csqlite_stmt *stmt);
int  csqlite_bind_parameter_count(csqlite_stmt *stmt);

/* Result columns (valid while the current row is live). */
int         csqlite_column_count(csqlite_stmt *stmt);
const char *csqlite_column_name(csqlite_stmt *stmt, int col);
int         csqlite_column_type(csqlite_stmt *stmt, int col);
int64_t     csqlite_column_int64(csqlite_stmt *stmt, int col);
double      csqlite_column_double(csqlite_stmt *stmt, int col);
const char *csqlite_column_text(csqlite_stmt *stmt, int col);
const void *csqlite_column_blob(csqlite_stmt *stmt, int col);
int         csqlite_column_bytes(csqlite_stmt *stmt, int col);

/* Diagnostics on a connection. */
int         csqlite_changes(csqlite *db);
int64_t     csqlite_last_insert_rowid(csqlite *db);
const char *csqlite_errmsg(csqlite *db);
int         csqlite_errcode(csqlite *db);
int         csqlite_busy_timeout(csqlite *db, int ms);
int         csqlite_page_count(csqlite *db);
int         csqlite_page_size(csqlite *db);
int         csqlite_total_changes(csqlite *db);

/* Engine identity and open diagnostics. */
const char *csqlite_version(void);
int         csqlite_libversion_number(void);
const char *csqlite_last_open_error(void);

#ifdef __cplusplus
}
#endif

#endif /* CSQLITE_H */
