/*
 * cdbstudio — desktop database studio for SQLite and CSV files, written in
 * Modern C+ (safe mode). One binary:
 *
 *   cdbstudio --db app.sqlite            SDL3 desktop GUI
 *   cdbstudio --db app.sqlite -q "SQL"   scriptable query CLI (table/json/csv)
 *   cdbstudio --db app.sqlite --tables   list tables
 *   cdbstudio --db app.sqlite --schema   inspect schema
 *   cdbstudio --db app.sqlite --import-csv data.csv
 *   cdbstudio --db app.csv               open a CSV as a queryable table
 *   cdbstudio --render out.bmp ...       headless GUI frame render
 *   cdbstudio --selftest                 in-process unit checks
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include "cplus/cplus.h"
#include "cdbstudio.h"
#include "cdb_core.hp"
#include "cdb_gui.hp"

/* ---------- output helpers ---------- */

static void cell_display(const CdbResult *r, int idx, char *buf, size_t n, int maxlen) {
    if (r->nulls[idx] || r->cells[idx] == NULL) {
        snprintf(buf, n, "NULL");
        return;
    }
    const char *s = r->cells[idx];
    size_t o = 0;
    size_t len = strlen(s);
    int limit = maxlen > 0 ? maxlen : (int)len;
    for (size_t i = 0; i < len && (int)o < limit && o + 1 < n; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
        buf[o++] = (char)ch;
    }
    if ((int)len > limit && o + 3 < n && o >= 2) {
        buf[o - 2] = '.';
        buf[o - 1] = '.';
    }
    buf[o] = '\0';
}

static void print_result_table(const CdbResult *r, FILE *f) {
    int n = r->ncols;
    if (n <= 0) return;
    int widths[128];
    if (n > 128) n = 128;
    char cell[512];
    for (int i = 0; i < n; i++) {
        int w = (int)strlen(r->cols[i]);
        if (w > 48) w = 48;
        widths[i] = w < 4 ? 4 : w;
    }
    for (int row = 0; row < r->nrows; row++) {
        for (int i = 0; i < n; i++) {
            cell_display(r, row * r->ncols + i, cell, sizeof(cell), 48);
            int l = (int)strlen(cell);
            if (l > widths[i]) widths[i] = l;
        }
    }
    for (int i = 0; i < n; i++) {
        fputs("+-", f);
        for (int k = 0; k < widths[i]; k++) fputc('-', f);
        fputc('-', f);
    }
    fputs("+\n", f);
    for (int i = 0; i < n; i++) {
        fprintf(f, "| %-*s ", widths[i], r->cols[i]);
    }
    fputs("|\n", f);
    for (int i = 0; i < n; i++) {
        fputs("+-", f);
        for (int k = 0; k < widths[i]; k++) fputc('-', f);
        fputc('-', f);
    }
    fputs("+\n", f);
    for (int row = 0; row < r->nrows; row++) {
        for (int i = 0; i < n; i++) {
            cell_display(r, row * r->ncols + i, cell, sizeof(cell), 48);
            fprintf(f, "| %-*s ", widths[i], cell);
        }
        fputs("|\n", f);
    }
    for (int i = 0; i < n; i++) {
        fputs("+-", f);
        for (int k = 0; k < widths[i]; k++) fputc('-', f);
        fputc('-', f);
    }
    fputs("+\n", f);
}

static void print_result(const CdbResult *r, const char *format) {
    if (format != NULL && strcasecmp(format, "json") == 0) {
        CdbBuf b;
        cdb_buf_init(&b);
        cdb_json_build(r, &b);
        if (!cdb_fwrite_all(stdout, b.data != NULL ? b.data : "", b.len)) fputs("cdbstudio: write error\n", stderr);
        cdb_buf_free(&b);
    } else if (format != NULL && strcasecmp(format, "csv") == 0) {
        CdbBuf b;
        cdb_buf_init(&b);
        cdb_csv_build(r, &b);
        if (!cdb_fwrite_all(stdout, b.data != NULL ? b.data : "", b.len)) fputs("cdbstudio: write error\n", stderr);
        cdb_buf_free(&b);
    } else {
        print_result_table(r, stdout);
    }
}

static void result_as_table(CdbConn *c, const CdbTableList *tl, CdbResult *res) {
    memset(res, 0, sizeof(*res));
    const char *cols[4] = {"name", "kind", "rows", "columns"};
    for (int i = 0; i < 4; i++) cdb_result_add_col(res, cols[i]);
    for (int t = 0; t < tl->count; t++) {
        cdb_result_add_row(res);
        int base = (res->nrows - 1) * res->ncols;
        res->cells[base + 0] = cdb_dup(tl->items[t].name);
        res->cells[base + 1] = cdb_dup(tl->items[t].kind);
        char num[32];
        snprintf(num, sizeof(num), "%lld", tl->items[t].rows);
        res->cells[base + 2] = cdb_dup(num);
        snprintf(num, sizeof(num), "%d", tl->items[t].ncols);
        res->cells[base + 3] = cdb_dup(num);
    }
    for (int i = 0; i < res->nrows; i++) res->rowids[i] = i + 1;
    (void)c;
}

static void json_print_str(FILE *f, const char *s) {
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)s; p != NULL && *p != '\0'; p++) {
        switch (*p) {
            case '"': fputs("\\\"", f); break;
            case '\\': fputs("\\\\", f); break;
            case '\n': fputs("\\n", f); break;
            case '\r': fputs("\\r", f); break;
            case '\t': fputs("\\t", f); break;
            default:
                if (*p < 0x20) fprintf(f, "\\u%04x", (unsigned)*p);
                else fputc(*p, f);
        }
    }
    fputc('"', f);
}

/* ---------- selftest ---------- */

static int g_st_pass = 0;
static int g_st_total = 0;

static void st_check(const char *name, int cond) {
    g_st_total++;
    if (cond) {
        g_st_pass++;
        printf("  ok   %s\n", name);
    } else {
        printf("  FAIL %s\n", name);
    }
}

static int write_text_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) return 0;
    size_t n = strlen(text);
    int ok = fwrite(text, 1, n, f) == n;
    if (fclose(f) != 0) ok = 0;
    return ok;
}

static int cdb_selftest(void) {
    char err[384];
    printf("cdbstudio %s selftest\n", CDB_VERSION);

    /* 1. buffer growth */
    CdbBuf b;
    cdb_buf_init(&b);
    for (int i = 0; i < 1000; i++) cdb_buf_puts(&b, "abc");
    st_check("buffer grows to 3000 bytes", b.len == 3000 && strncmp(b.data, "abcabc", 6) == 0);
    cdb_buf_free(&b);

    /* 2. number literal detection */
    st_check("number literals (int/real/leading-zero/word)",
             cdb_is_int_literal("42") && cdb_is_int_literal("-7") && !cdb_is_int_literal("007") &&
                 cdb_is_number_literal("3.14") && cdb_is_number_literal("1e5") &&
                 !cdb_is_number_literal("12ab") && !cdb_is_number_literal(""));

    /* 3. CSV parse: quotes, commas, embedded newlines, CRLF, BOM, semicolon sniff */
    CdbConn c;
    memset(&c, 0, sizeof(c));
    sqlite3_open(":memory:", &c.db);
    c.kind = CDB_KIND_SQLITE;
    const char *csv = "\xEF\xBB\xBFid,name,note\r\n1,\"Doe, Jane\",\"said \"\"hi\"\"\"\r\n2,Bob,\"line1\nline2\"\r\n3,,\r\n";
    long long nrows = -1;
    int ok = cdb_import_csv_text(&c, csv, strlen(csv), "people", &nrows, err, sizeof(err));
    st_check("CSV parse handles quotes, commas, newlines, CRLF, BOM", ok && nrows == 3);
    CdbResult res;
    ok = cdb_query(&c, "SELECT id, name, note FROM people ORDER BY id", &res, err, sizeof(err));
    int csv_ok = ok && res.nrows == 3 && res.ncols == 3 &&
                 strcmp(res.cells[0 * 3 + 1], "Doe, Jane") == 0 &&
                 strcmp(res.cells[0 * 3 + 2], "said \"hi\"") == 0 &&
                 strcmp(res.cells[1 * 3 + 2], "line1\nline2") == 0 && res.cells[2 * 3 + 1] != NULL &&
                 res.cells[2 * 3 + 1][0] == '\0' && res.cells[2 * 3 + 2][0] == '\0';
    st_check("CSV values land in SQLite cells (quoted, multiline, empty text)", csv_ok);
    cdb_result_free(&res);

    /* 4. type inference */
    CdbColumnList cols;
    ok = cdb_table_columns(&c, "people", &cols, err, sizeof(err));
    st_check("CSV type inference: id INTEGER, name TEXT",
             ok && cols.count == 3 && strcmp(cols.items[0].type, "INTEGER") == 0 &&
                 strcmp(cols.items[1].type, "TEXT") == 0);
    cdb_columns_free(&cols);

    /* 5. semicolon-delimited file sniffing + REAL inference */
    const char *csv2 = "item;price\napple;1.50\nbanana;0.75\n";
    ok = cdb_import_csv_text(&c, csv2, strlen(csv2), "prices", &nrows, err, sizeof(err));
    ok = ok && cdb_table_columns(&c, "prices", &cols, err, sizeof(err)) && cols.count == 2 &&
         strcmp(cols.items[1].type, "REAL") == 0;
    cdb_columns_free(&cols);
    st_check("semicolon-delimited CSV sniffed, REAL inferred", ok);

    /* 6. schema listing + DDL */
    CdbTableList tl;
    ok = cdb_tables(&c, &tl, err, sizeof(err));
    int found_people = 0;
    for (int i = 0; i < tl.count; i++) {
        if (strcmp(tl.items[i].name, "people") == 0 && tl.items[i].rows == 3 && tl.items[i].ncols == 3)
            found_people = 1;
    }
    char *ddl = cdb_table_ddl(&c, "people");
    st_check("catalogue lists tables with row/column counts and DDL",
             ok && tl.count == 2 && found_people && ddl != NULL && strstr(ddl, "CREATE TABLE") != NULL);
    free(ddl);
    cdb_tables_free(&tl);

    /* 7. row edit / insert / delete */
    ok = cdb_update_cell(&c, "people", 2, "name", "Robert", 0, err, sizeof(err));
    long long new_rowid = -1;
    ok = ok && cdb_insert_row(&c, "people", &new_rowid, err, sizeof(err));
    ok = ok && new_rowid == 4;
    ok = ok && cdb_query(&c, "SELECT name FROM people WHERE id = 2", &res, err, sizeof(err)) &&
         strcmp(res.cells[0], "Robert") == 0;
    cdb_result_free(&res);
    ok = ok && cdb_delete_row(&c, "people", new_rowid, err, sizeof(err));
    ok = ok && cdb_query(&c, "SELECT COUNT(*) FROM people", &res, err, sizeof(err)) &&
         strcmp(res.cells[0], "3") == 0;
    cdb_result_free(&res);
    st_check("update cell, insert row, delete row", ok);

    /* 8. exports (CSV + JSON) */
    char tmpcsv[256];
    char tmpjson[256];
    snprintf(tmpcsv, sizeof(tmpcsv), "/tmp/cdbstudio-selftest-%ld.csv", (long)getpid());
    snprintf(tmpjson, sizeof(tmpjson), "/tmp/cdbstudio-selftest-%ld.json", (long)getpid());
    ok = cdb_query(&c, "SELECT id, name, note FROM people ORDER BY id LIMIT 2", &res, err, sizeof(err));
    int ex_csv = cdb_result_to_csv(&res, tmpcsv, err, sizeof(err));
    int ex_json = cdb_result_to_json(&res, tmpjson, err, sizeof(err));
    CPLUS_NULLABLE char *csv_out = NULL;
    CPLUS_NULLABLE char *json_out = NULL;
    size_t clen = 0, jlen = 0;
    cdb_read_file(tmpcsv, &csv_out, &clen, err, sizeof(err));
    cdb_read_file(tmpjson, &json_out, &jlen, err, sizeof(err));
    st_check("export CSV quotes commas/quotes",
             ex_csv && csv_out != NULL && strstr(csv_out, "\"Doe, Jane\"") != NULL &&
                 strstr(csv_out, "\"said \"\"hi\"\"\"") != NULL);
    st_check("export JSON: numeric id, escaped strings, NULL",
             ex_json && json_out != NULL && strstr(json_out, "\"id\": 1") != NULL &&
                 strstr(json_out, "\"note\": \"said \\\"hi\\\"\"") != NULL &&
                 strstr(json_out, "\"id\": 3") == NULL);
    free(csv_out);
    free(json_out);
    cdb_result_free(&res);

    /* 9. CSV writeback round trip */
    write_text_file(tmpcsv, "id,name\n1,Ada\n2,Lin\n");
    CdbConn csvc;
    ok = cdb_open(&csvc, tmpcsv, err, sizeof(err));
    ok = ok && csvc.kind == CDB_KIND_CSV && strcmp(csvc.table, "cdbstudio_selftest") != 0;
    ok = ok && cdb_update_cell(&csvc, csvc.table, 1, "name", "Ada L.", 0, err, sizeof(err));
    ok = ok && csvc.dirty == 1;
    ok = ok && cdb_save_csv(&csvc, err, sizeof(err)) && csvc.dirty == 0;
    cdb_close(&csvc);
    CPLUS_NULLABLE char *after = NULL;
    size_t alen = 0;
    cdb_read_file(tmpcsv, &after, &alen, err, sizeof(err));
    st_check("CSV connection: edit + save writes the file back",
             ok && after != NULL && strstr(after, "1,Ada L.\n") != NULL && strstr(after, "2,Lin") != NULL);
    free(after);
    remove(tmpcsv);
    remove(tmpjson);

    /* 10. bad SQL reports an error, leaves no result */
    ok = cdb_query(&c, "SELECT * FROM no_such_table", &res, err, sizeof(err));
    st_check("invalid SQL fails with an error message",
             !ok && strstr(err, "no such table") != NULL && res.nrows == 0);

    /* 11. malformed CSV is rejected */
    err[0] = '\0';
    ok = cdb_import_csv_text(&c, "a,b\n1,\"unterminated\n", 21, "broken", &nrows, err, sizeof(err));
    int yes_unterminated = !ok && strstr(err, "unterminated") != NULL;
    err[0] = '\0';
    ok = cdb_import_csv_text(&c, "a,b\n1,2,3\n", 10, "ragged", &nrows, err, sizeof(err));
    int yes_ragged = !ok && strstr(err, "fields") != NULL;
    err[0] = '\0';
    ok = cdb_import_csv_text(&c, "a,b\n1,2\n", 8, "people", &nrows, err, sizeof(err));
    int yes_dup = !ok && strstr(err, "already exists") != NULL;
    st_check("negative CSV cases: unterminated quote, ragged row, duplicate table",
             yes_unterminated && yes_ragged && yes_dup);

    /* 12. history round trip */
    char hist[256];
    snprintf(hist, sizeof(hist), "/tmp/cdbstudio-selftest-%ld.hist", (long)getpid());
    remove(hist);
    ok = cdb_history_append(hist, "SELECT 1;\nSELECT\t2;\\x", 1, 1.25, 2);
    ok = ok && cdb_history_append(hist, "BAD SQL", 0, 0.0, 0);
    CdbHistList hl;
    ok = ok && cdb_history_load(hist, &hl) && hl.count == 2;
    ok = ok && strcmp(hl.items[0].sql, "SELECT 1;\nSELECT\t2;\\x") == 0 && hl.items[0].ok == 1 &&
         hl.items[1].ok == 0;
    cdb_history_free(&hl);
    ok = ok && cdb_history_clear(hist);
    ok = ok && cdb_history_load(hist, &hl) && hl.count == 0;
    cdb_history_free(&hl);
    remove(hist);
    st_check("query history append/load/clear with escapes", ok);

    /* 13. missing + invalid database errors */
    err[0] = '\0';
    ok = cdb_open(&csvc, "/tmp/cdbstudio-definitely-missing.db", err, sizeof(err));
    int missing_ok = !ok && strstr(err, "no such database file") != NULL;
    char tmpdb[256];
    snprintf(tmpdb, sizeof(tmpdb), "/tmp/cdbstudio-selftest-%ld.db", (long)getpid());
    write_text_file(tmpdb, "this is not a sqlite database at all\n");
    err[0] = '\0';
    ok = cdb_open(&csvc, tmpdb, err, sizeof(err));
    int garbage_ok = !ok && strstr(err, "not a SQLite database") != NULL;
    remove(tmpdb);
    st_check("negative opens: missing file, non-SQLite file", missing_ok && garbage_ok);

    /* 14. multi-statement script + read-only result DDL */
    ok = cdb_query(&c, "CREATE TABLE t2(a INTEGER); INSERT INTO t2 VALUES (5); INSERT INTO t2 VALUES (6);",
                   &res, err, sizeof(err));
    ok = ok && cdb_query(&c, "SELECT SUM(a) FROM t2", &res, err, sizeof(err)) && strcmp(res.cells[0], "11") == 0;
    cdb_result_free(&res);
    st_check("multi-statement script runs and executes DDL/DML", ok);

    cdb_close(&c);
    printf("SELFTEST %s %d/%d\n", g_st_pass == g_st_total ? "PASS" : "FAIL", g_st_pass, g_st_total);
    return g_st_pass == g_st_total ? 0 : 1;
}

/* ---------- CLI ---------- */

static void print_help(void) {
    printf("usage: cdbstudio [options] [database]\n");
    printf("\n");
    printf("Open a SQLite file (.db/.sqlite/.sqlite3) or a CSV/TSV file (.csv/.tsv/.tab).\n");
    printf("With no action, a database argument opens the SDL3 desktop GUI.\n");
    printf("\n");
    printf("  -d, --db <path>            database or CSV file to open\n");
    printf("      --create               create the SQLite file if it does not exist yet\n");
    printf("  -q, --query <sql>          run SQL and print the result (multiple statements allowed)\n");
    printf("  -f, --format <fmt>         output format: table (default) | json | csv\n");
    printf("  -o, --out <file>           write the query result to a file instead of stdout\n");
    printf("      --tables               list tables and views with row and column counts\n");
    printf("      --schema [table]       show columns + DDL for one table or all tables\n");
    printf("      --export <csv|json>    export a --query result or a --table to a file (--out)\n");
    printf("      --table <name>         table to export or inspect\n");
    printf("      --import-csv <file>    import a CSV file into the database (--table optional)\n");
    printf("      --save-csv             write a CSV connection's in-memory changes back to the file\n");
    printf("      --history              print query history (newest first, --limit N)\n");
    printf("      --clear-history        delete the query history file\n");
    printf("      --history-file <path>  use an alternate history file (also $CDBSTUDIO_HISTORY)\n");
    printf("      --no-history           do not record this query in history\n");
    printf("      --gui                  open the desktop GUI (default with a database)\n");
    printf("      --render <out.bmp>     render one GUI frame off-screen to a BMP image\n");
    printf("      --tab <data|sql|schema|history>  GUI tab to show / render\n");
    printf("      --scale <percent>      GUI render scale for --render (default 150)\n");
    printf("      --frames <n>           GUI: quit automatically after n frames\n");
    printf("      --selftest             run built-in engine checks\n");
    printf("      --version              print version\n");
    printf("  -h, --help                 show this help\n");
    printf("\n");
    printf("Exit codes: 0 ok, 1 database/SQL error, 2 usage error.\n");
}

static int parse_tab(const char *s) {
    if (s == NULL) return -1;
    if (strcasecmp(s, "data") == 0) return 0;
    if (strcasecmp(s, "sql") == 0) return 1;
    if (strcasecmp(s, "schema") == 0) return 2;
    if (strcasecmp(s, "history") == 0) return 3;
    return -2;
}

int main(int argc, char **argv) {
    CPLUS_NULLABLE const char *db_path = NULL;
    CPLUS_NULLABLE const char *query = NULL;
    CPLUS_NULLABLE const char *format = NULL;
    CPLUS_NULLABLE const char *out_file = NULL;
    CPLUS_NULLABLE const char *export_fmt = NULL;
    CPLUS_NULLABLE const char *table = NULL;
    CPLUS_NULLABLE const char *import_csv = NULL;
    CPLUS_NULLABLE const char *render_bmp = NULL;
    CPLUS_NULLABLE const char *history_file = NULL;
    CPLUS_NULLABLE const char *tab_arg = NULL;
    int do_tables = 0, do_schema = 0, do_selftest = 0, do_history = 0, do_clear_history = 0;
    int do_gui = 0, no_history = 0, frames = 0, scale = 150, limit = 20, allow_create = 0, save_csv = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            print_help();
            return 0;
        } else if (strcmp(a, "--version") == 0) {
            printf("cdbstudio %s (C+ desktop database studio — SQLite + CSV)\n", CDB_VERSION);
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            do_selftest = 1;
        } else if ((strcmp(a, "--db") == 0 || strcmp(a, "-d") == 0) && i + 1 < argc) {
            db_path = argv[++i];
        } else if ((strcmp(a, "--query") == 0 || strcmp(a, "-q") == 0) && i + 1 < argc) {
            query = argv[++i];
        } else if ((strcmp(a, "--format") == 0 || strcmp(a, "-f") == 0) && i + 1 < argc) {
            format = argv[++i];
        } else if ((strcmp(a, "--out") == 0 || strcmp(a, "-o") == 0) && i + 1 < argc) {
            out_file = argv[++i];
        } else if (strcmp(a, "--export") == 0 && i + 1 < argc) {
            export_fmt = argv[++i];
        } else if (strcmp(a, "--table") == 0 && i + 1 < argc) {
            table = argv[++i];
        } else if (strcmp(a, "--import-csv") == 0 && i + 1 < argc) {
            import_csv = argv[++i];
        } else if (strcmp(a, "--tables") == 0) {
            do_tables = 1;
        } else if (strcmp(a, "--schema") == 0) {
            do_schema = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') table = argv[++i];
        } else if (strcmp(a, "--history") == 0) {
            do_history = 1;
        } else if (strcmp(a, "--clear-history") == 0) {
            do_clear_history = 1;
        } else if (strcmp(a, "--history-file") == 0 && i + 1 < argc) {
            history_file = argv[++i];
        } else if (strcmp(a, "--create") == 0) {
            allow_create = 1;
        } else if (strcmp(a, "--save-csv") == 0) {
            save_csv = 1;
        } else if (strcmp(a, "--no-history") == 0) {
            no_history = 1;
        } else if (strcmp(a, "--gui") == 0) {
            do_gui = 1;
        } else if (strcmp(a, "--render") == 0 && i + 1 < argc) {
            render_bmp = argv[++i];
        } else if (strcmp(a, "--tab") == 0 && i + 1 < argc) {
            tab_arg = argv[++i];
        } else if (strcmp(a, "--scale") == 0 && i + 1 < argc) {
            scale = atoi(argv[++i]);
        } else if (strcmp(a, "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (strcmp(a, "--limit") == 0 && i + 1 < argc) {
            limit = atoi(argv[++i]);
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "cdbstudio: unknown option %s (try --help)\n", a);
            return 2;
        } else if (db_path == NULL) {
            db_path = a;
        } else {
            fprintf(stderr, "cdbstudio: unexpected argument %s (try --help)\n", a);
            return 2;
        }
    }

    if (do_selftest) return cdb_selftest();

    int tab = parse_tab(tab_arg);
    if (tab == -2) {
        fprintf(stderr, "cdbstudio: unknown --tab %s (use data|sql|schema|history)\n", tab_arg != NULL ? tab_arg : "");
        return 2;
    }
    if (format != NULL && strcasecmp(format, "table") != 0 && strcasecmp(format, "json") != 0 &&
        strcasecmp(format, "csv") != 0) {
        fprintf(stderr, "cdbstudio: unknown --format %s (use table|json|csv)\n", format);
        return 2;
    }
    if (export_fmt != NULL && strcasecmp(export_fmt, "csv") != 0 && strcasecmp(export_fmt, "json") != 0) {
        fprintf(stderr, "cdbstudio: unknown --export %s (use csv|json)\n", export_fmt);
        return 2;
    }

    char hist_path[CDB_PATH_MAX];
    cdb_history_path(hist_path, sizeof(hist_path), history_file);

    if (do_clear_history) {
        if (!cdb_history_clear(hist_path)) {
            fprintf(stderr, "cdbstudio: cannot clear %s\n", hist_path);
            return 1;
        }
        if (!do_history) {
            printf("history cleared: %s\n", hist_path);
            return 0;
        }
    }
    if (do_history) {
        CdbHistList hl;
        cdb_history_load(hist_path, &hl);
        int n = hl.count;
        int start = 0;
        if (limit > 0 && n > limit) start = n - limit;
        if (format != NULL && strcasecmp(format, "json") == 0) {
            fputs("[", stdout);
            int first = 1;
            for (int i = n - 1; i >= start; i--) {
                CdbHistEntry *e = &hl.items[i];
                if (!first) fputs(",", stdout);
                first = 0;
                fputs("\n  {\"ts\": ", stdout);
                json_print_str(stdout, e->ts);
                fprintf(stdout, ", \"ok\": %s, \"ms\": %.3f, \"rows\": %d, \"sql\": ", e->ok ? "true" : "false",
                        e->ms, e->rows);
                json_print_str(stdout, e->sql);
                fputs("}", stdout);
            }
            fputs("\n]\n", stdout);
        } else {
            for (int i = n - 1; i >= start; i--) {
                CdbHistEntry *e = &hl.items[i];
                char sql[200];
                size_t o = 0;
                for (const char *p = e->sql; *p != '\0' && o + 1 < sizeof(sql); p++)
                    sql[o++] = (*p == '\n' || *p == '\r' || *p == '\t') ? ' ' : *p;
                sql[o] = '\0';
                printf("%s  %-4s %8.2f ms  %6d rows  %s\n", e->ts, e->ok ? "ok" : "err", e->ms, e->rows, sql);
            }
        }
        cdb_history_free(&hl);
        return 0;
    }

    if (render_bmp != NULL) {
        int rc = cdb_render_frame(db_path, query, tab, render_bmp, scale);
        if (!rc) {
            fprintf(stderr, "cdbstudio: render failed\n");
            return 1;
        }
        printf("rendered %s\n", render_bmp);
        return 0;
    }

    int scripted = do_tables || do_schema || query != NULL || import_csv != NULL || export_fmt != NULL || save_csv;
    if (!scripted && db_path == NULL && !do_gui) {
        print_help();
        return 0;
    }
    if (!scripted) {
        return cdb_run_gui(db_path, NULL, tab, frames);
    }

    if (db_path == NULL) {
        fprintf(stderr, "cdbstudio: --db <path> is required\n");
        return 2;
    }
    CdbConn conn;
    char err[512];
    err[0] = '\0';
    if (!cdb_open_ex(&conn, db_path, allow_create, err, sizeof(err))) {
        fprintf(stderr, "cdbstudio: %s\n", err);
        return 1;
    }
    int rc = 0;

    if (import_csv != NULL) {
        long long rows = 0;
        if (!cdb_import_csv(&conn, import_csv, table, &rows, err, sizeof(err))) {
            fprintf(stderr, "cdbstudio: import failed: %s\n", err);
            rc = 1;
        } else {
            char tname[256];
            cdb_table_name_from_path(import_csv, tname, sizeof(tname));
            printf("imported %lld row(s) from %s into %s (%s)\n", rows, import_csv, tname, conn.path);
        }
    }

    if (rc == 0 && do_tables) {
        CdbTableList tl;
        if (!cdb_tables(&conn, &tl, err, sizeof(err))) {
            fprintf(stderr, "cdbstudio: %s\n", err);
            rc = 1;
        } else {
            CdbResult tr;
            result_as_table(&conn, &tl, &tr);
            print_result(&tr, format);
            if (format == NULL || strcasecmp(format, "table") == 0)
                printf("%d table(s)/view(s) in %s\n", tl.count, conn.path);
            cdb_result_free(&tr);
            cdb_tables_free(&tl);
        }
    }

    if (rc == 0 && do_schema) {
        CdbTableList tl;
        if (!cdb_tables(&conn, &tl, err, sizeof(err))) {
            fprintf(stderr, "cdbstudio: %s\n", err);
            rc = 1;
        } else {
            int json = format != NULL && strcasecmp(format, "json") == 0;
            int shown = 0;
            if (json) fputs("[\n", stdout);
            for (int i = 0; i < tl.count && rc == 0; i++) {
                if (table != NULL && strcmp(tl.items[i].name, table) != 0) continue;
                CdbColumnList cl;
                if (!cdb_table_columns(&conn, tl.items[i].name, &cl, err, sizeof(err))) {
                    fprintf(stderr, "cdbstudio: %s\n", err);
                    rc = 1;
                    break;
                }
                char *ddl = cdb_table_ddl(&conn, tl.items[i].name);
                if (json) {
                    if (shown > 0) fputs(",\n", stdout);
                    fputs("  {\"table\": ", stdout);
                    json_print_str(stdout, tl.items[i].name);
                    fputs(", \"kind\": ", stdout);
                    json_print_str(stdout, tl.items[i].kind);
                    fputs(", \"ddl\": ", stdout);
                    json_print_str(stdout, ddl != NULL ? ddl : "");
                    fputs(", \"columns\": [", stdout);
                    for (int k = 0; k < cl.count; k++) {
                        if (k > 0) fputs(", ", stdout);
                        fputs("{\"name\": ", stdout);
                        json_print_str(stdout, cl.items[k].name);
                        fputs(", \"type\": ", stdout);
                        json_print_str(stdout, cl.items[k].type);
                        fprintf(stdout, ", \"notnull\": %s, \"pk\": %s, \"default\": ",
                                cl.items[k].notnull ? "true" : "false", cl.items[k].pk ? "true" : "false");
                        if (cl.items[k].dflt != NULL) json_print_str(stdout, cl.items[k].dflt);
                        else fputs("null", stdout);
                        fputs("}", stdout);
                    }
                    fputs("]}", stdout);
                } else if (format != NULL && strcasecmp(format, "csv") == 0) {
                    if (shown == 0) printf("table,cid,name,type,notnull,pk,default\n");
                    for (int k = 0; k < cl.count; k++) {
                        printf("%s,%d,%s,%s,%d,%d,%s\n", tl.items[i].name, k, cl.items[k].name,
                               cl.items[k].type, cl.items[k].notnull, cl.items[k].pk,
                               cl.items[k].dflt != NULL ? cl.items[k].dflt : "");
                    }
                } else {
                    printf("-- %s (%s)\n%s;\n", tl.items[i].name, tl.items[i].kind, ddl != NULL ? ddl : "(no DDL)");
                    printf("%-4s %-24s %-10s %-8s %-3s %s\n", "cid", "name", "type", "notnull", "pk", "default");
                    for (int k = 0; k < cl.count; k++) {
                        printf("%-4d %-24s %-10s %-8s %-3s %s\n", k, cl.items[k].name,
                               cl.items[k].type[0] != '\0' ? cl.items[k].type : "(none)",
                               cl.items[k].notnull ? "yes" : "no", cl.items[k].pk ? "yes" : "no",
                               cl.items[k].dflt != NULL ? cl.items[k].dflt : "");
                    }
                    printf("\n");
                }
                shown++;
                free(ddl);
                cdb_columns_free(&cl);
            }
            if (json) fputs("\n]\n", stdout);
            if (rc == 0 && shown == 0 && table != NULL) {
                fprintf(stderr, "cdbstudio: no such table or view: %s\n", table);
                rc = 1;
            }
            cdb_tables_free(&tl);
        }
    }

    if (rc == 0 && export_fmt != NULL) {
        if (out_file == NULL) {
            fprintf(stderr, "cdbstudio: --export requires --out <file>\n");
            rc = 2;
        } else {
            CdbResult res;
            int ok;
            if (query != NULL) {
                ok = cdb_query(&conn, query, &res, err, sizeof(err));
            } else if (table != NULL) {
                CdbBuf q;
                cdb_buf_init(&q);
                cdb_buf_puts(&q, "SELECT * FROM ");
                cdb_quote_ident(&q, table);
                char *sql = cdb_buf_take(&q);
                ok = cdb_query(&conn, sql, &res, err, sizeof(err));
                free(sql);
            } else {
                fprintf(stderr, "cdbstudio: --export needs --query <sql> or --table <name>\n");
                rc = 2;
                ok = 0;
            }
            if (ok) {
                int saved = strcasecmp(export_fmt, "json") == 0
                                ? cdb_result_to_json(&res, out_file, err, sizeof(err))
                                : cdb_result_to_csv(&res, out_file, err, sizeof(err));
                if (!saved) {
                    fprintf(stderr, "cdbstudio: export failed: %s\n", err);
                    rc = 1;
                } else {
                    printf("exported %d row(s) to %s (%s)\n", res.nrows, out_file,
                           strcasecmp(export_fmt, "json") == 0 ? "json" : "csv");
                }
                cdb_result_free(&res);
            } else if (rc == 0) {
                fprintf(stderr, "cdbstudio: %s\n", err);
                rc = 1;
            }
        }
    }

    if (rc == 0 && query != NULL && export_fmt == NULL) {
        CdbResult res;
        int ok = cdb_query(&conn, query, &res, err, sizeof(err));
        if (!ok) {
            fprintf(stderr, "cdbstudio: SQL error: %s\n", err);
            if (!no_history) cdb_history_append(hist_path, query, 0, 0.0, 0);
            rc = 1;
        } else {
            if (out_file != NULL) {
                FILE *f = fopen(out_file, "wb");
                if (f == NULL) {
                    fprintf(stderr, "cdbstudio: cannot write %s\n", out_file);
                    cdb_result_free(&res);
                    cdb_close(&conn);
                    return 1;
                }
                if (format != NULL && strcasecmp(format, "json") == 0) {
                    CdbBuf b;
                    cdb_buf_init(&b);
                    cdb_json_build(&res, &b);
                    if (!cdb_fwrite_all(f, b.data != NULL ? b.data : "", b.len)) fputs("cdbstudio: write error\n", stderr);
                    cdb_buf_free(&b);
                } else if (format != NULL && strcasecmp(format, "csv") == 0) {
                    CdbBuf b;
                    cdb_buf_init(&b);
                    cdb_csv_build(&res, &b);
                    if (!cdb_fwrite_all(f, b.data != NULL ? b.data : "", b.len)) fputs("cdbstudio: write error\n", stderr);
                    cdb_buf_free(&b);
                } else {
                    /* table format: simple TSV-free aligned text */
                    for (int i = 0; i < res.ncols; i++) fprintf(f, "%s%s", i > 0 ? "\t" : "", res.cols[i]);
                    fputc('\n', f);
                    for (int row = 0; row < res.nrows; row++) {
                        for (int i = 0; i < res.ncols; i++) {
                            char cell[512];
                            cell_display(&res, row * res.ncols + i, cell, sizeof(cell), 0);
                            fprintf(f, "%s%s", i > 0 ? "\t" : "", cell);
                        }
                        fputc('\n', f);
                    }
                }
                fclose(f);
                if (format == NULL || strcasecmp(format, "table") == 0)
                    fprintf(stderr, "%d row(s) written to %s\n", res.nrows, out_file);
            } else {
                print_result(&res, format);
                if (format == NULL || strcasecmp(format, "table") == 0) {
                    if (res.ncols > 0)
                        printf("%d row(s)%s in %.2f ms\n", res.nrows, res.truncated ? " (truncated)" : "",
                               res.elapsed_ms);
                    else
                        printf("OK — %d row(s) changed in %.2f ms\n", res.rows_changed, res.elapsed_ms);
                }
            }
            if (!no_history) cdb_history_append(hist_path, query, 1, res.elapsed_ms, res.nrows);
            cdb_result_free(&res);
        }
    }

    if (rc == 0 && save_csv) {
        if (conn.kind != CDB_KIND_CSV) {
            fprintf(stderr, "cdbstudio: --save-csv only applies to CSV connections\n");
            rc = 2;
        } else if (!cdb_save_csv(&conn, err, sizeof(err))) {
            fprintf(stderr, "cdbstudio: save failed: %s\n", err);
            rc = 1;
        } else {
            printf("saved %s\n", conn.path);
        }
    }
    if (rc == 0 && !do_tables && !do_schema && query == NULL && import_csv == NULL && export_fmt == NULL && !save_csv) {
        print_help();
        rc = 0;
    }
    cdb_close(&conn);
    return rc;
}
