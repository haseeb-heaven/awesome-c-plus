"""End-to-end tests for cduck — the columnar analytical SQL engine.

Run:  python3 -m pytest tests/cduck -q

Coverage:
  * CLI contract (help, version, selftest, stdin, --file, --repl, options)
  * SQL semantics cross-checked against SQLite on the same CSV fixtures
    (also against DuckDB when the `duckdb` module is installed)
  * Parquet subset parity with the CSV fixtures + negative corruption tests
  * output formats (table, JSON, NDJSON, CSV) and EXPLAIN / EXPLAIN ANALYZE
  * negative tests for unsupported or malformed SQL
  * the embeddable C library (compiles a C harness against dist/libcduck.a)
"""
import csv
import json
import math
import os
import re
import shutil
import sqlite3
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cduck"
BIN = PROJECT / "bin" / "cduck"
DIST = PROJECT / "dist" / "cduck-macos-arm64"
LIB = PROJECT / "dist" / "libcduck.a"
FIX = Path(__file__).resolve().parent / "fixtures"
EMBED = Path(__file__).resolve().parent / "embed"


# ---------------------------------------------------------------------------
# helpers
# ---------------------------------------------------------------------------

_memo = {}


def binary():
    if "path" in _memo:
        return _memo["path"]
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
    newest = max(
        [p.stat().st_mtime for p in (PROJECT / "src").glob("*")]
        + [(PROJECT / "build.sh").stat().st_mtime]
    )
    if not BIN.exists() or BIN.stat().st_mtime < newest:
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT,
                       capture_output=True, text=True, timeout=600)
    _memo["path"] = BIN
    return BIN


def run(*args, stdin=None, timeout=90):
    return subprocess.run([str(binary()), *map(str, args)], input=stdin, capture_output=True,
                          text=True, timeout=timeout)


def ok(*args, stdin=None):
    proc = run(*args, stdin=stdin)
    if proc.returncode != 0:
        raise AssertionError(f"cduck {' '.join(map(str, args))} failed ({proc.returncode}):\n{proc.stderr}")
    return proc


def rows(sql, *opts, ordered=False):
    """Run SQL with JSON output and return a list of lists."""
    proc = ok("-F", "json", *opts, sql)
    data = json.loads(proc.stdout)
    return [[r[c] for c in r] for r in data], list(data[0].keys()) if data else []


def csv_rows(sql, *opts):
    proc = ok("-F", "csv", *opts, sql)
    return list(csv.reader(proc.stdout.splitlines()))


def fails(sql, *opts, contains=None, code=1):
    proc = run("-F", "json", *opts, sql) if code != 2 else run(*opts, sql)
    assert proc.returncode == code, f"expected exit {code}, got {proc.returncode}: {proc.stdout}{proc.stderr}"
    assert proc.stderr.strip(), "expected a diagnostic on stderr"
    assert proc.returncode > 0, "process must exit normally, not via a signal"
    if contains:
        assert contains.lower() in proc.stderr.lower(), proc.stderr
    return proc.stderr


# ---------------------------------------------------------------------------
# SQLite oracle
# ---------------------------------------------------------------------------

INT_RE = re.compile(r"^[+-]?\d+$")


def _is_int(s):
    if not INT_RE.match(s):
        return False
    try:
        v = int(s)
    except ValueError:
        return False
    return -(2 ** 63) <= v <= 2 ** 63 - 1


def _is_float(s):
    if s != s.strip() or s == "":
        return False
    low = s.lower()
    if "x" in low or low in ("nan", "inf", "-inf", "+inf", "infinity", "-infinity"):
        return False
    try:
        f = float(s)
    except ValueError:
        return False
    return math.isfinite(f)


def _infer_col(raw):
    kinds = set()
    for s in raw:
        if s is None:
            continue
        if _is_int(s):
            kinds.add("int")
        elif _is_float(s):
            kinds.add("float")
        elif s.lower() in ("true", "false"):
            kinds.add("bool")
        else:
            kinds.add("str")
    if not kinds:
        return "str"
    if kinds == {"int"}:
        return "int"
    if kinds <= {"int", "float"} and "float" in kinds:
        return "float"
    if kinds == {"bool"}:
        return "bool"
    return "str"


def load_sqlite(con, name, path):
    with open(path, newline="") as f:
        recs = list(csv.reader(f))
    header, body = recs[0], [r for r in recs[1:] if r]
    cols = []
    for i in range(len(header)):
        col_raw = [(r[i] if r[i] != "" else None) for r in body]
        cols.append(_infer_col(col_raw))
    decl = {"int": "INTEGER", "float": "REAL", "bool": "INTEGER", "str": "TEXT"}
    con.execute(f'CREATE TABLE "{name}" (' + ", ".join(f'"{h}" {decl[c]}' for h, c in zip(header, cols)) + ")")
    for r in body:
        vals = []
        for v, t in zip(r, cols):
            if v == "":
                vals.append(None)
            elif t in ("int",):
                vals.append(int(v))
            elif t == "float":
                vals.append(float(v))
            elif t == "bool":
                vals.append(1 if v.lower() == "true" else 0)
            else:
                vals.append(v)
        con.execute(f'INSERT INTO "{name}" VALUES (' + ",".join("?" * len(header)) + ")", vals)


@pytest.fixture(scope="module")
def sqlite_db():
    con = sqlite3.connect(":memory:")
    load_sqlite(con, "employees", FIX / "employees.csv")
    load_sqlite(con, "departments", FIX / "departments.csv")
    load_sqlite(con, "sales", FIX / "sales.csv")
    return con


def canon_val(v):
    if v is None:
        return ("N",)
    if isinstance(v, bool):
        return ("V", 1.0 if v else 0.0)
    if isinstance(v, (int, float)):
        return ("V", round(float(v), 6))
    return ("S", str(v))


def canon_rows(rs):
    return [tuple(canon_val(v) for v in row) for row in rs]


def assert_same(got, expected, ordered=False, label=""):
    cg, ce = canon_rows(got), canon_rows(expected)
    if not ordered:
        cg, ce = sorted(cg, key=repr), sorted(ce, key=repr)
    assert cg == ce, f"{label}\ncduck : {got}\noracle: {expected}"


def run_oracle(con, sql):
    cur = con.execute(sql)
    return [list(r) for r in cur.fetchall()]


CSV_TABLES = ("-t", f"employees={FIX / 'employees.csv'}", "-t", f"departments={FIX / 'departments.csv'}",
              "-t", f"sales={FIX / 'sales.csv'}")


# ---------------------------------------------------------------------------
# CLI contract
# ---------------------------------------------------------------------------

def test_help_lists_features():
    proc = ok("--help")
    text = proc.stdout
    for needle in ("Usage:", "--selftest", "--explain", "read_parquet", "window functions", "OVER", "LIMIT"):
        assert needle in text, needle


def test_version():
    proc = ok("--version")
    assert proc.stdout.strip() == "cduck 1.0.0"


def test_selftest_passes():
    proc = ok("--selftest")
    m = re.search(r"selftest: (\d+) passed, (\d+) failed", proc.stdout)
    assert m, proc.stdout
    assert int(m.group(1)) >= 25 and int(m.group(2)) == 0


def test_usage_errors():
    p = run("--nope")
    assert p.returncode == 2 and "unknown option" in p.stderr
    p = run("-F", "xml", "SELECT 1")
    assert p.returncode == 2 and "unknown format" in p.stderr
    p = run("--table", "-t")
    assert p.returncode == 2
    p = run("--table", "bad", "SELECT 1")
    assert p.returncode == 2 and "NAME=PATH" in p.stderr
    p = run("SELECT 1", "SELECT 2")
    assert p.returncode == 2 and "unexpected argument" in p.stderr
    p = run("-f")
    assert p.returncode == 2


def test_stdin_query():
    proc = ok("-F", "csv", stdin="SELECT 40 + 2 AS answer\n")
    assert csv_rows_from(proc.stdout) == [["answer"], ["42"]]


def csv_rows_from(text):
    return list(csv.reader(text.splitlines()))


def test_file_with_multiple_statements(tmp_path):
    q = tmp_path / "q.sql"
    q.write_text(
        "-- a comment\n"
        "SELECT 1 AS a; /* block */ SELECT 2 AS b;\n"
        "SELECT ';' AS semi;\n"
    )
    proc = ok("-F", "csv", "--file", q)
    assert proc.stdout.splitlines() == ["a", "1", "b", "2", "semi", ";"]


def test_file_dash_reads_stdin():
    proc = ok("-F", "csv", "-f", "-", stdin="SELECT 7 AS n;")
    assert proc.stdout.splitlines() == ["n", "7"]


def test_missing_file_and_table_errors():
    fails("SELECT * FROM 'no/such/file.csv'", contains="cannot open file")
    fails("SELECT * FROM no_such_table", contains="unknown table")


def test_repl_session():
    script = "SELECT 1 + 1 AS two;\nSELECT\n  3 * 3 AS nine;\n\\q\n"
    proc = ok("-F", "csv", "--repl", stdin=script)
    out = proc.stdout
    assert "cduck 1.0.0" in out
    assert "two\n2" in out
    assert "nine\n9" in out


def test_registered_tables_forms():
    t = f"employees={FIX / 'employees.csv'}"
    # --table NAME=PATH
    p = ok("-F", "csv", "--table", t, "SELECT COUNT(*) AS n FROM employees")
    assert p.stdout.splitlines() == ["n", "12"]
    # --table=NAME=PATH
    p = ok("-F", "csv", f"--table={t}", "SELECT COUNT(*) AS n FROM employees")
    assert p.stdout.splitlines() == ["n", "12"]
    # read_csv() and quoted path
    p = ok("-F", "csv", f"SELECT COUNT(*) AS n FROM read_csv('{FIX / 'employees.csv'}')")
    assert p.stdout.splitlines() == ["n", "12"]
    p = ok("-F", "csv", f"SELECT COUNT(*) AS n FROM '{FIX / 'employees.csv'}'")
    assert p.stdout.splitlines() == ["n", "12"]


def test_table_output_format_and_no_header():
    proc = ok("-t", f"employees={FIX / 'employees.csv'}",
              "SELECT id, name FROM employees WHERE id <= 2 ORDER BY id")
    lines = proc.stdout.splitlines()
    assert lines[0].split("|")[0].strip() == "id"
    assert set(lines[1]) <= set("-+")
    assert "Alice" in lines[2]
    assert lines[-1] == "(2 rows)"
    proc = ok("--no-header", "-t", f"employees={FIX / 'employees.csv'}",
              "SELECT id FROM employees WHERE id = 1")
    assert "1" in proc.stdout and "id" not in proc.stdout


# ---------------------------------------------------------------------------
# SQL unit-level behaviour (expected values computed by hand)
# ---------------------------------------------------------------------------

def test_arithmetic_and_precedence():
    got, cols = rows("SELECT 1 + 2 * 3 AS a, (1 + 2) * 3 AS b, 10 / 4 AS c, 10 % 3 AS d, -5 + 2 AS e, 7.5 - 2 AS f")
    assert cols == ["a", "b", "c", "d", "e", "f"]
    assert got == [[7, 9, 2.5, 1, -3, 5.5]]
    got, _ = rows("SELECT 1 / 0 AS a, 5 % 0 AS b")
    assert got == [[None, None]]


def test_three_valued_logic():
    got, _ = rows("SELECT (NULL AND false) AS a, (NULL OR true) AS b, (NULL AND true) AS c, (NOT NULL) AS d, (NULL = 1) AS e")
    assert got == [[False, True, None, None, None]]


def test_null_checks_in_like_between():
    got, _ = rows("SELECT NULL IS NULL AS a, 1 IS NOT NULL AS b, 5 BETWEEN 1 AND 10 AS c, 5 NOT BETWEEN 1 AND 4 AS d")
    assert got == [[True, True, True, True]]
    got, _ = rows("SELECT 3 IN (1, 2, 3) AS a, 4 IN (1, NULL) AS b, 4 NOT IN (1, 2) AS c, NULL IN (1) AS d")
    assert got == [[True, None, True, None]]


def test_like_ilike():
    got, _ = rows("SELECT 'alice' LIKE 'a%' AS a, 'alice' LIKE 'A%' AS b, 'alice' ILIKE 'A%' AS c, 'abc' LIKE 'a_c' AS d, 'abc' LIKE 'a%c' AS e")
    assert got == [[True, False, True, True, True]]


def test_case_expressions():
    got, _ = rows("SELECT CASE WHEN 1 > 2 THEN 'x' WHEN 2 > 1 THEN 'y' ELSE 'z' END AS a, "
                  "CASE 2 WHEN 1 THEN 'one' WHEN 2 THEN 'two' END AS b, "
                  "CASE WHEN NULL THEN 'x' END AS c")
    assert got == [["y", "two", None]]


def test_cast_rules():
    got, _ = rows("SELECT CAST('42' AS INT) AS a, CAST(3.9 AS INT) AS b, CAST(-3.9 AS INT) AS c, "
                  "CAST(5 AS STRING) AS d, CAST('2.5' AS DOUBLE) AS e, CAST(0 AS BOOL) AS f, "
                  "CAST('true' AS BOOL) AS g, CAST('nope' AS INT) AS h")
    assert got == [[42, 3, -3, "5", 2.5, False, True, None]]


def test_scalar_functions():
    got, _ = rows(
        "SELECT ABS(-5) AS a, ABS(-2.5) AS b, ROUND(3.14159, 2) AS c, ROUND(2.5) AS d, FLOOR(2.9) AS e, "
        "CEIL(2.1) AS f, SQRT(16) AS g, POWER(2, 10) AS h, MOD(17, 5) AS i, LENGTH('héllo') AS j, "
        "UPPER('aBc') AS k, LOWER('aBc') AS l, SUBSTR('abcdef', 2, 3) AS m, SUBSTR('abcdef', -2) AS n, "
        "TRIM('  hi  ') AS o, LTRIM('xxhi', 'x') AS p, RTRIM('hixx', 'x') AS q, REPLACE('banana', 'na', 'NA') AS r, "
        "CONCAT('a', 1, NULL, true) AS s, COALESCE(NULL, NULL, 7) AS t, NULLIF(3, 3) AS u, "
        "IFNULL(NULL, 'd') AS v, GREATEST(1, 9, 4) AS w, LEAST(1, 9, 4) AS x, TYPEOF(1) AS y, TYPEOF('s') AS z"
    )
    assert got == [[
        5, 2.5, 3.14, 3, 2.0, 3.0, 4.0, 1024.0, 2, 5, "ABC", "abc", "bcd", "ef",
        "hi", "hi", "hi", "baNANA", "a1true", 7, None, "d", 9, 1, "int", "string",
    ]]


def test_string_concat_operator():
    got, _ = rows("SELECT 'a' || 'b' || 1 AS x, 'a' || NULL AS y")
    assert got == [["ab1", None]]


def test_type_inference_of_csv():
    got, _ = rows(
        "SELECT TYPEOF(id) AS ti, TYPEOF(salary) AS ts, TYPEOF(active) AS ta, TYPEOF(name) AS tn "
        f"FROM '{FIX / 'employees.csv'}' WHERE id = 1"
    )
    assert got == [["int", "double", "bool", "string"]]


def test_mixed_case_insensitive_keywords_and_identifiers():
    got, _ = rows(
        f"select ID, Name from '{FIX / 'employees.csv'}' where Id = 1"
    )
    assert got == [[1, "Alice"]]


# ---------------------------------------------------------------------------
# SQLite cross-check (integration)
# ---------------------------------------------------------------------------

ORACLE_QUERIES = [
    # projection / filter / order / limit
    ("proj-filter", "SELECT id, name, dept FROM employees WHERE salary > 90000 ORDER BY id", True),
    ("null-filter", "SELECT id FROM employees WHERE salary IS NULL ORDER BY id", True),
    ("bool-filter", "SELECT id FROM employees WHERE active ORDER BY id", True),
    ("not-null-active", "SELECT id FROM employees WHERE salary IS NOT NULL AND NOT active ORDER BY id", True),
    ("arith-expr", "SELECT id, salary * 1.1 AS raised FROM employees ORDER BY id", True),
    ("in-between", "SELECT id FROM employees WHERE dept IN ('eng', 'ops') AND salary BETWEEN 60000 AND 120000 ORDER BY id", True),
    ("like", "SELECT name FROM employees WHERE LOWER(name) LIKE '%a%' ORDER BY name", True),
    ("not-like", "SELECT name FROM employees WHERE name NOT LIKE 'A%' ORDER BY name", True),
    ("coalesce", "SELECT COALESCE(salary, 0) AS s, IFNULL(salary, -1) AS t FROM employees ORDER BY id", True),
    ("case-band", "SELECT name, CASE WHEN salary >= 100000 THEN 'high' WHEN salary IS NULL THEN 'none' ELSE 'low' END AS band FROM employees ORDER BY id", True),
    ("concat-op", "SELECT name || ':' || dept AS label FROM employees ORDER BY id", True),
    ("cast-div", "SELECT CAST(units AS DOUBLE) / price AS ratio FROM sales ORDER BY id LIMIT 7", True),
    ("distinct-dept", "SELECT DISTINCT dept FROM employees ORDER BY dept", True),
    ("distinct-pair", "SELECT DISTINCT region, product FROM sales ORDER BY region, product", True),
    ("order-desc-nulls-first", "SELECT id FROM employees ORDER BY salary DESC NULLS FIRST, id LIMIT 5", True),
    ("order-asc-nulls-last", "SELECT id FROM employees ORDER BY salary ASC NULLS LAST, id LIMIT 5", True),
    ("limit-offset", "SELECT id FROM employees ORDER BY dept, id LIMIT 4 OFFSET 2", True),
    ("order-expr", "SELECT id, units FROM sales ORDER BY price * units DESC, id DESC LIMIT 5", True),
    ("order-ordinal", "SELECT id, name FROM employees ORDER BY 2 DESC LIMIT 3", True),
    # aggregates
    ("agg-basic", "SELECT dept, COUNT(*) AS n, COUNT(salary) AS cs, SUM(salary) AS s, AVG(salary) AS a, MIN(salary) AS mn, MAX(salary) AS mx FROM employees GROUP BY dept ORDER BY dept", True),
    ("agg-distinct", "SELECT COUNT(*) AS n, COUNT(DISTINCT dept) AS nd FROM employees", True),
    ("agg-having", "SELECT dept, COUNT(*) AS n FROM employees GROUP BY dept HAVING COUNT(*) >= 3 ORDER BY dept", True),
    ("agg-having-avg", "SELECT dept, AVG(salary) AS a FROM employees GROUP BY dept HAVING AVG(salary) > 80000 ORDER BY a DESC", True),
    ("agg-empty", "SELECT SUM(salary) AS s, COUNT(*) AS n, AVG(salary) AS a FROM employees WHERE id > 1000", True),
    ("agg-sales", "SELECT COUNT(*) AS n, SUM(units) AS u, AVG(units) AS a, SUM(units * price) AS rev, AVG(price) AS p FROM sales", True),
    ("agg-two-keys", "SELECT region, product, SUM(units) AS u FROM sales GROUP BY region, product HAVING SUM(units) > 60 ORDER BY region, product", True),
    ("agg-count-distinct", "SELECT region, COUNT(DISTINCT product) AS p, COUNT(discount) AS nd FROM sales GROUP BY region ORDER BY region", True),
    ("agg-minmax-string", "SELECT dept, MIN(name) AS lo, MAX(name) AS hi FROM employees GROUP BY dept ORDER BY dept", True),
    ("agg-expr", "SELECT dept, SUM(salary) * 2 + COUNT(*) AS v FROM employees GROUP BY dept ORDER BY dept", True),
    ("group-by-expr", "SELECT id % 3 AS m, COUNT(*) AS n, SUM(salary) AS s FROM employees GROUP BY id % 3 ORDER BY m", True),
    ("group-by-ordinal", "SELECT dept, COUNT(*) AS n FROM employees GROUP BY 1 ORDER BY 1", True),
    ("group-by-bool", "SELECT active, COUNT(*) AS n FROM employees GROUP BY active ORDER BY active", True),
    ("order-by-alias", "SELECT dept, COUNT(*) AS n FROM employees GROUP BY dept HAVING COUNT(*) > 1 ORDER BY n DESC, dept", True),
    ("agg-case-key", "SELECT CASE dept WHEN 'eng' THEN 'e' WHEN 'sales' THEN 's' ELSE 'o' END AS c, COUNT(*) AS n FROM employees GROUP BY CASE dept WHEN 'eng' THEN 'e' WHEN 'sales' THEN 's' ELSE 'o' END ORDER BY c", True),
    # joins
    ("inner-join", "SELECT e.name, d.location FROM employees e JOIN departments d ON e.dept = d.dept ORDER BY e.id", True),
    ("inner-join-extra", "SELECT e.id, d.dept FROM employees e JOIN departments d ON e.dept = d.dept AND d.budget > e.salary * 3 ORDER BY e.id, d.dept", True),
    ("left-join-count", "SELECT d.dept, COUNT(e.id) AS n FROM departments d LEFT JOIN employees e ON e.dept = d.dept GROUP BY d.dept ORDER BY d.dept", True),
    ("right-join", "SELECT d.dept, e.name FROM employees e RIGHT JOIN departments d ON e.dept = d.dept WHERE d.dept = 'hr' ORDER BY d.dept", True),
    ("full-join", "SELECT e.id AS eid, d.dept AS ddept FROM employees e FULL OUTER JOIN departments d ON e.dept = d.dept WHERE e.id IS NULL OR d.dept = 'hr' ORDER BY d.dept", True),
    ("cross-join", "SELECT COUNT(*) AS n FROM employees CROSS JOIN departments", True),
    ("theta-join", "SELECT e.id, d.dept FROM employees e JOIN departments d ON e.dept = d.dept AND d.budget > e.salary * 3 ORDER BY e.id, d.dept", True),
    ("join-using", "SELECT name, location FROM employees JOIN departments USING (dept) ORDER BY id", True),
    ("join-agg", "SELECT d.location, COUNT(*) AS n, SUM(e.salary) AS s FROM employees e JOIN departments d ON e.dept = d.dept GROUP BY d.location ORDER BY d.location", True),
    ("left-join-null-filter", "SELECT e.name, d.budget FROM employees e LEFT JOIN departments d ON e.dept = d.dept AND e.dept = 'nope' ORDER BY e.id", True),
    ("three-way-join", "SELECT e.name, d.location, s.units FROM employees e JOIN departments d ON e.dept = d.dept JOIN sales s ON s.id = e.id WHERE s.id <= 5 ORDER BY e.id", True),
    # windows
    ("win-row-number", "SELECT id, dept, ROW_NUMBER() OVER (PARTITION BY dept ORDER BY salary DESC NULLS LAST, id) AS rn FROM employees ORDER BY id", True),
    ("win-rank", "SELECT id, RANK() OVER (ORDER BY units) AS r, DENSE_RANK() OVER (ORDER BY units) AS d FROM sales WHERE id <= 30 ORDER BY id", True),
    ("win-running-sum", "SELECT id, SUM(salary) OVER (PARTITION BY dept ORDER BY id) AS running FROM employees ORDER BY id", True),
    ("win-range-peers", "SELECT id, units, SUM(units) OVER (ORDER BY units) AS running FROM sales WHERE id <= 20 ORDER BY id", True),
    ("win-rows-frame", "SELECT id, AVG(units) OVER (ORDER BY id ROWS BETWEEN 2 PRECEDING AND CURRENT ROW) AS ma FROM sales WHERE id <= 10 ORDER BY id", True),
    ("win-count-partition", "SELECT id, COUNT(*) OVER (PARTITION BY region) AS c FROM sales WHERE id <= 15 ORDER BY id", True),
    ("win-lag-lead", "SELECT id, LAG(units) OVER (ORDER BY id) AS prev, LEAD(units, 2, -1) OVER (ORDER BY id) AS next2 FROM sales WHERE id <= 10 ORDER BY id", True),
    ("win-first-last", "SELECT id, FIRST_VALUE(units) OVER (PARTITION BY region ORDER BY id) AS fv, LAST_VALUE(units) OVER (PARTITION BY region ORDER BY id ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING) AS lv FROM sales WHERE id <= 20 ORDER BY id", True),
    ("win-ntile", "SELECT id, NTILE(4) OVER (ORDER BY id) AS q FROM sales WHERE id <= 10 ORDER BY id", True),
    ("win-over-agg", "SELECT region, SUM(SUM(units)) OVER (ORDER BY region) AS running FROM sales GROUP BY region ORDER BY region", True),
    ("win-order-by-window", "SELECT id, units FROM sales ORDER BY ROW_NUMBER() OVER (ORDER BY units DESC, id), id LIMIT 6", True),
    ("win-max-frame", "SELECT id, MAX(units) OVER (PARTITION BY region ORDER BY id ROWS BETWEEN 1 PRECEDING AND 1 FOLLOWING) AS mx FROM sales WHERE id <= 20 ORDER BY id", True),
    # scalar functions shared with SQLite
    ("fn-abs-round", "SELECT id, ABS(salary - 100000) AS d, ROUND(salary / 3.0, 2) AS r FROM employees ORDER BY id", True),
    ("fn-length-upper", "SELECT id, LENGTH(name) AS l, UPPER(name) AS u, LOWER(name) AS lo FROM employees ORDER BY id", True),
    ("fn-substr", "SELECT SUBSTR(name, 1, 3) AS a, SUBSTR(name, 2) AS b FROM employees ORDER BY id", True),
    ("fn-trim", "SELECT TRIM('  pad  ') AS a, LTRIM('xxpad', 'x') AS b, RTRIM('padxx', 'x') AS c, REPLACE(name, 'a', 'A') AS d FROM employees ORDER BY id", True),
    ("fn-cast-sqlite", "SELECT CAST('42' AS INTEGER) AS a, CAST(3.9 AS INTEGER) AS b, CAST(42 AS TEXT) AS c, CAST('3.5' AS REAL) AS d, CAST(7 AS REAL) / 2 AS e", True),
    ("fn-coalesce-mix", "SELECT id, COALESCE(salary, 0) + 1000 AS s, NULLIF(name, 'Bob') AS n FROM employees ORDER BY id", True),
]


@pytest.mark.parametrize("name,sql,ordered", ORACLE_QUERIES, ids=[q[0] for q in ORACLE_QUERIES])
def test_oracle_sqlite(sqlite_db, name, sql, ordered):
    got, _ = rows(sql, *CSV_TABLES)
    expected = run_oracle(sqlite_db, sql)
    assert_same(got, expected, ordered=ordered, label=name)


SQLITE_DIALECT_ONLY = {
    # SQLite and cduck truncate CAST(3.9 AS INTEGER) to 3; DuckDB rounds to 4.
    "fn-cast-sqlite",
}


@pytest.mark.parametrize("name,sql,ordered", ORACLE_QUERIES, ids=[q[0] for q in ORACLE_QUERIES])
def test_oracle_duckdb(name, sql, ordered):
    if name in SQLITE_DIALECT_ONLY:
        pytest.skip("documented CAST-to-INTEGER dialect difference")
    duckdb = pytest.importorskip("duckdb")
    con = duckdb.connect()
    con.execute(f"CREATE VIEW employees AS SELECT * FROM read_csv_auto('{FIX / 'employees.csv'}', header=true)")
    con.execute(f"CREATE VIEW departments AS SELECT * FROM read_csv_auto('{FIX / 'departments.csv'}', header=true)")
    con.execute(f"CREATE VIEW sales AS SELECT * FROM read_csv_auto('{FIX / 'sales.csv'}', header=true)")
    expected = [list(r) for r in con.execute(sql).fetchall()]
    got, _ = rows(sql, *CSV_TABLES)
    # DuckDB keeps booleans as bools, sqlite-parity values may differ in float formatting only
    def norm(v):
        if isinstance(v, bool):
            return ("V", 1.0 if v else 0.0)
        return canon_val(v)
    cg = sorted([tuple(norm(v) for v in r) for r in got], key=repr)
    ce = sorted([tuple(norm(v) for v in r) for r in expected], key=repr)
    assert cg == ce, f"{name}\ncduck : {got}\nduckdb: {expected}"


# ---------------------------------------------------------------------------
# Parquet subset
# ---------------------------------------------------------------------------

def test_parquet_matches_csv_employees():
    q = "SELECT id, name, dept, salary, active FROM {} ORDER BY id"
    from_csv, _ = rows(q.format(f"'{FIX / 'employees.csv'}'"))
    from_pq, _ = rows(q.format(f"'{FIX / 'employees.parquet'}'"))
    assert from_csv == from_pq
    assert len(from_pq) == 12
    assert from_pq[4][3] is None


def test_parquet_plain_and_snappy_dictionary_agree():
    q = "SELECT * FROM {} ORDER BY id"
    a, _ = rows(q.format(f"'{FIX / 'employees.parquet'}'"))
    b, _ = rows(q.format(f"'{FIX / 'employees_plain.parquet'}'"))
    assert a == b
    # row groups: 5 + 5 + 2 with dictionary + snappy
    assert len(a) == 12


def test_parquet_sales_dtypes_and_nulls():
    q = "SELECT id, region, product, units, price, discount FROM {} ORDER BY id"
    from_csv, _ = rows(q.format(f"'{FIX / 'sales.csv'}'"))
    from_pq, _ = rows(q.format(f"'{FIX / 'sales.parquet'}'"))
    assert len(from_csv) == 80
    assert canon_rows(from_csv) == canon_rows(from_pq)
    # float32 column decoded through FLOAT
    got, cols = rows(f"SELECT id, ROUND(weight, 3) AS w FROM '{FIX / 'sales.parquet'}' WHERE id = 1")
    assert cols == ["id", "w"]
    assert got == [[1, 0.625]]


def test_parquet_aggregation_parity():
    sql = "SELECT region, COUNT(*) AS n, SUM(units) AS u, ROUND(AVG(price), 4) AS p FROM {} GROUP BY region ORDER BY region"
    a, _ = rows(sql.format(f"'{FIX / 'sales.csv'}'"))
    b, _ = rows(sql.format(f"'{FIX / 'sales.parquet'}'"))
    assert canon_rows(a) == canon_rows(b)
    assert sum(r[1] for r in a) == 80


def test_parquet_join_with_csv():
    sql = (f"SELECT e.name, s.units FROM '{FIX / 'employees.parquet'}' e "
           f"JOIN '{FIX / 'sales.parquet'}' s ON s.id = e.id ORDER BY e.id")
    got, _ = rows(sql)
    assert len(got) == 12
    assert got[0] == ["Alice", 14]


def test_parquet_negative_files(tmp_path):
    fails(f"SELECT * FROM '{FIX / 'employees_gzip.parquet'}'", contains="unsupported compression codec")
    fails(f"SELECT * FROM '{FIX / 'bad_magic.parquet'}'", contains="not a parquet file")
    trunc = tmp_path / "trunc.parquet"
    data = (FIX / "employees.parquet").read_bytes()
    trunc.write_bytes(data[: len(data) // 2])
    fails(f"SELECT * FROM '{trunc}'", contains="parquet")
    # flip the footer magic
    bad = tmp_path / "badfoot.parquet"
    bad.write_bytes(data[:-4] + b"XXXX")
    fails(f"SELECT * FROM '{bad}'", contains="parquet")
    # empty file
    empty = tmp_path / "empty.parquet"
    empty.write_bytes(b"")
    fails(f"SELECT * FROM '{empty}'", contains="parquet")


# ---------------------------------------------------------------------------
# output formats
# ---------------------------------------------------------------------------

def test_json_output_types():
    proc = ok("-F", "json", "-t", f"employees={FIX / 'employees.csv'}",
              "SELECT id, name, salary, active FROM employees WHERE id IN (1, 5) ORDER BY id")
    data = json.loads(proc.stdout)
    assert data == [
        {"id": 1, "name": "Alice", "salary": 120000, "active": True},
        {"id": 5, "name": "Eve", "salary": None, "active": False},
    ]
    proc = ok("-F", "json", "SELECT 1.5 AS x, NULL AS y, 'q\"uote' AS z")
    data = json.loads(proc.stdout)
    assert data == [{"x": 1.5, "y": None, "z": 'q"uote'}]


def test_ndjson_output():
    proc = ok("-F", "ndjson", "-t", f"employees={FIX / 'employees.csv'}",
              "SELECT id, name FROM employees WHERE id <= 2 ORDER BY id")
    lines = [json.loads(l) for l in proc.stdout.splitlines()]
    assert lines == [{"id": 1, "name": "Alice"}, {"id": 2, "name": "Bob"}]


def test_csv_output_quoting():
    proc = ok("-F", "csv", "SELECT 'a,b' AS x, 'say \"hi\"' AS y, NULL AS z, 2.5 AS w")
    assert proc.stdout.splitlines() == ['x,y,z,w', '"a,b","say ""hi""",,2.5']


def test_csv_reader_edges(tmp_path):
    p = tmp_path / "tricky.csv"
    p.write_text(
        "\ufeffid,label,note\r\n"
        "1,\"hello, world\",\"\"\r\n"
        "\r\n"
        "2,\"quote \"\"inside\"\"\",plain\r\n"
        "3,\"multi\nline\",\r\n"
        "4,,x\r\n",
        encoding="utf-8",
    )
    proc = ok("-F", "json", f"SELECT id, label, note FROM '{p}' ORDER BY id")
    data = json.loads(proc.stdout)
    assert data == [
        {"id": 1, "label": "hello, world", "note": ""},
        {"id": 2, "label": 'quote "inside"', "note": "plain"},
        {"id": 3, "label": "multi\nline", "note": None},
        {"id": 4, "label": None, "note": "x"},
    ]


def test_csv_duplicate_headers_and_bool_inference(tmp_path):
    p = tmp_path / "dup.csv"
    p.write_text("a,a,b,c\n1,2,true,x\n3,4,false,y\n")
    got, cols = rows(f"SELECT * FROM '{p}'")
    assert cols == ["a", "a_1", "b", "c"]
    assert got == [[1, 2, True, "x"], [3, 4, False, "y"]]
    got, _ = rows(f"SELECT TYPEOF(b) AS tb FROM '{p}' LIMIT 1")
    assert got == [["bool"]]


def test_csv_errors(tmp_path):
    p = tmp_path / "ragged.csv"
    p.write_text("a,b\n1,2\n34\n")
    fails(f"SELECT * FROM '{p}'", contains="expected 2 fields")
    empty = tmp_path / "empty.csv"
    empty.write_text("")
    fails(f"SELECT * FROM '{empty}'", contains="empty")
    badq = tmp_path / "badq.csv"
    badq.write_text('a,b\n1,"unterminated\n')
    fails(f"SELECT * FROM '{badq}'", contains="unterminated")


def test_parquet_selftest_reference_table():
    # A table with no rows still prints a header and row count
    proc = ok("-t", f"employees={FIX / 'employees.csv'}",
              "SELECT id, name FROM employees WHERE id < 0")
    out = proc.stdout
    assert "id" in out and "name" in out and "(0 rows)" in out


# ---------------------------------------------------------------------------
# EXPLAIN
# ---------------------------------------------------------------------------

def test_explain_plan_shapes():
    proc = ok("-t", f"employees={FIX / 'employees.csv'}", "-t", f"departments={FIX / 'departments.csv'}",
              "EXPLAIN SELECT e.dept, COUNT(*) AS n FROM employees e JOIN departments d ON e.dept = d.dept "
              "WHERE e.salary > 80000 GROUP BY e.dept HAVING COUNT(*) > 0 ORDER BY n DESC LIMIT 3")
    text = proc.stdout
    for label in ("EXPLAIN", "Limit", "Sort", "Projection", "Having", "HashAggregate", "Filter", "Join", "Scan"):
        assert label in text, f"{label} missing from plan:\n{text}"
    assert "hash inner" in text
    assert "est_rows=" in text
    assert "time=" not in text


def test_explain_analyze_reports_rows_and_time():
    proc = ok("-t", f"employees={FIX / 'employees.csv'}",
              "EXPLAIN ANALYZE SELECT dept, COUNT(*) AS n FROM employees GROUP BY dept ORDER BY dept")
    text = proc.stdout
    assert "EXPLAIN ANALYZE" in text
    assert "rows=12" in text
    assert "time=" in text
    # plan only: --explain flag does not print the result rows
    proc = ok("--explain", "-t", f"employees={FIX / 'employees.csv'}",
              "SELECT id FROM employees WHERE id = 1")
    assert "EXPLAIN" in proc.stdout and "Scan" in proc.stdout and "(1 row)" not in proc.stdout


# ---------------------------------------------------------------------------
# negative SQL tests
# ---------------------------------------------------------------------------

NEGATIVE = [
    ("syntax", "SELECT FROM WHERE", None),
    ("unterminated-string", "SELECT 'abc", "unterminated"),
    ("unknown-column", "SELECT nope FROM employees", "unknown column"),
    ("unknown-table", "SELECT * FROM missing", "unknown table"),
    ("ambiguous-column", "SELECT dept FROM employees e JOIN departments d ON e.dept = d.dept", "ambiguous"),
    ("aggregate-in-where", "SELECT id FROM employees WHERE COUNT(*) > 1", "not allowed in WHERE"),
    ("window-in-where", "SELECT id FROM employees WHERE ROW_NUMBER() OVER () = 1", "not allowed in WHERE"),
    ("not-grouped", "SELECT name, COUNT(*) FROM employees", "GROUP BY"),
    ("not-grouped-order", "SELECT dept, COUNT(*) FROM employees GROUP BY dept ORDER BY name", "GROUP BY"),
    ("nested-aggregate", "SELECT SUM(COUNT(*)) FROM employees", "nested"),
    ("unknown-function", "SELECT bogus(1)", "unknown function"),
    ("wrong-arity", "SELECT SUBSTR('abc') FROM employees", "expects"),
    ("sum-two-args", "SELECT SUM(id, 1) FROM employees", "argument"),
    ("subquery-in", "SELECT * FROM employees WHERE id IN (SELECT id FROM employees)", "subqueries"),
    ("union", "SELECT 1 UNION SELECT 2", "set operations"),
    ("limit-negative", "SELECT 1 LIMIT -1", "non-negative"),
    ("limit-string", "SELECT 1 LIMIT 'x'", "limit"),
    ("order-position", "SELECT 1 ORDER BY 5", "out of range"),
    ("group-position", "SELECT 1 GROUP BY 3", "out of range"),
    ("join-no-condition", "SELECT * FROM employees JOIN departments", "requires ON or USING"),
    ("bad-parquet-path", "SELECT * FROM read_parquet('missing.parquet')", "cannot open"),
    ("range-offset", "SELECT SUM(id) OVER (ORDER BY id RANGE BETWEEN 1 PRECEDING AND CURRENT ROW) FROM employees", "RANGE"),
    ("star-in-agg", "SELECT SUM(*) FROM employees", "'*'"),
    ("window-without-over", "SELECT ROW_NUMBER() FROM employees", "OVER"),
    ("distinct-window", "SELECT COUNT(DISTINCT id) OVER () FROM employees", "DISTINCT"),
    ("bad-json-arg", "SELECT * FROM employees WHERE id = ", "syntax"),
    ("not-an-expression", "SELECT + FROM employees", "unknown column"),
]


@pytest.mark.parametrize("name,sql,needle", NEGATIVE, ids=[n[0] for n in NEGATIVE])
def test_negative_sql(name, sql, needle):
    fails(sql, *CSV_TABLES, contains=needle)


def test_negative_exit_codes_are_sql_errors():
    proc = run("-t", f"employees={FIX / 'employees.csv'}", "SELECT nope FROM employees")
    assert proc.returncode == 1
    assert proc.stderr.startswith("cduck: error:")
    assert proc.stdout == ""


# ---------------------------------------------------------------------------
# embeddable library
# ---------------------------------------------------------------------------

def _build_embed(tmp_path, source):
    binary()  # make sure the CLI (and with it the library) is up to date
    newest = max(p.stat().st_mtime for p in (PROJECT / "src").glob("*"))
    if not LIB.exists() or LIB.stat().st_mtime < newest:
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    assert LIB.exists(), "dist/libcduck.a was not built"
    exe = tmp_path / source.replace(".c", "")
    sdk = Path(os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/lib"))
    cmd = ["cc", "-O2", "-I", str(PROJECT / "src"), str(EMBED / source), str(LIB)]
    if sdk.exists():
        cmd += ["-L", str(sdk), "-lcplus_runtime", "-lcplus_safecrt", "-lcplus_hardened"]
    cmd += ["-lm", "-o", str(exe)]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
    return exe


def test_library_embed_json(tmp_path):
    exe = _build_embed(tmp_path, "embed_demo.c")
    sql = "SELECT dept, COUNT(*) AS n, SUM(salary) AS total FROM employees GROUP BY dept ORDER BY dept"
    proc = subprocess.run([str(exe), str(FIX / "employees.csv"), sql], capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
    lib_out = json.loads(proc.stdout)
    cli = ok("-F", "json", "-t", f"employees={FIX / 'employees.csv'}", sql)
    assert lib_out == json.loads(cli.stdout)


def test_library_embed_parquet_and_errors(tmp_path):
    exe = _build_embed(tmp_path, "embed_demo.c")
    proc = subprocess.run([str(exe), str(FIX / "sales.parquet"),
                           "SELECT COUNT(*) AS n, SUM(units) AS u FROM sales"], capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
    assert json.loads(proc.stdout) == [{"n": 80, "u": 2050}]
    bad = subprocess.run([str(exe), str(FIX / "employees.csv"), "SELECT nope FROM employees"],
                         capture_output=True, text=True)
    assert bad.returncode == 1 and "unknown column" in bad.stderr


def test_library_overflow_and_version(tmp_path):
    exe = _build_embed(tmp_path, "embed_overflow.c")
    proc = subprocess.run([str(exe)], capture_output=True, text=True)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    assert "rc=-2" in proc.stdout and "version=1.0.0" in proc.stdout
