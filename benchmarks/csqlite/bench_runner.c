/* csqlite benchmark runner: drives the csqlite C API in-process and prints
 * one JSON line per measured test.  Built and driven by bench.py.
 *
 *   cc -I apps/csqlite/src benchmarks/csqlite/bench_runner.c \
 *      apps/csqlite/bin/csqlite.o "$CPLUS_SDK/lib/libcplus_runtime.a" \
 *      -o build/bench_runner
 *   bench_runner DBPATH ROWS
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "csqlite.h"

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void check(int rc, csqlite *db, const char *what) {
    if (rc != CSQLITE_OK) {
        fprintf(stderr, "bench: %s failed (rc=%d): %s\n", what, rc, csqlite_errmsg(db));
        exit(1);
    }
}

static void check_done(int rc, csqlite *db, const char *what) {
    if (rc != CSQLITE_DONE) {
        fprintf(stderr, "bench: %s failed (rc=%d): %s\n", what, rc, csqlite_errmsg(db));
        exit(1);
    }
}

static void report(const char *test, long rows, long ops, double ms) {
    printf("{\"test\":\"%s\",\"rows\":%ld,\"ops\":%ld,\"ms\":%.4f}\n", test, rows, ops, ms);
    fflush(stdout);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: bench_runner DBPATH ROWS\n");
        return 2;
    }
    const char *path = argv[1];
    long n = atol(argv[2]);
    if (n < 100) n = 100;

    remove(path);
    char journal[1024];
    snprintf(journal, sizeof(journal), "%s-journal", path);
    remove(journal);

    csqlite *db = 0;
    if (csqlite_open(path, &db) != CSQLITE_OK) {
        fprintf(stderr, "bench: open failed: %s\n", csqlite_last_open_error());
        return 1;
    }
    char *err = 0;
    int rc = csqlite_exec(db,
        "CREATE TABLE items (id INTEGER PRIMARY KEY, grp INTEGER, name TEXT, score REAL);"
        "CREATE INDEX idx_items_name ON items(name);"
        "CREATE INDEX idx_items_grp ON items(grp);",
        &err);
    if (rc != CSQLITE_OK) {
        fprintf(stderr, "bench: schema failed: %s\n", err ? err : csqlite_errmsg(db));
        return 1;
    }

    char namebuf[64];
    double t0, t1;

    /* 1. bulk insert: N rows in one transaction */
    csqlite_stmt *ins = 0;
    check(csqlite_prepare(db, "INSERT INTO items (grp, name, score) VALUES (?, ?, ?)", &ins), db, "prepare insert");
    t0 = now_ms();
    check(csqlite_exec(db, "BEGIN", 0), db, "begin");
    for (long i = 0; i < n; i++) {
        snprintf(namebuf, sizeof(namebuf), "user_%05ld", i);
        check(csqlite_bind_int64(ins, 1, (int64_t)(i % 20)), db, "bind grp");
        check(csqlite_bind_text(ins, 2, namebuf, -1), db, "bind name");
        check(csqlite_bind_double(ins, 3, (double)((i * 37) % 1000) / 10.0), db, "bind score");
        check_done(csqlite_step(ins), db, "insert row");
        check(csqlite_reset(ins), db, "reset insert");
    }
    check(csqlite_exec(db, "COMMIT", 0), db, "commit");
    t1 = now_ms();
    check(csqlite_finalize(ins), db, "finalize insert");
    report("bulk_insert", n, n, t1 - t0);

    /* 2. autocommit insert: each row its own transaction (fsync per row) */
    long auto_n = n / 25;
    if (auto_n < 20) auto_n = 20;
    if (auto_n > 200) auto_n = 200;
    csqlite_stmt *ains = 0;
    check(csqlite_prepare(db, "INSERT INTO items (grp, name, score) VALUES (?, ?, ?)", &ains), db, "prepare autocommit");
    t0 = now_ms();
    for (long i = 0; i < auto_n; i++) {
        snprintf(namebuf, sizeof(namebuf), "auto_%05ld", i);
        check(csqlite_bind_int64(ains, 1, (int64_t)(i % 20)), db, "bind grp");
        check(csqlite_bind_text(ains, 2, namebuf, -1), db, "bind name");
        check(csqlite_bind_double(ains, 3, 1.5), db, "bind score");
        check_done(csqlite_step(ains), db, "autocommit insert");
        check(csqlite_reset(ains), db, "reset autocommit");
    }
    t1 = now_ms();
    check(csqlite_finalize(ains), db, "finalize autocommit");
    report("autocommit_insert", n, auto_n, t1 - t0);

    /* 3. indexed point lookups by name */
    csqlite_stmt *sel = 0;
    check(csqlite_prepare(db, "SELECT score FROM items WHERE name = ?", &sel), db, "prepare name lookup");
    t0 = now_ms();
    double sum = 0;
    for (long i = 0; i < n; i++) {
        long k = (i * 7919) % n;
        snprintf(namebuf, sizeof(namebuf), "user_%05ld", k);
        check(csqlite_bind_text(sel, 1, namebuf, -1), db, "bind lookup");
        rc = csqlite_step(sel);
        if (rc != CSQLITE_ROW) {
            fprintf(stderr, "bench: lookup miss for %s\n", namebuf);
            return 1;
        }
        sum += csqlite_column_double(sel, 0);
        check(csqlite_reset(sel), db, "reset lookup");
    }
    t1 = now_ms();
    check(csqlite_finalize(sel), db, "finalize lookup");
    if (sum < 0) printf("");
    report("indexed_point_lookup", n, n, t1 - t0);

    /* 4. indexed range count over a low-cardinality column */
    csqlite_stmt *cnt = 0;
    check(csqlite_prepare(db, "SELECT count(*) FROM items WHERE grp = ?", &cnt), db, "prepare range count");
    t0 = now_ms();
    long total = 0;
    for (long i = 0; i < 200; i++) {
        check(csqlite_bind_int64(cnt, 1, (int64_t)(i % 20)), db, "bind grp");
        rc = csqlite_step(cnt);
        if (rc != CSQLITE_ROW) {
            fprintf(stderr, "bench: range count failed\n");
            return 1;
        }
        total += (long)csqlite_column_int64(cnt, 0);
        check(csqlite_reset(cnt), db, "reset count");
    }
    t1 = now_ms();
    check(csqlite_finalize(cnt), db, "finalize count");
    if (total < 0) printf("");
    report("indexed_range_count", n, 200, t1 - t0);

    /* 5. full table scan aggregate */
    t0 = now_ms();
    int scan_reps = 3;
    for (int i = 0; i < scan_reps; i++) {
        csqlite_stmt *agg = 0;
        check(csqlite_prepare(db, "SELECT count(*), sum(score) FROM items", &agg), db, "prepare scan");
        rc = csqlite_step(agg);
        if (rc != CSQLITE_ROW) {
            fprintf(stderr, "bench: scan failed\n");
            return 1;
        }
        total += (long)csqlite_column_int64(agg, 0);
        check(csqlite_finalize(agg), db, "finalize scan");
    }
    t1 = now_ms();
    if (total < 0) printf("");
    report("scan_aggregate", n, scan_reps, (t1 - t0) / scan_reps);

    /* 6. rowid point lookups */
    check(csqlite_prepare(db, "SELECT name, score FROM items WHERE id = ?", &sel), db, "prepare rowid lookup");
    t0 = now_ms();
    for (long i = 0; i < n; i++) {
        long k = ((i * 7919) % n) + 1;
        check(csqlite_bind_int64(sel, 1, (int64_t)k), db, "bind rowid");
        rc = csqlite_step(sel);
        if (rc != CSQLITE_ROW) {
            fprintf(stderr, "bench: rowid lookup miss for %ld\n", k);
            return 1;
        }
        sum += csqlite_column_double(sel, 1);
        check(csqlite_reset(sel), db, "reset rowid lookup");
    }
    t1 = now_ms();
    check(csqlite_finalize(sel), db, "finalize rowid lookup");
    if (sum < 0) printf("");
    report("rowid_point_lookup", n, n, t1 - t0);

    /* 7. indexed updates in one transaction */
    csqlite_stmt *upd = 0;
    check(csqlite_prepare(db, "UPDATE items SET score = score + 1 WHERE id = ?", &upd), db, "prepare update");
    t0 = now_ms();
    check(csqlite_exec(db, "BEGIN", 0), db, "begin update");
    for (long i = 0; i < n; i++) {
        check(csqlite_bind_int64(upd, 1, (int64_t)(i + 1)), db, "bind update rowid");
        check_done(csqlite_step(upd), db, "update row");
        check(csqlite_reset(upd), db, "reset update");
    }
    check(csqlite_exec(db, "COMMIT", 0), db, "commit update");
    t1 = now_ms();
    check(csqlite_finalize(upd), db, "finalize update");
    report("indexed_update", n, n, t1 - t0);

    csqlite_close(db);
    return 0;
}
