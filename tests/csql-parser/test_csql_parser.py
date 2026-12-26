#!/usr/bin/env python3
"""End-to-end tests for csql-parser: a SQL lexer, parser, AST and
pretty-printer in Modern C+.

Run with pytest (`python3 -m pytest tests/csql-parser -q`) or unittest
(`python3 -m unittest discover -s tests/csql-parser`). The suite builds
apps/csql-parser/bin/csql-parser on first use. It uses only local files and
Python's built-in sqlite3 module as the conformance oracle.
"""
import glob
import json
import os
import shutil
import sqlite3
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "csql-parser")
BIN = os.path.join(APP, "bin", "csql-parser")
EMBED = os.path.join(APP, "bin", "embed")
FIXTURES = os.path.join(HERE, "fixtures")
GOLDEN = os.path.join(HERE, "golden")


def _cplus():
    env = os.environ.get("CPLUS")
    if env:
        return env
    sdk = os.path.join(os.path.expanduser("~"), ".capy", "work", "cplus-sdk", "bin", "c+")
    if os.path.isfile(sdk) and os.access(sdk, os.X_OK):
        return sdk
    return shutil.which("c+")


def ensure_built():
    if not os.path.isfile(BIN):
        subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True, cwd=APP)


def run(args, stdin=None, cwd=None):
    return subprocess.run([BIN] + list(args), input=stdin, capture_output=True, text=True, cwd=cwd)


def norm_ast(x):
    """Drop source positions so canonical output compares with the original AST."""
    if isinstance(x, dict):
        return {k: norm_ast(v) for k, v in x.items() if k not in ("line", "col")}
    if isinstance(x, list):
        return [norm_ast(v) for v in x]
    return x


def fixture_names():
    return sorted(os.path.basename(f)[:-4] for f in glob.glob(os.path.join(FIXTURES, "*.sql"))
                  if os.path.basename(f) != "sqlite_setup.sql")


def split_statements(text):
    """Split a SQL script on top-level semicolons (no strings/comments edge
    cases in the corpus; this mirrors how the corpus fixture is written)."""
    out = []
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("--"):
            continue
        out.append(line[:-1].rstrip() if line.endswith(";") else line)
    return out


class SqlTestCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def json_of(self, src=None, path=None):
        if path:
            p = run(["--json", path])
        else:
            p = run(["--json", "-e", src])
        self.assertEqual(p.returncode, 0, p.stderr)
        return json.loads(p.stdout)

    def first_stmt(self, src):
        return self.json_of(src)["statements"][0]


class TestCli(SqlTestCase):
    def test_help(self):
        p = run(["--help"])
        self.assertEqual(p.returncode, 0)
        for flag in ("--json", "--sexp", "--tokens", "--pretty", "--stats", "--check",
                     "--bench", "--selftest", "-e", "--version"):
            self.assertIn(flag, p.stdout)

    def test_version(self):
        p = run(["--version"])
        self.assertEqual(p.returncode, 0)
        self.assertRegex(p.stdout.strip(), r"^csql-parser \d+\.\d+\.\d+$")

    def test_unknown_option(self):
        p = run(["--bogus"])
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown option", p.stderr)

    def test_missing_file(self):
        p = run(["/nonexistent/definitely-missing.sql"])
        self.assertEqual(p.returncode, 2)
        self.assertIn("cannot open", p.stderr)

    def test_check_quiet_on_success(self):
        p = run(["--check", "-e", "SELECT 1"])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, "")
        self.assertEqual(p.stderr, "")

    def test_check_reports_error(self):
        p = run(["--check", "-e", "SELECT * FROM"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("<string>:1:14: SyntaxError: unexpected end of input (expected a table name)", p.stderr)

    def test_stdin_is_default_input(self):
        p = run(["--json"], stdin="SELECT 1;\n")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(json.loads(p.stdout)["type"], "Script")

    def test_dash_means_stdin(self):
        p = run(["--pretty", "-"], stdin="select   a ,b from t")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, "SELECT a, b\nFROM t;\n")

    def test_file_error_position(self):
        with tempfile.TemporaryDirectory() as td:
            path = os.path.join(td, "broken.sql")
            with open(path, "w") as f:
                f.write("SELECT 1;\nSELECT * FROM t WHERE;\n")
            p = run(["--check", path])
            self.assertEqual(p.returncode, 1)
            self.assertIn(path + ":2:22: SyntaxError: unexpected `;' (expected an expression)", p.stderr)

    def test_multiple_statements_roundtrip(self):
        p = run(["--pretty", "-e", "select 1; select 2;"])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, "SELECT 1;\nSELECT 2;\n")


class TestLexer(SqlTestCase):
    def tokens(self, src):
        p = run(["--tokens", "-e", src])
        self.assertEqual(p.returncode, 0, p.stderr)
        rows = []
        for line in p.stdout.split("\n"):
            if not line.strip():
                continue
            parts = line.split(" ", 2)
            while len(parts) < 3:
                parts.append("")
            rows.append(parts)
        return rows

    def test_word_operator_tokens(self):
        toks = self.tokens("SELECT a, 42 FROM t WHERE x >= 1")
        kinds = [t[1] for t in toks]
        self.assertEqual(kinds[0], "WORD")
        self.assertIn("NUMBER", kinds)
        self.assertIn("OP", kinds)
        self.assertEqual(toks[0][0], "1:1")
        self.assertEqual(toks[-1][1], "EOF")

    def test_string_escapes(self):
        toks = self.tokens("SELECT 'it''s', 'a b'")
        strs = [t for t in toks if t[1] == "STRING"]
        self.assertEqual(len(strs), 2)

    def test_quoted_identifiers(self):
        toks = self.tokens('SELECT "my col", `back`, [bracket] FROM t')
        q = [t for t in toks if t[1] == "QIDENT"]
        self.assertEqual(len(q), 3)

    def test_dollar_quoted_string(self):
        toks = self.tokens("SELECT $tag$body 'x' $tag$")
        self.assertEqual(toks[1][1], "STRING")

    def test_bind_parameters(self):
        toks = self.tokens("SELECT ?, ?2, :name, @other, $4")
        params = [t for t in toks if t[1] == "PARAM"]
        self.assertEqual(len(params), 5)

    def test_numbers(self):
        toks = self.tokens("SELECT 42, 0x1F, 1.5e-3, .5, 1_000")
        nums = [t for t in toks if t[1] == "NUMBER"]
        self.assertEqual(len(nums), 5)

    def test_comments_skipped(self):
        toks = self.tokens("-- line comment\nSELECT 1 /* block */ + 2")
        texts = [t[2] for t in toks]
        self.assertFalse(any("comment" in x or "block" in x for x in texts))
        self.assertEqual(sum(1 for t in toks if t[1] == "OP"), 1)

    def test_multiline_string_position(self):
        toks = self.tokens("SELECT 'a\nb',\n  x")
        x = [t for t in toks if t[2] == "x"]
        self.assertEqual(x[0][0].split(":")[0], "3")


class TestAst(SqlTestCase):
    def test_select_core(self):
        core = self.first_stmt("SELECT DISTINCT a, b AS c FROM t WHERE x = 1")["body"]
        self.assertEqual(core["type"], "SelectCore")
        self.assertEqual(core["distinct"], "DISTINCT")
        self.assertEqual(len(core["results"]), 2)
        self.assertEqual(core["results"][1]["alias"]["name"], "c")
        self.assertEqual(core["where"]["op"], "=")

    def test_claudes_present(self):
        st = self.first_stmt("SELECT a FROM t WHERE a > 0 GROUP BY a HAVING count(*) > 1 ORDER BY a DESC LIMIT 5 OFFSET 2")
        self.assertEqual(st["type"], "Select")
        core = st["body"]
        self.assertEqual(core["group_by"]["type"], "List")
        self.assertIsNotNone(core["having"])
        self.assertEqual(st["order_by"]["items"][0]["direction"], "desc")
        self.assertEqual(st["limit"]["value"], "5")
        self.assertEqual(st["offset"]["value"], "2")

    def test_order_nulls(self):
        ob = self.first_stmt("SELECT a FROM t ORDER BY a NULLS FIRST, b DESC NULLS LAST")["order_by"]
        i0, i1 = ob["items"]
        self.assertEqual(i0["nulls"], "first")
        self.assertEqual(i1["direction"], "desc")
        self.assertEqual(i1["nulls"], "last")

    def test_joins(self):
        core = self.first_stmt("SELECT * FROM a INNER JOIN b ON a.id = b.id LEFT OUTER JOIN c USING (id) CROSS JOIN d")["body"]
        j = core["from"][0]
        self.assertEqual(j["kind"], "CROSS JOIN")
        self.assertEqual(j["right"]["name"], ["d"])
        inner = j["left"]
        self.assertEqual(inner["kind"], "LEFT OUTER JOIN")
        self.assertEqual(inner["using"], ["id"])
        self.assertEqual(inner["left"]["kind"], "INNER JOIN")
        self.assertEqual(inner["left"]["on"]["op"], "=")

    def test_join_on_and_using(self):
        core = self.first_stmt("SELECT * FROM a JOIN b ON a.x = b.x JOIN c USING (k1, k2)")["body"]
        outer = core["from"][0]
        self.assertEqual(outer["using"], ["k1", "k2"])
        self.assertEqual(outer["left"]["on"]["type"], "Binary")

    def test_subquery_table_and_alias(self):
        core = self.first_stmt("SELECT s.x FROM (SELECT x FROM t) AS s (x) WHERE s.x > 1")["body"]
        t = core["from"][0]
        self.assertEqual(t["type"], "SubqueryTable")
        self.assertEqual(t["alias"]["name"], "s")
        self.assertEqual(t["columns"], ["x"])

    def test_with_cte(self):
        st = self.first_stmt("WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM cnt WHERE x < 10) SELECT x FROM cnt")
        self.assertEqual(st["type"], "Select")
        w = st["with"]
        self.assertEqual(w["type"], "With")
        self.assertTrue(w["recursive"])
        cte = w["ctes"][0]
        self.assertEqual(cte["name"], "cnt")
        self.assertEqual(cte["columns"], ["x"])
        self.assertEqual(cte["query"]["body"]["type"], "SetOp")

    def test_cte_materialized(self):
        st = self.first_stmt("WITH a AS MATERIALIZED (SELECT 1), b AS NOT MATERIALIZED (SELECT 2) SELECT * FROM a")
        ctes = st["with"]["ctes"]
        self.assertEqual(ctes[0]["materialized"], "MATERIALIZED")
        self.assertEqual(ctes[1]["materialized"], "NOT MATERIALIZED")

    def test_setops(self):
        st = self.first_stmt("SELECT 1 UNION ALL SELECT 2 INTERSECT SELECT 3 EXCEPT SELECT 4")
        body = st["body"]
        self.assertEqual(body["type"], "SetOp")
        self.assertEqual(body["op"], "EXCEPT")
        self.assertEqual(body["left"]["op"], "INTERSECT")
        self.assertEqual(body["left"]["left"]["op"], "UNION")
        self.assertTrue(body["left"]["left"]["all"])

    def test_values(self):
        st = self.first_stmt("VALUES (1, 'a'), (2, 'b')")
        self.assertEqual(st["body"]["type"], "Values")
        self.assertEqual(len(st["body"]["rows"]), 2)
        self.assertEqual(len(st["body"]["rows"][1]["values"]), 2)

    def test_window_function(self):
        expr = self.first_stmt("SELECT row_number() OVER (PARTITION BY dept ORDER BY salary DESC) FROM emp")["body"]["results"][0]["expr"]
        self.assertEqual(expr["type"], "Function")
        w = expr["over"]
        self.assertEqual(w["type"], "Window")
        self.assertEqual(len(w["partition_by"]["items"]), 1)
        self.assertEqual(w["order_by"]["items"][0]["direction"], "desc")

    def test_window_frame_and_named_window(self):
        st = self.first_stmt("SELECT sum(x) OVER w FROM t WINDOW w AS (PARTITION BY a ORDER BY b ROWS BETWEEN 1 PRECEDING AND CURRENT ROW)")
        core = st["body"]
        self.assertEqual(core["windows"]["items"][0]["name"], "w")
        frame = core["windows"]["items"][0]["spec"]["frame"]
        self.assertEqual(frame["unit"], "ROWS")
        self.assertEqual(frame["start"]["kind"], "PRECEDING")
        self.assertEqual(frame["end"]["kind"], "CURRENT ROW")

    def test_filter_and_within_group(self):
        e1 = self.first_stmt("SELECT count(*) FILTER (WHERE x > 0) FROM t")["body"]["results"][0]["expr"]
        self.assertEqual(e1["filter"]["op"], ">")
        self.assertTrue(e1["star"])
        e2 = self.first_stmt("SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY x) FROM t")["body"]["results"][0]["expr"]
        self.assertEqual(e2["within_group"]["items"][0]["expr"]["name"], "x")

    def test_case_cast_collate_extract(self):
        res = self.first_stmt("SELECT CASE WHEN a > 1 THEN 'b' ELSE 'c' END, CAST(x AS DECIMAL(10, 2)), y::TEXT, z COLLATE NOCASE, EXTRACT(YEAR FROM d) FROM t")["body"]["results"]
        self.assertEqual(res[0]["expr"]["type"], "Case")
        self.assertEqual(res[1]["expr"]["type"], "Cast")
        self.assertEqual(res[1]["expr"]["data_type"]["name"], "DECIMAL")
        self.assertEqual(res[1]["expr"]["data_type"]["args"][0]["value"], "10")
        self.assertEqual(res[2]["expr"]["type"], "Cast")
        self.assertEqual(res[2]["expr"]["data_type"]["name"], "TEXT")
        self.assertEqual(res[3]["expr"]["type"], "Collate")
        self.assertEqual(res[3]["expr"]["collation"], "NOCASE")
        self.assertEqual(res[4]["expr"]["type"], "Extract")
        self.assertEqual(res[4]["expr"]["field"], "YEAR")

    def test_predicates(self):
        res = self.first_stmt("SELECT a IS NOT NULL, b IS DISTINCT FROM c, d BETWEEN 1 AND 2, e NOT IN (1, 2), f NOT LIKE 'x%' ESCAPE '!', EXISTS (SELECT 1) FROM t")["body"]["results"]
        self.assertEqual(res[0]["expr"]["type"], "Is")
        self.assertTrue(res[0]["expr"]["negated"])
        self.assertEqual(res[1]["expr"]["check"], "DISTINCT FROM")
        self.assertEqual(res[2]["expr"]["type"], "Between")
        self.assertEqual(res[3]["expr"]["type"], "In")
        self.assertTrue(res[3]["expr"]["negated"])
        self.assertEqual(res[4]["expr"]["type"], "Like")
        self.assertEqual(res[4]["expr"]["escape"]["value"], "!")
        self.assertEqual(res[5]["expr"]["type"], "Exists")

    def test_precedence_json(self):
        e = self.first_stmt("SELECT 1 + 2 * 3 FROM t")["body"]["results"][0]["expr"]
        self.assertEqual(e["op"], "+")
        self.assertEqual(e["right"]["op"], "*")
        e2 = self.first_stmt("SELECT a OR b AND c FROM t")["body"]["results"][0]["expr"]
        self.assertEqual(e2["op"], "OR")
        self.assertEqual(e2["right"]["op"], "AND")
        e3 = self.first_stmt("SELECT NOT a = b FROM t")["body"]["results"][0]["expr"]
        self.assertEqual(e3["type"], "Unary")
        self.assertEqual(e3["operand"]["op"], "=")

    def test_literals_and_identifiers(self):
        res = self.first_stmt("SELECT NULL, TRUE, FALSE, 42, 'it''s', 'x' FROM \"my table\" AS t")["body"]["results"]
        kinds = [r["expr"]["type"] for r in res]
        self.assertEqual(kinds, ["Null", "Bool", "Bool", "Number", "String", "String"])
        self.assertEqual(res[4]["expr"]["value"], "it's")
        self.assertEqual(self.first_stmt('SELECT "col" FROM t')["body"]["results"][0]["expr"]["quoted"], True)

    def test_star_and_qualified_star(self):
        res = self.first_stmt("SELECT *, t.* FROM t")["body"]["results"]
        self.assertEqual(res[0]["expr"]["type"], "Star")
        self.assertNotIn("qualifier", res[0]["expr"])
        self.assertEqual(res[1]["expr"]["qualifier"], ["t"])

    def test_insert_and_returning(self):
        st = self.first_stmt("INSERT OR REPLACE INTO t (a, b) VALUES (1, 2) RETURNING id")
        self.assertEqual(st["type"], "Insert")
        self.assertEqual(st["or"], "OR REPLACE")
        self.assertEqual(st["columns"], ["a", "b"])
        self.assertEqual(st["source"]["type"], "Values")
        self.assertEqual(len(st["returning"]["items"]), 1)

    def test_insert_on_conflict(self):
        st = self.first_stmt("INSERT INTO t (id, n) VALUES (1, 'a') ON CONFLICT (id) DO UPDATE SET n = excluded.n WHERE excluded.n <> ''")
        oc = st["on_conflict"]
        self.assertEqual(oc["action"], "UPDATE")
        self.assertEqual(oc["target"], ["id"])
        self.assertEqual(len(oc["set"]), 1)
        self.assertIsNotNone(oc["where"])
        st2 = self.first_stmt("INSERT INTO t VALUES (1) ON CONFLICT DO NOTHING")
        self.assertEqual(st2["on_conflict"]["action"], "NOTHING")

    def test_update_delete(self):
        up = self.first_stmt("UPDATE OR IGNORE t AS x SET a = 1, (b, c) = (SELECT 1, 2) FROM u WHERE u.id = x.id RETURNING x.a")
        self.assertEqual(up["type"], "Update")
        self.assertEqual(up["or"], "OR IGNORE")
        self.assertEqual(len(up["set"]), 2)
        self.assertEqual(up["set"][1]["columns"], ["b", "c"])
        self.assertIsNotNone(up["from"])
        self.assertIsNotNone(up["returning"])
        de = self.first_stmt("DELETE FROM t USING u WHERE t.id = u.id RETURNING *")
        self.assertEqual(de["type"], "Delete")
        self.assertEqual(len(de["using"]["items"]), 1)
        self.assertIsNotNone(de["returning"])

    def test_create_table_constraints(self):
        st = self.first_stmt("CREATE TABLE t (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL DEFAULT 'x' CHECK (length(name) > 0), ref INTEGER REFERENCES u (id) ON DELETE CASCADE, CONSTRAINT uq UNIQUE (name), FOREIGN KEY (ref) REFERENCES u (id))")
        self.assertEqual(st["type"], "CreateTable")
        cols = st["columns"]
        self.assertEqual(cols[0]["constraints"][0]["kind"], "PRIMARY KEY AUTOINCREMENT")
        kinds = [c["kind"] for c in cols[1]["constraints"]]
        self.assertEqual(kinds, ["NOT NULL", "DEFAULT", "CHECK"])
        refs = cols[2]["constraints"][0]["references"]
        self.assertEqual(refs["table"], ["u"])
        self.assertEqual(refs["on_delete"], "CASCADE")
        self.assertEqual(cols[3]["name"], "uq")
        self.assertEqual(cols[4]["kind"], "FOREIGN KEY")

    def test_types(self):
        st = self.first_stmt("CREATE TABLE t (a DOUBLE PRECISION, b TIMESTAMP WITH TIME ZONE, c DECIMAL(10, 2), d VARCHAR(255), e INT[])")
        types = [c["type"] for c in st["columns"]]
        self.assertEqual(types[0]["name"], "DOUBLE PRECISION")
        self.assertEqual(types[1]["name"], "TIMESTAMP WITH TIME ZONE")
        self.assertEqual([x["value"] for x in types[2]["args"]], ["10", "2"])
        self.assertEqual(types[4]["array_dims"], 1)

    def test_create_view_index_drop_alter(self):
        v = self.first_stmt("CREATE OR REPLACE VIEW v (x, y) AS SELECT a, b FROM t")
        self.assertTrue(v["or_replace"])
        self.assertEqual(v["columns"], ["x", "y"])
        i = self.first_stmt("CREATE UNIQUE INDEX IF NOT EXISTS idx ON t (a DESC, lower(b)) WHERE a IS NOT NULL")
        self.assertTrue(i["unique"])
        self.assertEqual(len(i["columns"]), 2)
        self.assertIsNotNone(i["where"])
        d = self.first_stmt("DROP TABLE IF EXISTS a, b CASCADE")
        self.assertEqual(d["object"], "TABLE")
        self.assertEqual(d["names"], ["a", "b"])
        self.assertTrue(d["cascade"])
        a = self.first_stmt("ALTER TABLE t ADD COLUMN c TEXT")
        self.assertEqual(a["actions"][0]["kind"], "ADD COLUMN")
        a2 = self.first_stmt("ALTER TABLE t RENAME COLUMN a TO b")
        self.assertEqual(a2["actions"][0]["kind"], "RENAME COLUMN")

    def test_misc_statements(self):
        self.assertEqual(self.first_stmt("PRAGMA foreign_keys = ON")["type"], "Pragma")
        self.assertEqual(self.first_stmt("PRAGMA table_info('t')")["value"]["type"], "String")
        ex = self.first_stmt("EXPLAIN QUERY PLAN SELECT 1")
        self.assertTrue(ex["query_plan"])
        self.assertEqual(self.first_stmt("BEGIN TRANSACTION")["kind"], "BEGIN")
        self.assertEqual(self.first_stmt("ROLLBACK TO SAVEPOINT sp")["savepoint"], "sp")
        self.assertEqual(self.first_stmt("ATTACH DATABASE 'x.db' AS x")["name"], "x")
        self.assertEqual(self.first_stmt("TRUNCATE TABLE t")["type"], "Truncate")

    def test_sexp_output(self):
        p = run(["--sexp", "-e", "SELECT a FROM t"])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertTrue(p.stdout.startswith("(script (select (select-core (result a)"))
        p = run(["--sexp", "-e", "DELETE FROM t"])
        self.assertTrue(p.stdout.startswith("(script (delete (table t))"))


class TestGolden(SqlTestCase):
    def test_golden_json(self):
        for name in fixture_names():
            with self.subTest(fixture=name):
                p = run(["--json", os.path.join(FIXTURES, name + ".sql")])
                self.assertEqual(p.returncode, 0, p.stderr)
                self.assertEqual(json.loads(p.stdout),
                                 json.load(open(os.path.join(GOLDEN, name + ".json"))))

    def test_golden_pretty(self):
        for name in fixture_names():
            with self.subTest(fixture=name):
                p = run(["--pretty", os.path.join(FIXTURES, name + ".sql")])
                self.assertEqual(p.returncode, 0, p.stderr)
                self.assertEqual(p.stdout, open(os.path.join(GOLDEN, name + ".pretty.sql")).read())


class TestPrettyRoundTrip(SqlTestCase):
    def test_fixtures_idempotent_and_ast_stable(self):
        for name in fixture_names():
            with self.subTest(fixture=name):
                src = os.path.join(FIXTURES, name + ".sql")
                first = run(["--pretty", src])
                self.assertEqual(first.returncode, 0, first.stderr)
                second = run(["--pretty", "-"], stdin=first.stdout)
                self.assertEqual(second.returncode, 0, second.stderr)
                self.assertEqual(first.stdout, second.stdout)
                self.assertEqual(norm_ast(self.json_of(path=src)), norm_ast(self.json_of(src=first.stdout)))

    def test_every_corpus_statement_round_trips(self):
        corpus = split_statements(open(os.path.join(FIXTURES, "sqlite_corpus.txt")).read())
        self.assertGreaterEqual(len(corpus), 60)
        for stmt in corpus:
            with self.subTest(stmt=stmt[:50]):
                first = run(["--pretty", "-e", stmt])
                self.assertEqual(first.returncode, 0, first.stderr)
                second = run(["--pretty", "-"], stdin=first.stdout)
                self.assertEqual(second.returncode, 0, second.stderr)
                self.assertEqual(first.stdout, second.stdout)
                self.assertEqual(norm_ast(self.json_of(stmt)), norm_ast(self.json_of(first.stdout)))


class TestSQLiteConformance(SqlTestCase):
    """Conformance oracle: Python's sqlite3 (SQLite 3.55 on this machine)."""

    def _fresh(self, script):
        con = sqlite3.connect(":memory:")
        con.executescript(script)
        return con

    def test_pretty_printed_setup_script_builds_identical_database(self):
        setup = open(os.path.join(FIXTURES, "sqlite_setup.sql")).read()
        pretty = run(["--pretty", os.path.join(FIXTURES, "sqlite_setup.sql")])
        self.assertEqual(pretty.returncode, 0, pretty.stderr)
        a = self._fresh(setup)
        b = self._fresh(pretty.stdout)
        q = "SELECT type, name FROM sqlite_master ORDER BY type, name"
        self.assertEqual(a.execute(q).fetchall(), b.execute(q).fetchall())
        for (t,) in a.execute("SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name").fetchall():
            cols_a = a.execute("PRAGMA table_info(%s)" % t).fetchall()
            cols_b = b.execute("PRAGMA table_info(%s)" % t).fetchall()
            self.assertEqual(cols_a, cols_b, t)
            self.assertEqual(a.execute("SELECT * FROM %s ORDER BY 1, 2" % t).fetchall(),
                             b.execute("SELECT * FROM %s ORDER BY 1, 2" % t).fetchall(), t)

    def test_corpus_statements_accepted_and_execute_identically(self):
        setup = open(os.path.join(FIXTURES, "sqlite_setup.sql")).read()
        corpus = split_statements(open(os.path.join(FIXTURES, "sqlite_corpus.txt")).read())
        self.assertGreaterEqual(len(corpus), 60)
        db_orig = self._fresh(setup)
        db_pretty = self._fresh(setup)
        for i, stmt in enumerate(corpus):
            with self.subTest(index=i, stmt=stmt[:60]):
                chk = run(["--check", "-e", stmt])
                self.assertEqual(chk.returncode, 0, chk.stderr)
                pp = run(["--pretty", "-e", stmt])
                self.assertEqual(pp.returncode, 0, pp.stderr)
                pretty_stmt = pp.stdout.rstrip("\n").rstrip(";")
                r1 = db_orig.execute(stmt)
                rows1 = r1.fetchall()
                r2 = db_pretty.execute(pretty_stmt)
                rows2 = r2.fetchall()
                self.assertEqual(rows1, rows2, pretty_stmt)

    def test_window_and_cte_queries_match_sqlite_results(self):
        setup = open(os.path.join(FIXTURES, "sqlite_setup.sql")).read()
        queries = [
            "SELECT id, amount, sum(amount) OVER (ORDER BY id) AS running FROM orders ORDER BY id",
            "SELECT id, row_number() OVER (PARTITION BY emp_id ORDER BY amount DESC) AS rn FROM orders ORDER BY id",
            "SELECT id, rank() OVER (ORDER BY amount DESC) AS rk, dense_rank() OVER (ORDER BY amount) AS dr FROM orders ORDER BY id",
            "SELECT id, lag(amount) OVER (ORDER BY id) AS prev, lead(amount) OVER (ORDER BY id) AS nxt FROM orders ORDER BY id",
            "SELECT id, avg(amount) OVER (ORDER BY id ROWS BETWEEN 1 PRECEDING AND CURRENT ROW) AS ma FROM orders ORDER BY id",
            "WITH RECURSIVE nums(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM nums WHERE n < 5) SELECT n FROM nums ORDER BY n",
            "WITH paid AS (SELECT * FROM orders WHERE status = 'paid') SELECT count(*), sum(amount) FROM paid",
        ]
        a = self._fresh(setup)
        b = self._fresh(setup)
        for q in queries:
            with self.subTest(query=q[:50]):
                pp = run(["--pretty", "-e", q])
                self.assertEqual(pp.returncode, 0, pp.stderr)
                rows_a = a.execute(q).fetchall()
                rows_b = b.execute(pp.stdout.rstrip().rstrip(";")).fetchall()
                self.assertTrue(len(rows_a) > 0)
                self.assertEqual(rows_a, rows_b)

    def test_sqlite_accepts_printed_queries(self):
        setup = open(os.path.join(FIXTURES, "sqlite_setup.sql")).read()
        con = self._fresh(setup)
        ok = 0
        for stmt in split_statements(open(os.path.join(FIXTURES, "sqlite_corpus.txt")).read()):
            pp = run(["--pretty", "-e", stmt])
            self.assertEqual(pp.returncode, 0, pp.stderr)
            pretty_stmt = pp.stdout.rstrip().rstrip(";")
            try:
                con.execute("EXPLAIN " + pretty_stmt)
            except sqlite3.OperationalError as exc:
                msg = str(exc)
                # stateful DDL/DML (views, indexes, alters, follow-up inserts) is
                # covered by the sequential execution test; here we only check
                # that SQLite's parser accepts the printed statement.
                if any(k in msg for k in ("no such table", "no such view", "no such index", "no such column", "already exists", "unknown database")):
                    continue
                self.fail("%s: %s -> %s" % (msg, stmt, pretty_stmt))
            ok += 1
        self.assertGreaterEqual(ok, 25)


class TestNegative(SqlTestCase):
    def test_negative_fixtures(self):
        expected = json.load(open(os.path.join(FIXTURES, "negative", "expected.json")))
        self.assertGreaterEqual(len(expected), 30)
        con = sqlite3.connect(":memory:")
        for name, want in expected.items():
            with self.subTest(fixture=name):
                path = os.path.join(FIXTURES, "negative", name)
                p = run(["--json", path])
                self.assertEqual(p.returncode, 1, p.stderr)
                self.assertEqual(p.stdout, "")
                line = p.stderr.strip()
                self.assertTrue(line.startswith("%s:%d:%d: SyntaxError: " % (path, want["line"], want["col"])), line)
                self.assertIn(want["message"], line)
                if want.get("sqlite_rejects"):
                    with self.assertRaises(sqlite3.Error, msg=name):
                        con.execute("EXPLAIN " + open(path).read().strip().rstrip(";"))

    def test_inline_syntax_errors(self):
        cases = [
            "SELECT FROM t", "SELECT * FROM", "SELECT (1", "SELECT 'abc", "SELECT * FROM t WHERE",
            "SELECT * FROM t JOIN u ON", "INSERT INTO t VALUES", "UPDATE t SET", "DELETE t",
            "CREATE TABLE t (", "DROP TABLE", "SELECT 1 UNION", "SELECT 1 +", "SELECT CASE END",
            "WITH c AS SELECT 1 SELECT * FROM c", "SELECT * FROM t GROUP a", "SELECT * FROM t LIMIT",
        ]
        for src in cases:
            with self.subTest(src=src):
                p = run(["--json", "-e", src])
                self.assertEqual(p.returncode, 1, (src, p.stdout[:80]))
                self.assertIn("SyntaxError", p.stderr)

    def test_tokens_mode_reports_lex_errors(self):
        p = run(["--tokens", "-e", "SELECT 'unterminated"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("unterminated string literal", p.stderr)


class TestStatsAndBench(SqlTestCase):
    def test_stats(self):
        p = run(["--stats", "-e", "SELECT a, b FROM t WHERE a = 1 ORDER BY b"])
        self.assertEqual(p.returncode, 0, p.stderr)
        kv = dict(line.split(": ", 1) for line in p.stdout.strip().split("\n"))
        self.assertEqual(kv["statements"], "1")
        self.assertGreater(int(kv["nodes"]), 5)
        self.assertGreater(int(kv["depth"]), 2)
        self.assertGreater(int(kv["tokens"]), 5)

    def test_bench(self):
        script = "\n".join(st + ";" for st in split_statements(open(os.path.join(FIXTURES, "sqlite_corpus.txt")).read())) + "\n"
        with tempfile.TemporaryDirectory() as td:
            path = os.path.join(td, "corpus.sql")
            with open(path, "w") as f:
                f.write(script)
            p = run(["--bench", "5", path])
            self.assertEqual(p.returncode, 0, p.stderr)
            kv = dict(line.split(": ", 1) for line in p.stdout.strip().split("\n"))
            self.assertEqual(kv["parses"], "5")
            self.assertGreater(float(kv["total_ms"]), 0.0)
            self.assertGreater(float(kv["throughput_mb_s"]), 0.0)
            self.assertGreater(int(kv["nodes"]), 500)

    def test_selftest(self):
        p = run(["--selftest"])
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertRegex(p.stdout.strip(), r"^selftest: \d+ passed, 0 failed, \d+ total$")


class TestLibraryEmbed(SqlTestCase):
    def test_embed_example_builds_and_runs(self):
        cplus = _cplus()
        self.assertIsNotNone(cplus, "C+ compiler not found")
        os.makedirs(os.path.join(APP, "bin"), exist_ok=True)
        subprocess.run([cplus, "build", os.path.join(APP, "examples", "embed.cp"),
                        "--release", "--default", "--no-werror", "--sanitize=none",
                        "-I", os.path.join(APP, "src"), "-o", EMBED],
                       check=True, cwd=APP, capture_output=True, text=True)
        p = subprocess.run([EMBED, "SELECT id, name FROM users WHERE active = 1"], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("statements: 1", p.stdout)
        self.assertIn("first statement: SELECT with 2 result column(s)", p.stdout)
        self.assertIn("first table: users", p.stdout)
        self.assertIn("has WHERE clause: yes", p.stdout)
        self.assertIn("SELECT id, name\nFROM users\nWHERE active = 1;", p.stdout)
        p = subprocess.run([EMBED, "INSERT INTO t (a) VALUES (1)"], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("first statement: INSERT into t", p.stdout)
        p = subprocess.run([EMBED, "SELECT FROM"], capture_output=True, text=True)
        self.assertEqual(p.returncode, 1)
        self.assertIn("parse error at 1:8", p.stderr)


if __name__ == "__main__":
    unittest.main()
