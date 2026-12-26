/* C API end-to-end test: compiled with the C compiler and linked against the
 * C+ library object (apps/csqlite/bin/csqlite.o) and libcplus_runtime.a. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "csqlite.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                           \
    do {                                                                      \
        checks++;                                                             \
        if (!(cond)) {                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            failures++;                                                       \
        }                                                                     \
    } while (0)

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: c_api_test DBFILE\n");
        return 2;
    }
    const char *path = argv[1];
    remove(path);
    char journal[512];
    snprintf(journal, sizeof(journal), "%s-journal", path);
    remove(journal);

    csqlite *db = 0;
    CHECK(csqlite_open(path, &db) == CSQLITE_OK);
    CHECK(db != 0);
    CHECK(strcmp(csqlite_version(), "0.1.0") == 0);
    CHECK(csqlite_libversion_number() == 100);
    CHECK(csqlite_page_size(db) == 4096);
    CHECK(csqlite_page_count(db) >= 2);

    char *err = 0;
    CHECK(csqlite_exec(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT NOT NULL, score REAL);"
                           "CREATE INDEX idx_name ON t(name);", &err) == CSQLITE_OK);
    CHECK(err == 0);

    /* prepared INSERT with bound parameters, reset and reuse */
    csqlite_stmt *ins = 0;
    CHECK(csqlite_prepare(db, "INSERT INTO t (name, score) VALUES (?, ?)", &ins) == CSQLITE_OK);
    CHECK(csqlite_bind_parameter_count(ins) == 2);
    const char *names[3] = {"ada", "grace", "linus"};
    for (int i = 0; i < 3; i++) {
        CHECK(csqlite_bind_text(ins, 1, names[i], -1) == CSQLITE_OK);
        CHECK(csqlite_bind_double(ins, 2, (double)(i + 1) * 1.5) == CSQLITE_OK);
        CHECK(csqlite_step(ins) == CSQLITE_DONE);
        CHECK(csqlite_changes(db) == 1);
        CHECK(csqlite_last_insert_rowid(db) == i + 1);
        CHECK(csqlite_reset(ins) == CSQLITE_OK);
    }
    CHECK(csqlite_bind_int64(ins, 5, 1) == CSQLITE_ERROR); /* out of range parameter */
    CHECK(csqlite_finalize(ins) == CSQLITE_OK);

    /* prepared SELECT with a bound parameter */
    csqlite_stmt *sel = 0;
    CHECK(csqlite_prepare(db, "SELECT id, name, score FROM t WHERE score >= ? ORDER BY id", &sel) == CSQLITE_OK);
    CHECK(csqlite_bind_double(sel, 1, 2.0) == CSQLITE_OK);
    CHECK(csqlite_column_count(sel) == 3);
    CHECK(strcmp(csqlite_column_name(sel, 0), "id") == 0);
    CHECK(strcmp(csqlite_column_name(sel, 1), "name") == 0);
    CHECK(strcmp(csqlite_column_name(sel, 2), "score") == 0);
    int rows = 0;
    int rc = CSQLITE_ROW;
    while (rc == CSQLITE_ROW) {
        rc = csqlite_step(sel);
        if (rc != CSQLITE_ROW) break;
        rows++;
        CHECK(csqlite_column_type(sel, 0) == CSQLITE_INTEGER);
        CHECK(csqlite_column_type(sel, 1) == CSQLITE_TEXT);
        CHECK(csqlite_column_type(sel, 2) == CSQLITE_FLOAT);
        if (rows == 1) {
            CHECK(csqlite_column_int64(sel, 0) == 2);
            CHECK(strcmp(csqlite_column_text(sel, 1), "grace") == 0);
            CHECK(csqlite_column_double(sel, 2) == 3.0);
            CHECK(csqlite_column_bytes(sel, 1) == 5);
        }
    }
    CHECK(rc == CSQLITE_DONE);
    CHECK(rows == 2);
    CHECK(csqlite_finalize(sel) == CSQLITE_OK);

    /* binding by position with an integer and NULL */
    csqlite_stmt *q = 0;
    CHECK(csqlite_prepare(db, "SELECT count(*) FROM t WHERE score > ? AND name != ?", &q) == CSQLITE_OK);
    CHECK(csqlite_bind_double(q, 1, 1.0) == CSQLITE_OK);
    CHECK(csqlite_bind_text(q, 2, "ada", 3) == CSQLITE_OK);
    CHECK(csqlite_step(q) == CSQLITE_ROW);
    CHECK(csqlite_column_int64(q, 0) == 2);
    CHECK(csqlite_step(q) == CSQLITE_DONE);
    CHECK(csqlite_reset(q) == CSQLITE_OK);
    CHECK(csqlite_bind_null(q, 2) == CSQLITE_OK);
    CHECK(csqlite_bind_int64(q, 1, 100) == CSQLITE_OK);
    CHECK(csqlite_finalize(q) == CSQLITE_OK);

    /* transactions: rollback discards, commit persists */
    CHECK(csqlite_exec(db, "BEGIN", 0) == CSQLITE_OK);
    CHECK(csqlite_exec(db, "INSERT INTO t (name, score) VALUES ('temp', 9.0)", 0) == CSQLITE_OK);
    CHECK(csqlite_exec(db, "ROLLBACK", 0) == CSQLITE_OK);
    csqlite_stmt *cnt = 0;
    CHECK(csqlite_prepare(db, "SELECT count(*) FROM t", &cnt) == CSQLITE_OK);
    CHECK(csqlite_step(cnt) == CSQLITE_ROW);
    CHECK(csqlite_column_int64(cnt, 0) == 3);
    CHECK(csqlite_finalize(cnt) == CSQLITE_OK);
    CHECK(csqlite_exec(db, "BEGIN; INSERT INTO t (name, score) VALUES ('kept', 4.5); COMMIT;", 0) == CSQLITE_OK);
    CHECK(csqlite_total_changes(db) == 5); /* rolled-back rows are counted, like SQLite */

    /* error reporting */
    csqlite_stmt *bad = 0;
    CHECK(csqlite_prepare(db, "SELEC broken", &bad) == CSQLITE_ERROR);
    CHECK(strlen(csqlite_errmsg(db)) > 0);
    CHECK(csqlite_errcode(db) == CSQLITE_ERROR);
    char *err2 = 0;
    CHECK(csqlite_exec(db, "INSERT INTO t (id, name) VALUES (1, 'dup')", &err2) == CSQLITE_ERROR);
    CHECK(err2 != 0 && strstr(err2, "UNIQUE constraint failed") != 0);
    free(err2);
    csqlite_stmt *nul = 0;
    CHECK(csqlite_prepare(db, "SELECT 1", &nul) == CSQLITE_OK);
    CHECK(csqlite_step(nul) == CSQLITE_ROW);
    CHECK(csqlite_column_type(nul, 0) == CSQLITE_INTEGER);
    CHECK(csqlite_finalize(nul) == CSQLITE_OK);

    CHECK(csqlite_close(db) == CSQLITE_OK);

    /* reopen read-write: data persisted */
    csqlite *db2 = 0;
    CHECK(csqlite_open(path, &db2) == CSQLITE_OK);
    CHECK(csqlite_prepare(db2, "SELECT count(*) FROM t", &cnt) == CSQLITE_OK);
    CHECK(csqlite_step(cnt) == CSQLITE_ROW);
    CHECK(csqlite_column_int64(cnt, 0) == 4);
    CHECK(csqlite_finalize(cnt) == CSQLITE_OK);
    CHECK(csqlite_close(db2) == CSQLITE_OK);

    /* readonly open rejects writes with a clear error */
    csqlite *ro = 0;
    CHECK(csqlite_open_v2(path, &ro, CSQLITE_OPEN_READONLY) == CSQLITE_OK);
    char *err3 = 0;
    CHECK(csqlite_exec(ro, "DELETE FROM t", &err3) == CSQLITE_READONLY);
    CHECK(err3 != 0 && strstr(err3, "readonly") != 0);
    free(err3);
    CHECK(csqlite_exec(ro, "SELECT 1", 0) == CSQLITE_OK);
    CHECK(csqlite_close(ro) == CSQLITE_OK);

    CHECK(csqlite_open_v2("/nonexistent-dir/xx.db", &ro, CSQLITE_OPEN_READWRITE | CSQLITE_OPEN_CREATE) == CSQLITE_ERROR);
    CHECK(strlen(csqlite_last_open_error()) > 0);

    printf("c_api_test: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
