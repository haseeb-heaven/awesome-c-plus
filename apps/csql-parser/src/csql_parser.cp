/*
 * csql-parser — CLI driver and built-in self tests.
 *
 * The lexer, parser, AST and emitters live in the headers next to this file
 * (csql.hp); this is a thin front end over the library.
 */
#include "csql.hp"

static const char *g_prog = "csql-parser";
static const char *g_file = "<stdin>";

static char *read_all(SqlArena *mem, FILE *fp, int *out_len) {
    int cap = 65536;
    int n = 0;
    char *rdbuf = (char *)mem->alloc((size_t)cap);
    while (1) {
        if (n == cap) {
            int nc = cap * 2;
            char *rdnb = (char *)mem->alloc((size_t)nc);
            memcpy(rdnb, rdbuf, (size_t)n);
            rdbuf = rdnb;
            cap = nc;
        }
        size_t got = fread(rdbuf + n, 1, (size_t)(cap - n), fp);
        if (got == 0) break;
        n += (int)got;
    }
    *out_len = n;
    return rdbuf;
}

static void print_syntax_error(void) {
    fprintf(stderr, "%s:%d:%d: SyntaxError: %s\n", g_file, g_err.line, g_err.col, g_err.msg);
}

static void usage(FILE *out) {
    fprintf(out,
        "csql-parser %s - SQL lexer, parser, AST and pretty-printer (C+)\n"
        "\n"
        "usage: csql-parser [options] [file.sql | -]\n"
        "  --json      emit the AST as JSON (default)\n"
        "  --sexp      emit the AST as an S-expression\n"
        "  --tokens    print the token stream (line:col KIND text)\n"
        "  --pretty    pretty-print the parsed statements in canonical SQL\n"
        "  --stats     print token/node counts, tree depth and byte size\n"
        "  --check     parse only: quiet on success, diagnostic on failure\n"
        "  --bench N   parse the input N times in-process and print timings\n"
        "  --selftest  run the built-in self tests\n"
        "  -e CODE     parse CODE instead of a file\n"
        "  -h --help   show this help\n"
        "  --version   print the version\n"
        "\n"
        "With no file (or '-'), SQL is read from stdin.\n"
        "Dialect: SQLite / DuckDB core, with PostgreSQL-style extras (::, ILIKE,\n"
        "WITHIN GROUP, FILTER, window frames, MATERIALIZED CTEs).\n"
        "Exit codes: 0 ok, 1 syntax error, 2 usage or I/O error.\n",
        CSQL_VERSION);
}

static void dump_tokens(SqlTokVec *tv) {
    for (int i = 0; i < tv->n; i++) {
        SqlToken *t = &tv->v[i];
        const char *k = t->type == SQ_WORD ? "WORD" : t->type == SQ_QIDENT ? "QIDENT" :
                        t->type == SQ_STRING ? "STRING" : t->type == SQ_NUMBER ? "NUMBER" :
                        t->type == SQ_PARAM ? "PARAM" : t->type == SQ_OP ? "OP" : "EOF";
        printf("%d:%d %s %.*s\n", t->line, t->col, k, t->raw.len, t->raw.p);
    }
}

/* ------------------------------------------------------------------ */
/* self tests                                                          */
/* ------------------------------------------------------------------ */

static int g_st_pass = 0;
static int g_st_fail = 0;

static void st_check(int ok, const char *name) {
    if (ok) g_st_pass++;
    else {
        g_st_fail++;
        fprintf(stderr, "selftest FAILED: %s\n", name);
    }
}

static int parse_ok(const char *src) {
    return csql_try_parse(src, (int)strlen(src), 1, 1) != nullptr;
}
static int parse_fails(const char *src) {
    SNode *n = csql_try_parse(src, (int)strlen(src), 1, 1);
    return n == nullptr && g_err.set == 1 && g_err.msg[0] != '\0';
}

static int pretty_is(const char *src, const char *want) {
    SNode *s = csql_try_parse(src, (int)strlen(src), 1, 1);
    if (!s) return 0;
    OutBuf b = OutBuf();
    b.init();
    emit_pretty(s, &b);
    return b.n == (int)strlen(want) && memcmp(b.p, want, (size_t)b.n) == 0;
}

static int json_has(const char *src, const char *needle) {
    SNode *s = csql_try_parse(src, (int)strlen(src), 1, 1);
    if (!s) return 0;
    OutBuf b = OutBuf();
    b.init();
    emit_json(s, &b);
    b.putc('\0');
    return strstr(b.p, needle) != nullptr;
}

static int selftest(void) {
    g_st_pass = 0;
    g_st_fail = 0;

    /* lexer */
    {
        SqlTokVec tv;
        const char *src = "SELECT a, 'it''s', 42, :p FROM t WHERE x >= 1";
        csql_lex(src, (int)strlen(src), 1, 1, &tv);
        st_check(tv.v[0].type == SQ_WORD && slice_lit_ieq(&tv.v[0].text, "SELECT"), "lexer keyword word");
        int n_string = 0, n_num = 0, n_param = 0, n_op = 0;
        for (int i = 0; i < tv.n; i++) {
            if (tv.v[i].type == SQ_STRING) n_string++;
            if (tv.v[i].type == SQ_NUMBER) n_num++;
            if (tv.v[i].type == SQ_PARAM) n_param++;
            if (tv.v[i].type == SQ_OP) n_op++;
        }
        st_check(n_string == 1 && n_num == 2 && n_param == 1 && n_op == 4, "lexer token kinds");
        int ok_str = 0;
        for (int i = 0; i < tv.n; i++) {
            if (tv.v[i].type == SQ_STRING && tv.v[i].text.len == 4 && memcmp(tv.v[i].text.p, "it's", 4) == 0) ok_str = 1;
        }
        st_check(ok_str, "lexer string escape");
    }
    {
        SqlTokVec tv;
        const char *src = "-- c\nSELECT \"my col\", [b], `c` /* x */ FROM t";
        csql_lex(src, (int)strlen(src), 1, 1, &tv);
        int q = 0;
        for (int i = 0; i < tv.n; i++) if (tv.v[i].type == SQ_QIDENT) q++;
        st_check(q == 3, "lexer quoted identifiers");
        st_check(tv.v[1].text.len == 6 && memcmp(tv.v[1].text.p, "my col", 6) == 0, "lexer quoted ident text");
    }
    st_check(json_has("SELECT $tag$body $tag$", "\"value\":\"body \""), "lexer dollar-quoted string");

    /* JSON shape */
    st_check(json_has("SELECT a FROM t", "\"type\":\"SelectCore\""), "json select core");
    st_check(json_has("SELECT 1 UNION ALL SELECT 2", "\"op\":\"UNION\""), "json setop");
    st_check(json_has("WITH c AS (SELECT 1) SELECT * FROM c", "\"type\":\"Cte\""), "json cte");
    st_check(json_has("SELECT count(*) OVER (PARTITION BY a ORDER BY b) FROM t", "\"type\":\"Window\""), "json window");
    st_check(json_has("SELECT a FROM t LEFT JOIN u ON t.id = u.id", "\"kind\":\"LEFT JOIN\""), "json join");
    st_check(json_has("INSERT INTO t (a) VALUES (1) RETURNING id", "\"type\":\"Insert\""), "json insert");
    st_check(json_has("CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT NOT NULL)", "\"type\":\"CreateTable\""), "json create table");

    /* pretty printer */
    st_check(pretty_is("SELECT 1", "SELECT 1;"), "pretty select 1");
    st_check(pretty_is("select a, b as c from t where x = 1 and y > 2 order by a desc limit 5 offset 2",
                       "SELECT a, b AS c\nFROM t\nWHERE x = 1 AND y > 2\nORDER BY a DESC\nLIMIT 5\nOFFSET 2;"), "pretty select clauses");
    st_check(pretty_is("select * from a left join b on a.id = b.id where b.x is null",
                       "SELECT *\nFROM a\nLEFT JOIN b ON a.id = b.id\nWHERE b.x IS NULL;"), "pretty join");
    st_check(pretty_is("select distinct d, count(*) as n from emp group by d having count(*) > 1",
                       "SELECT DISTINCT d, count(*) AS n\nFROM emp\nGROUP BY d\nHAVING count(*) > 1;"), "pretty group");
    st_check(pretty_is("with r as (select 1 as x) select * from r",
                       "WITH r AS (\n  SELECT 1 AS x\n)\nSELECT *\nFROM r;"), "pretty cte");
    st_check(pretty_is("insert into t (a, b) values (1, 2), (3, 4)",
                       "INSERT INTO t (a, b)\nVALUES (1, 2), (3, 4);"), "pretty insert");
    st_check(pretty_is("insert or replace into t values (1) returning id",
                       "INSERT OR REPLACE INTO t\nVALUES (1)\nRETURNING id;"), "pretty insert or replace");
    st_check(pretty_is("update t set a = 1, b = b + 1 where id = 3",
                       "UPDATE t\nSET a = 1,\n  b = b + 1\nWHERE id = 3;"), "pretty update");
    st_check(pretty_is("delete from t where a in (1, 2)",
                       "DELETE FROM t\nWHERE a IN (1, 2);"), "pretty delete");
    st_check(pretty_is("create table t (id integer primary key, name text not null default 'x', constraint uq unique (name))",
                       "CREATE TABLE t (\n  id INTEGER PRIMARY KEY,\n  name TEXT NOT NULL DEFAULT 'x',\n  CONSTRAINT uq UNIQUE (name)\n);"), "pretty create table");
    st_check(pretty_is("create unique index if not exists idx on t (a desc, lower(b)) where a is not null",
                       "CREATE UNIQUE INDEX IF NOT EXISTS idx ON t (a DESC, lower(b)) WHERE a IS NOT NULL;"), "pretty create index");
    st_check(pretty_is("drop table if exists a, b cascade", "DROP TABLE IF EXISTS a, b CASCADE;"), "pretty drop");
    st_check(pretty_is("select 1 + 2 * 3, (1 + 2) * 3, -a, not b and c",
                       "SELECT 1 + 2 * 3, (1 + 2) * 3, -a, NOT b AND c;"), "pretty precedence");
    st_check(pretty_is("select case when a > 1 then 'big' else 'small' end from t",
                       "SELECT CASE WHEN a > 1 THEN 'big' ELSE 'small' END\nFROM t;"), "pretty case");
    st_check(pretty_is("select cast(x as integer), y::text from t",
                       "SELECT CAST(x AS INTEGER), CAST(y AS TEXT)\nFROM t;"), "pretty cast");
    st_check(pretty_is("select * from t where a between 1 and 9 and b not like 'x%' escape '!'",
                       "SELECT *\nFROM t\nWHERE a BETWEEN 1 AND 9 AND b NOT LIKE 'x%' ESCAPE '!';"), "pretty between like");
    st_check(pretty_is("select row_number() over (partition by dept order by salary desc) as rn from emp",
                       "SELECT row_number() OVER (PARTITION BY dept ORDER BY salary DESC) AS rn\nFROM emp;"), "pretty window");
    st_check(pretty_is("select count(*) filter (where x > 0) from t",
                       "SELECT count(*) FILTER (WHERE x > 0)\nFROM t;"), "pretty filter");
    st_check(pretty_is("select percentile_cont(0.5) within group (order by x) from t",
                       "SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY x)\nFROM t;"), "pretty within group");
    st_check(pretty_is("select a from t where exists (select 1 from u where u.id = t.id)",
                       "SELECT a\nFROM t\nWHERE EXISTS (SELECT 1 FROM u WHERE u.id = t.id);"), "pretty exists subquery");
    st_check(pretty_is("select 'it''s' as \"my col\"", "SELECT 'it''s' AS \"my col\";"), "pretty strings + quoted alias");
    st_check(pretty_is("select 1 union all select 2 order by 1 limit 1",
                       "SELECT 1\nUNION ALL\nSELECT 2\nORDER BY 1\nLIMIT 1;"), "pretty setop + order");

    /* round trip: pretty is idempotent on a compound script */
    {
        const char *src =
            "WITH recent AS (SELECT id, total FROM orders WHERE created_at > '2026-01-01') "
            "SELECT c.name, sum(r.total) AS spent, rank() OVER (ORDER BY sum(r.total) DESC) AS rk "
            "FROM recent r JOIN customers c ON c.id = r.id "
            "WHERE c.active = TRUE GROUP BY c.name HAVING sum(r.total) > 100 ORDER BY spent DESC LIMIT 10;";
        SNode *s1 = csql_try_parse(src, (int)strlen(src), 1, 1);
        st_check(s1 != nullptr, "roundtrip parse");
        OutBuf p1 = OutBuf();
        p1.init();
        emit_pretty(s1, &p1);
        SNode *s2 = csql_try_parse(p1.p, p1.n, 1, 1);
        st_check(s2 != nullptr, "roundtrip reparse");
        if (s2) {
            OutBuf p2 = OutBuf();
            p2.init();
            emit_pretty(s2, &p2);
            st_check(p1.n == p2.n && memcmp(p1.p, p2.p, (size_t)p1.n) == 0, "pretty idempotent");
            OutBuf j1 = OutBuf();
        OutBuf j2 = OutBuf();
            j1.init();
            j2.init();
            emit_json(s1, &j1);
            emit_json(s2, &j2);
        }
    }

    /* negative syntax tests */
    st_check(parse_fails("SELECT FROM t"), "error missing select list");
    st_check(parse_fails("SELECT * FROM"), "error missing table");
    st_check(parse_fails("SELECT (1"), "error unclosed paren");
    st_check(parse_fails("SELECT 'abc"), "error unterminated string");
    st_check(parse_fails("SELECT \"abc"), "error unterminated identifier");
    st_check(parse_fails("SELECT * FROM t WHERE"), "error missing where expr");
    st_check(parse_fails("SELECT * FROM t JOIN u ON"), "error missing join condition");
    st_check(parse_fails("SELECT * FROM t JOIN u"), "error join without on");
    st_check(parse_fails("INSERT INTO"), "error insert without table");
    st_check(parse_fails("INSERT INTO t VALUES"), "error values without tuple");
    st_check(parse_fails("UPDATE t SET"), "error update without set");
    st_check(parse_fails("UPDATE t SET a"), "error set without equals");
    st_check(parse_fails("DELETE"), "error delete without from");
    st_check(parse_fails("CREATE TABLE t ("), "error unclosed create table");
    st_check(parse_fails("CREATE TABLE"), "error create table without name");
    st_check(parse_fails("DROP"), "error drop without object");
    st_check(parse_fails("SELECT 1 UNION"), "error dangling union");
    st_check(parse_fails("SELECT 1 +"), "error dangling operator");
    st_check(parse_fails("SELECT 1 FROM t; garbage"), "error trailing garbage");
    st_check(parse_fails("SELECT * FROM t GROUP"), "error group without by");
    st_check(parse_fails("SELECT CASE END"), "error case without when");
    st_check(parse_fails("WITH c AS SELECT 1 SELECT * FROM c"), "error cte without parens");
    st_check(parse_fails("SELECT /* unterminated"), "error unterminated comment");
    {
        SNode *n = csql_try_parse("SELECT a,\n  b FROM", 18, 1, 1);
        st_check(n == nullptr && g_err.line == 2 && g_err.col == 9, "error position line/col");
    }
    st_check(parse_ok("SELECT 1"), "parse ok resets error");

    printf("selftest: %d passed, %d failed, %d total\n", g_st_pass, g_st_fail, g_st_pass + g_st_fail);
    return g_st_fail == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    SqlArena *astp = (SqlArena *)malloc(sizeof(SqlArena));
    if (astp == nullptr) { fprintf(stderr, "%s: cannot allocate the arena\n", g_prog); return 2; }
    *astp = SqlArena(CSQL_AST_ARENA_BYTES);
    SqlArena src_mem = SqlArena(CSQL_SRC_ARENA_BYTES);
    if (!astp->is_ready() || !src_mem.is_ready()) { fprintf(stderr, "%s: cannot allocate the arena\n", g_prog); return 2; }
    g_ast = astp;

    const char *path = nullptr;
    const char *code = nullptr;
    int mode = 0; /* 0 json, 1 sexp, 2 tokens, 3 stats, 4 pretty, 5 check */
    int bench = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--json") == 0) mode = 0;
        else if (strcmp(a, "--sexp") == 0) mode = 1;
        else if (strcmp(a, "--tokens") == 0) mode = 2;
        else if (strcmp(a, "--stats") == 0) mode = 3;
        else if (strcmp(a, "--pretty") == 0) mode = 4;
        else if (strcmp(a, "--check") == 0) mode = 5;
        else if (strcmp(a, "--bench") == 0 && i + 1 < argc) bench = atoi(argv[++i]);
        else if (strcmp(a, "-e") == 0 && i + 1 < argc) code = argv[++i];
        else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) { usage(stdout); return 0; }
        else if (strcmp(a, "--version") == 0) { printf("csql-parser %s\n", CSQL_VERSION); return 0; }
        else if (strcmp(a, "--selftest") == 0) return selftest();
        else if (strcmp(a, "-") == 0) path = nullptr;
        else if (a[0] == '-') { fprintf(stderr, "%s: unknown option '%s'\n", g_prog, a); return 2; }
        else if (path != nullptr || code != nullptr) { fprintf(stderr, "%s: more than one input given\n", g_prog); return 2; }
        else path = a;
    }

    char *src = nullptr;
    int len = 0;
    if (code) {
        len = (int)strlen(code);
        src = (char *)src_mem.alloc((size_t)len + 1);
        memcpy(src, code, (size_t)len + 1);
        g_file = "<string>";
    } else if (path) {
        FILE *fp = fopen(path, "rb");
        if (!fp) { fprintf(stderr, "%s: cannot open '%s'\n", g_prog, path != nullptr ? path : "?"); return 2; }
        src = read_all(&src_mem, fp, &len);
        fclose(fp);
        g_file = path;
    } else {
        src = read_all(&src_mem, stdin, &len);
        g_file = "<stdin>";
    }

    if (mode == 2) {
        SqlTokVec tv;
        sql_error_clear();
        g_err_jmp_armed = 1;
        if (setjmp(g_err_jmp) != 0) {
            g_err_jmp_armed = 0;
            print_syntax_error();
            return 1;
        }
        csql_lex(src, len, 1, 1, &tv);
        g_err_jmp_armed = 0;
        dump_tokens(&tv);
        return 0;
    }

    if (bench > 0) {
        sql_error_clear();
        g_err_jmp_armed = 1;
        if (setjmp(g_err_jmp) != 0) {
            g_err_jmp_armed = 0;
            print_syntax_error();
            return 1;
        }
        struct timespec t0, t1;
        timespec_get(&t0, TIME_UTC);
        int nodes = 0, toks = 0, depth = 0;
        for (int k = 0; k < bench; k++) {
            arena_reset();
            SqlTokVec tv;
            csql_lex(src, len, 1, 1, &tv);
            SNode *script = parse_script_tokens(tv.v, tv.n);
            toks = tv.n;
            nodes = 0;
            depth = 0;
            qcount(script, &nodes, &depth, 0);
        }
        g_err_jmp_armed = 0;
        timespec_get(&t1, TIME_UTC);
        double total_ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        double per_ms = total_ms / bench;
        double mbps = per_ms > 0.0 ? ((double)len / 1048576.0) / (per_ms / 1000.0) : 0.0;
        printf("parses: %d\n", bench);
        printf("total_ms: %.3f\n", total_ms);
        printf("per_parse_ms: %.4f\n", per_ms);
        printf("throughput_mb_s: %.2f\n", mbps);
        printf("tokens: %d\n", toks);
        printf("nodes: %d\n", nodes);
        printf("depth: %d\n", depth);
        printf("bytes: %d\n", len);
        return 0;
    }

    SNode *script = csql_try_parse(src, len, 1, 1);
    if (!script) {
        print_syntax_error();
        return 1;
    }
    if (mode == 5) return 0;

    if (mode == 3) {
        SqlTokVec tv;
        csql_lex(src, len, 1, 1, &tv);
        int nodes = 0, depth = 0;
        qcount(script, &nodes, &depth, 0);
        printf("tokens: %d\n", tv.n - 1);
        printf("nodes: %d\n", nodes);
        printf("depth: %d\n", depth);
        printf("statements: %d\n", script->nv);
        printf("bytes: %d\n", len);
        return 0;
    }

    OutBuf b = OutBuf();
    b.init();
    if (mode == 0) emit_json(script, &b);
    else if (mode == 1) emit_sexp(script, &b);
    else emit_pretty(script, &b);
    if (b.n == 0 || b.p[b.n - 1] != '\n') b.putc('\n');
    if (fwrite(b.p, 1, (size_t)b.n, stdout) != (size_t)b.n) return 2;
    return 0;
}
