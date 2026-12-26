/* cduck — columnar analytical SQL engine in Modern C+.
 *
 * Reads CSV and Parquet (subset) into typed column vectors, executes SELECT
 * queries with vectorized operators (filter, hash join, hash aggregation,
 * window functions, distinct, sort, limit) and prints aligned tables, JSON,
 * NDJSON or CSV.  See apps/cduck/README.md for the supported SQL surface and
 * the honest compatibility matrix.
 */
#include "cduck_engine.hp"
#include <unistd.h>

#define CDUCK_MARKER "-- cduck "

static const char *HELP_TEXT =
    "cduck " CDUCK_VERSION " - columnar analytical SQL engine for CSV and Parquet (subset)\n"
    "\n"
    "Usage:\n"
    "  cduck [options] [SQL]\n"
    "  cduck [options] --file query.sql\n"
    "  cduck --repl\n"
    "\n"
    "Options:\n"
    "  -f, --file FILE        read SQL from FILE ('-' for stdin); statements end with ';'\n"
    "  -t, --table NAME=PATH  register a CSV or Parquet file as table NAME\n"
    "  -F, --format FMT       output format: table (default), json, ndjson, csv\n"
    "      --no-header        omit the header row in table and csv output\n"
    "      --explain          print the query plan instead of executing it\n"
    "      --explain-analyze  execute the query and print per-operator rows and time\n"
    "  -r, --repl             interactive REPL (SQL is read until ';')\n"
    "      --selftest         run the built-in engine self-tests\n"
    "  -h, --help             show this help\n"
    "  -V, --version          show the version\n"
    "\n"
    "Query language:\n"
    "  SELECT [DISTINCT] exprs [FROM source [JOIN source ON ... | USING (...)] ...]\n"
    "         [WHERE expr] [GROUP BY exprs] [HAVING expr] [ORDER BY expr [ASC|DESC] [NULLS FIRST|LAST]]\n"
    "         [LIMIT n] [OFFSET n]\n"
    "  source: 'file.csv' | 'file.parquet' | read_csv('file') | read_parquet('file') | NAME\n"
    "  aggregates: count sum avg min max (COUNT supports DISTINCT)\n"
    "  window functions: OVER (PARTITION BY ... ORDER BY ... [ROWS|RANGE frame])\n"
    "    row_number rank dense_rank ntile lag lead first_value last_value sum avg count min max\n"
    "  scalar functions: abs round floor ceil sqrt power mod length upper lower substr trim\n"
    "    ltrim rtrim replace concat coalesce nullif ifnull greatest least typeof\n"
    "  statements: SELECT ... and EXPLAIN [ANALYZE] SELECT ...\n"
    "\n"
    "When SQL is omitted and stdin is not a terminal, the query is read from stdin.\n"
    "Exit codes: 0 success, 1 SQL/runtime error, 2 usage error.\n";

static void write_stdout(Sb *sb) {
    if (sb->p != nullptr && sb->n > 0) fwrite(sb->p, 1, (size_t)sb->n, stdout);
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* SQL statement splitting                                             */
/* ------------------------------------------------------------------ */

typedef struct SqlList {
    char **items;
    int n;
    int cap;
} SqlList;

static void sqllist_push(SqlList *l, char *s, int len) {
    while (len > 0 && isspace((unsigned char)s[0])) {
        s++;
        len--;
    }
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    if (len == 0) return;
    if (l->n == l->cap) {
        int ncap = l->cap ? l->cap * 2 : 4;
        char **ni = (char **)malloc(sizeof(char *) * (size_t)ncap);
        if (ni == nullptr) return;
        if (l->n > 0) memcpy(ni, l->items, sizeof(char *) * (size_t)l->n);
        free(l->items);
        l->items = ni;
        l->cap = ncap;
    }
    char *copy = (char *)malloc((size_t)len + 1);
    if (copy == nullptr) return;
    memcpy(copy, s, (size_t)len);
    copy[len] = 0;
    l->items[l->n++] = copy;
}

/* Splits a SQL script on top-level semicolons. */
static SqlList split_sql(const char *sql) {
    SqlList l;
    memset(&l, 0, sizeof(l));
    int n = (int)strlen(sql);
    int start = 0;
    int in_single = 0, in_double = 0, in_line = 0, in_block = 0;
    for (int i = 0; i < n; i++) {
        char c = sql[i];
        if (in_line) {
            if (c == '\n') in_line = 0;
            continue;
        }
        if (in_block) {
            if (c == '*' && i + 1 < n && sql[i + 1] == '/') {
                in_block = 0;
                i++;
            }
            continue;
        }
        if (in_single) {
            if (c == '\'') {
                if (i + 1 < n && sql[i + 1] == '\'') i++;
                else in_single = 0;
            }
            continue;
        }
        if (in_double) {
            if (c == '"') {
                if (i + 1 < n && sql[i + 1] == '"') i++;
                else in_double = 0;
            }
            continue;
        }
        if (c == '-' && i + 1 < n && sql[i + 1] == '-') {
            in_line = 1;
            i++;
            continue;
        }
        if (c == '/' && i + 1 < n && sql[i + 1] == '*') {
            in_block = 1;
            i++;
            continue;
        }
        if (c == '\'') {
            in_single = 1;
            continue;
        }
        if (c == '"') {
            in_double = 1;
            continue;
        }
        if (c == ';') {
            sqllist_push(&l, sql + start, i - start);
            start = i + 1;
        }
    }
    sqllist_push(&l, sql + start, n - start);
    return l;
}

static void sqllist_free(SqlList *l) {
    for (int i = 0; i < l->n; i++) free(l->items[i]);
    free(l->items);
    l->items = nullptr;
    l->n = 0;
    l->cap = 0;
}

/* ------------------------------------------------------------------ */
/* running statements                                                  */
/* ------------------------------------------------------------------ */

static int run_one_statement(EngineConfig *cfg, const char *sql, OutFormat fmt, int show_header) {
    QueryResult *res = run_sql(sql, cfg);
    if (res == nullptr) {
        fprintf(stderr, "cduck: error: %s\n", g_err[0] ? g_err : "query failed");
        return 1;
    }
    Sb out;
    sb_init(&out);
    if (res->explain) {
        print_plan_text(res->plan, res->explain == 2, &out);
    } else if (fmt == FMT_JSON) {
        print_json_result(res->table, &out);
    } else if (fmt == FMT_NDJSON) {
        print_ndjson_result(res->table, &out);
    } else if (fmt == FMT_CSV) {
        print_csv_result(res->table, show_header, &out);
    } else {
        print_table_result(res->table, show_header, &out);
    }
    write_stdout(&out);
    return 0;
}

static char *read_stream_all(FILE *fp, int *out_len) {
    int cap = 65536;
    int n = 0;
    char *buf = (char *)malloc((size_t)cap);
    if (buf == nullptr) return nullptr;
    for (;;) {
        if (n + 4096 + 1 > cap) {
            int ncap = cap * 2;
            char *nb = (char *)realloc(buf, (size_t)ncap);
            if (nb == nullptr) {
                free(buf);
                return nullptr;
            }
            buf = nb;
            cap = ncap;
        }
        size_t got = fread(buf + n, 1, 4096, fp);
        n += (int)got;
        if (got == 0) break;
    }
    buf[n] = 0;
    if (out_len != nullptr) *out_len = n;
    return buf;
}

static int run_script(EngineConfig *cfg, const char *sql, OutFormat fmt, int show_header) {
    SqlList l = split_sql(sql);
    int rc = 0;
    for (int i = 0; i < l.n; i++) {
        if (run_one_statement(cfg, l.items[i], fmt, show_header) != 0) {
            rc = 1;
            break;
        }
    }
    sqllist_free(&l);
    return rc;
}

/* ------------------------------------------------------------------ */
/* self test                                                           */
/* ------------------------------------------------------------------ */

static int g_st_pass = 0;
static int g_st_fail = 0;

static void st_expect_csv(EngineConfig *cfg, const char *name, const char *sql, const char *expected) {
    QueryResult *res = run_sql(sql, cfg);
    if (res == nullptr) {
        fprintf(stderr, "selftest FAIL %s: error: %s\n", name, g_err);
        g_st_fail++;
        return;
    }
    if (res->explain) {
        fprintf(stderr, "selftest FAIL %s: unexpected explain result\n", name);
        g_st_fail++;
        return;
    }
    Sb out;
    sb_init(&out);
    print_csv_result(res->table, 1, &out);
    const char *got = out.p ? out.p : "";
    if (strcmp(got, expected) != 0) {
        fprintf(stderr, "selftest FAIL %s:\n  expected: %s\n  got:      %s\n", name, expected, got);
        g_st_fail++;
        return;
    }
    g_st_pass++;
}

static void st_expect_error(EngineConfig *cfg, const char *name, const char *sql) {
    QueryResult *res = run_sql(sql, cfg);
    if (res != nullptr) {
        fprintf(stderr, "selftest FAIL %s: expected an error\n", name);
        g_st_fail++;
        return;
    }
    clear_err();
    g_st_pass++;
}

static int add_fixture_file(const char *dir, const char *name, const char *content, char *path_out, int cap) {
    snprintf(path_out, (size_t)cap, "%s/%s", dir, name);
    FILE *fp = fopen(path_out, "wb");
    if (fp == nullptr) return 0;
    size_t wrote = fwrite(content, 1, strlen(content), fp);
    fclose(fp);
    if (wrote != strlen(content)) return 0;
    return 1;
}

static int run_selftest(void) {
    g_st_pass = 0;
    g_st_fail = 0;
    char dir[] = "/tmp/cduck-selftest-XXXXXX";
    if (mkdtemp(dir) == nullptr) {
        fprintf(stderr, "selftest: cannot create temp directory\n");
        return 1;
    }
    char p_emp[512], p_dep[512];
    const char *emp_csv =
        "id,name,dept,salary,active\n"
        "1,Alice,eng,120000,true\n"
        "2,Bob,eng,100000,true\n"
        "3,Carol,sales,90000,false\n"
        "4,Dan,sales,95000,true\n"
        "5,Eve,eng,,false\n"
        "6,Frank,ops,70000.5,true\n";
    const char *dep_csv =
        "dept,location,budget\n"
        "eng,Berlin,1000000\n"
        "sales,Paris,500000\n"
        "hr,London,200000\n";
    if (!add_fixture_file(dir, "emp.csv", emp_csv, p_emp, sizeof(p_emp)) ||
        !add_fixture_file(dir, "dep.csv", dep_csv, p_dep, sizeof(p_dep))) {
        fprintf(stderr, "selftest: cannot write fixtures\n");
        return 1;
    }
    EngineConfig cfg;
    config_init(&cfg);
    config_add(&cfg, "emp", p_emp, 1);
    config_add(&cfg, "dep", p_dep, 1);

    st_expect_csv(&cfg, "projection+arithmetic", "SELECT id, name, salary * 2 AS doubled FROM emp WHERE id <= 2 ORDER BY id",
                  "id,name,doubled\n1,Alice,240000\n2,Bob,200000\n");
    st_expect_csv(&cfg, "type inference", "SELECT name, typeof(salary) AS t, active FROM emp WHERE id = 6",
                  "name,t,active\nFrank,double,true\n");
    st_expect_csv(&cfg, "nulls and coalesce", "SELECT COALESCE(salary, -1) AS s FROM emp WHERE id = 5", "s\n-1\n");
    st_expect_csv(&cfg, "aggregates", "SELECT dept, COUNT(*) AS n, SUM(salary) AS total, AVG(salary) AS avg, MIN(id) AS lo, MAX(id) AS hi FROM emp GROUP BY dept ORDER BY dept",
                  "dept,n,total,avg,lo,hi\neng,3,220000,110000,1,5\nops,1,70000.5,70000.5,6,6\nsales,2,185000,92500,3,4\n");
    st_expect_csv(&cfg, "having", "SELECT dept, COUNT(*) AS n FROM emp GROUP BY dept HAVING COUNT(*) > 1 ORDER BY n DESC, dept",
                  "dept,n\neng,3\nsales,2\n");
    st_expect_csv(&cfg, "count distinct+null", "SELECT COUNT(active) AS ca, COUNT(DISTINCT dept) AS cd, COUNT(salary) AS cs FROM emp",
                  "ca,cd,cs\n6,3,5\n");
    st_expect_csv(&cfg, "empty aggregate", "SELECT COUNT(*) AS n, SUM(id) AS s FROM emp WHERE id > 100", "n,s\n0,\n");
    st_expect_csv(&cfg, "inner join", "SELECT e.name, d.location FROM emp e JOIN dep d ON e.dept = d.dept WHERE e.id IN (1,3) ORDER BY e.id",
                  "name,location\nAlice,Berlin\nCarol,Paris\n");
    st_expect_csv(&cfg, "left join", "SELECT e.name, d.budget FROM emp e LEFT JOIN dep d ON e.dept = d.dept WHERE e.dept = 'ops' ORDER BY e.id",
                  "name,budget\nFrank,\n");
    st_expect_csv(&cfg, "left join using", "SELECT emp.name AS n, location FROM emp LEFT JOIN dep USING (dept) WHERE id = 6",
                  "n,location\nFrank,\n");
    st_expect_csv(&cfg, "where null semantics", "SELECT COUNT(*) AS n FROM emp WHERE active OR NOT active", "n\n6\n");
    st_expect_csv(&cfg, "like", "SELECT name FROM emp WHERE name LIKE 'A%' OR name LIKE '%an' ORDER BY name", "name\nAlice\nDan\n");
    st_expect_csv(&cfg, "case", "SELECT name, CASE WHEN salary >= 100000 THEN 'high' WHEN salary IS NULL THEN 'unknown' ELSE 'other' END AS band FROM emp WHERE id IN (1,3,5) ORDER BY id",
                  "name,band\nAlice,high\nCarol,other\nEve,unknown\n");
    st_expect_csv(&cfg, "substr/upper", "SELECT UPPER(SUBSTR(name, 1, 3)) AS u FROM emp WHERE id = 1", "u\nALI\n");
    st_expect_csv(&cfg, "distinct", "SELECT DISTINCT dept FROM emp ORDER BY dept", "dept\neng\nops\nsales\n");
    st_expect_csv(&cfg, "limit offset", "SELECT id FROM emp ORDER BY id LIMIT 2 OFFSET 1", "id\n2\n3\n");
    st_expect_csv(&cfg, "order desc", "SELECT name FROM emp WHERE id <= 3 ORDER BY salary DESC NULLS LAST", "name\nAlice\nBob\nCarol\n");
    st_expect_csv(&cfg, "window row_number", "SELECT dept, name, ROW_NUMBER() OVER (PARTITION BY dept ORDER BY salary DESC NULLS LAST) AS rn FROM emp WHERE dept = 'eng'",
                  "dept,name,rn\neng,Alice,1\neng,Bob,2\neng,Eve,3\n");
    st_expect_csv(&cfg, "window running sum", "SELECT id, SUM(salary) OVER (PARTITION BY dept ORDER BY id) AS running FROM emp WHERE dept = 'sales' ORDER BY id",
                  "id,running\n3,90000\n4,185000\n");
    st_expect_csv(&cfg, "window rank", "SELECT salary, RANK() OVER (ORDER BY salary DESC) AS r FROM emp WHERE dept = 'sales' ORDER BY salary DESC",
                  "salary,r\n95000,1\n90000,2\n");
    st_expect_csv(&cfg, "cast", "SELECT CAST('42' AS INT) + 1 AS a, CAST(3.7 AS INT) AS b, CAST(5 AS STRING) AS c",
                  "a,b,c\n43,3,5\n");
    st_expect_csv(&cfg, "between+not", "SELECT COUNT(*) AS n FROM emp WHERE id NOT BETWEEN 2 AND 5", "n\n2\n");
    st_expect_error(&cfg, "negative syntax", "SELECT FROM WHERE");
    st_expect_error(&cfg, "negative unknown column", "SELECT nope FROM emp");
    st_expect_error(&cfg, "negative unknown table", "SELECT * FROM missing");
    st_expect_error(&cfg, "negative grouping", "SELECT name, COUNT(*) FROM emp");
    st_expect_error(&cfg, "negative unknown function", "SELECT bogus(1)");

    remove(p_emp);
    remove(p_dep);
    rmdir(dir);

    printf("selftest: %d passed, %d failed\n", g_st_pass, g_st_fail);
    return g_st_fail == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* REPL                                                                */
/* ------------------------------------------------------------------ */

static int run_repl(EngineConfig *cfg, OutFormat fmt, int show_header) {
    printf("cduck %s - analytical SQL engine (CSV + Parquet subset)\n", CDUCK_VERSION);
    printf("Type SQL ending with ';' to run it, or \\q to quit.\n");
    Sb buf;
    sb_init_q(&buf);
    char line[8192];
    for (;;) {
        fputs(buf.n > 0 ? "   ...> " : "cduck> ", stdout);
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) == nullptr) {
            printf("\n");
            break;
        }
        int ll = (int)strlen(line);
        while (ll > 0 && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) line[--ll] = 0;
        if (buf.n == 0) {
            if (strcmp(line, "\\q") == 0 || strcmp(line, "quit") == 0 || strcmp(line, "exit") == 0 || strcmp(line, ".quit") == 0) break;
            if (strcmp(line, "\\help") == 0 || strcmp(line, ".help") == 0) {
                fputs(HELP_TEXT, stdout);
                continue;
            }
        }
        if (ll == 0 && buf.n == 0) continue;
        sb_puts(&buf, line);
        sb_putc(&buf, '\n');
        int has_semi = strchr(buf.p, ';') != nullptr;
        if (!has_semi) continue;
        run_script(cfg, buf.p, fmt, show_header);
        buf.n = 0;
        if (buf.p != nullptr) buf.p[0] = 0;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

static int parse_format(const char *s, OutFormat *out) {
    if (name_eq_ci(s, "table")) *out = FMT_TABLE;
    else if (name_eq_ci(s, "json")) *out = FMT_JSON;
    else if (name_eq_ci(s, "ndjson") || name_eq_ci(s, "jsonl")) *out = FMT_NDJSON;
    else if (name_eq_ci(s, "csv")) *out = FMT_CSV;
    else return 0;
    return 1;
}

int main(int argc, char **argv) {
    EngineConfig cfg;
    config_init(&cfg);
    OutFormat fmt = FMT_TABLE;
    int show_header = 1;
    int explain_mode = 0;
    int repl = 0;
    int selftest = 0;
    int use_file = 0;
    const char *sql_arg = nullptr;
    const char *file_arg = nullptr;
    const char *table_specs[64];
    int nspecs = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            fputs(HELP_TEXT, stdout);
            return 0;
        }
        if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("cduck %s\n", CDUCK_VERSION);
            return 0;
        }
        if (strcmp(a, "--selftest") == 0) {
            selftest = 1;
        } else if (strcmp(a, "-r") == 0 || strcmp(a, "--repl") == 0) {
            repl = 1;
        } else if (strcmp(a, "--no-header") == 0) {
            show_header = 0;
        } else if (strcmp(a, "--explain") == 0) {
            explain_mode = 1;
        } else if (strcmp(a, "--explain-analyze") == 0) {
            explain_mode = 2;
        } else if (strcmp(a, "-f") == 0 || strcmp(a, "--file") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cduck: error: %s requires an argument\n", a);
                return 2;
            }
            file_arg = argv[++i];
            use_file = 1;
        } else if (strncmp(a, "--file=", 7) == 0) {
            file_arg = a + 7;
            use_file = 1;
        } else if (strcmp(a, "-t") == 0 || strcmp(a, "--table") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cduck: error: %s requires NAME=PATH\n", a);
                return 2;
            }
            if (nspecs < 64) table_specs[nspecs++] = argv[++i];
            else {
                fprintf(stderr, "cduck: error: too many --table options\n");
                return 2;
            }
        } else if (strncmp(a, "--table=", 8) == 0) {
            if (nspecs < 64) table_specs[nspecs++] = a + 8;
            else {
                fprintf(stderr, "cduck: error: too many --table options\n");
                return 2;
            }
        } else if (strcmp(a, "-F") == 0 || strcmp(a, "--format") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cduck: error: %s requires a format\n", a);
                return 2;
            }
            if (!parse_format(argv[++i], &fmt)) {
                fprintf(stderr, "cduck: error: unknown format '%s' (use table, json, ndjson or csv)\n", argv[i]);
                return 2;
            }
        } else if (strncmp(a, "--format=", 9) == 0) {
            if (!parse_format(a + 9, &fmt)) {
                fprintf(stderr, "cduck: error: unknown format '%s' (use table, json, ndjson or csv)\n", a + 9);
                return 2;
            }
        } else if (strcmp(a, "--") == 0) {
            if (i + 1 < argc) {
                sql_arg = argv[++i];
                i++;
                if (i < argc) {
                    fprintf(stderr, "cduck: error: unexpected argument '%s'\n", argv[i]);
                    return 2;
                }
            }
            break;
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "cduck: error: unknown option '%s' (try --help)\n", a);
            return 2;
        } else {
            if (sql_arg != nullptr) {
                fprintf(stderr, "cduck: error: unexpected argument '%s'\n", a);
                return 2;
            }
            sql_arg = a;
        }
    }

    for (int i = 0; i < nspecs; i++) {
        const char *spec = table_specs[i];
        const char *eq = strchr(spec, '=');
        if (eq == nullptr || eq == spec || eq[1] == 0) {
            fprintf(stderr, "cduck: error: --table expects NAME=PATH, got '%s'\n", spec);
            return 2;
        }
        char *nm = (char *)malloc((size_t)(eq - spec) + 1);
        if (nm == nullptr) return 1;
        memcpy(nm, spec, (size_t)(eq - spec));
        nm[eq - spec] = 0;
        int tf = 0;
        if (ends_with_ci(eq + 1, ".parquet") || ends_with_ci(eq + 1, ".pq")) tf = 2;
        else if (ends_with_ci(eq + 1, ".csv")) tf = 1;
        config_add(&cfg, nm, eq + 1, tf);
        free(nm);
    }

    if (selftest) return run_selftest();

    if (repl) return run_repl(&cfg, fmt, show_header);

    char *sql_buf = nullptr;
    int sql_len = 0;
    if (use_file) {
        if (file_arg == nullptr) {
            fprintf(stderr, "cduck: error: missing SQL file argument\n");
            return 2;
        }
        if (strcmp(file_arg, "-") == 0) {
            sql_buf = read_stream_all(stdin, &sql_len);
        } else {
            FILE *fp = fopen(file_arg, "rb");
            if (fp == nullptr) {
                fprintf(stderr, "cduck: error: cannot open SQL file '%s': %s\n", file_arg, strerror(errno));
                return 1;
            }
            sql_buf = read_stream_all(fp, &sql_len);
            fclose(fp);
        }
        if (sql_buf == nullptr) {
            fprintf(stderr, "cduck: error: out of memory reading SQL file\n");
            return 1;
        }
    } else if (sql_arg != nullptr) {
        sql_len = (int)strlen(sql_arg);
        sql_buf = (char *)malloc((size_t)sql_len + 1);
        if (sql_buf == nullptr) return 1;
        memcpy(sql_buf, sql_arg, (size_t)sql_len + 1);
    } else {
        sql_buf = read_stream_all(stdin, &sql_len);
        if (sql_buf == nullptr) {
            fprintf(stderr, "cduck: error: out of memory reading stdin\n");
            return 1;
        }
    }

    if (explain_mode != 0 && sql_buf != nullptr && sql_len > 0) {
        /* prefix every statement with EXPLAIN unless it already starts with EXPLAIN */
        SqlList in = split_sql(sql_buf);
        Sb wrapped;
        sb_init_q(&wrapped);
        for (int i = 0; i < in.n; i++) {
            const char *s = in.items[i];
            while (*s && isspace((unsigned char)*s)) s++;
            if (kw_eq(s, 7, "EXPLAIN")) {
                sb_puts(&wrapped, in.items[i]);
            } else {
                sb_puts(&wrapped, explain_mode == 2 ? "EXPLAIN ANALYZE " : "EXPLAIN ");
                sb_puts(&wrapped, in.items[i]);
            }
            sb_puts(&wrapped, ";\n");
        }
        sqllist_free(&in);
        free(sql_buf);
        sql_buf = (char *)malloc((size_t)wrapped.n + 1);
        if (sql_buf == nullptr) return 1;
        memcpy(sql_buf, wrapped.p ? wrapped.p : "", (size_t)wrapped.n + 1);
    }

    int rc = run_script(&cfg, sql_buf ? sql_buf : "", fmt, show_header);
    free(sql_buf);
    return rc;
}
