"""End-to-end CLI tests for csqlite: flags, output formats, dot commands, files."""
import json
import os
import subprocess

from helpers import BIN, FIXTURES, ensure_built, fixture_db, json_rows, make_db, query, run, run_sql, scalar


def test_version_and_help():
    p = run(["--version"])
    assert p.returncode == 0
    assert p.stdout.strip() == "csqlite 0.1.0"
    p = run(["--help"])
    assert p.returncode == 0
    for needle in ["Usage: csqlite", "--selftest", ".dbinfo", "EXPLAIN QUERY PLAN"]:
        assert needle in p.stdout


def test_selftest_passes():
    p = run(["--selftest"])
    assert p.returncode == 0, p.stdout + p.stderr
    assert "selftest:" in p.stdout
    assert "0 failed" in p.stdout


def test_usage_errors():
    p = run([])
    assert p.returncode == 2
    assert "no database file" in p.stderr
    p = run(["--bogus-flag", "x.db"])
    assert p.returncode == 2
    assert "unknown option" in p.stderr


def test_database_file_created_with_magic(tmp_path):
    db = make_db(tmp_path)
    run([db, "-c", "CREATE TABLE t (a INTEGER); INSERT INTO t (a) VALUES (7)"], check=True)
    data = open(db, "rb").read(16)
    assert data[:8] == b"CSQLITE1"
    assert os.path.getsize(db) % 4096 == 0
    assert scalar(db, "SELECT a FROM t") == "7"


def test_table_output(tmp_path):
    db = make_db(tmp_path)
    p = run([db, "-c", "CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT)",
             "-c", "INSERT INTO t (name) VALUES ('Ada'), ('Linus')",
             "-c", "SELECT * FROM t ORDER BY id", "--mode", "table"])
    assert p.returncode == 0
    expected = [
        "+----+-------+",
        "| id | name  |",
        "+----+-------+",
        "| 1  | Ada   |",
        "| 2  | Linus |",
        "+----+-------+",
    ]
    assert p.stdout.splitlines() == expected


def test_output_modes(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, s TEXT)", "INSERT INTO t (s) VALUES ('a,b'), ('say \"hi\"')")
    csv_out = run_sql(db, "SELECT id, s FROM t ORDER BY id", mode="csv").stdout
    assert csv_out == 'id,s\n1,"a,b"\n2,"say ""hi"""\n'
    list_out = run_sql(db, "SELECT id, s FROM t ORDER BY id", mode="list",
                       extra=["--header", "--separator", "::"]).stdout
    assert list_out == "id::s\n1::a,b\n2::say \"hi\"\n"
    json_out = json.loads(run_sql(db, "SELECT id, s FROM t ORDER BY id", mode="json").stdout)
    assert json_out == [{"id": 1, "s": "a,b"}, {"id": 2, "s": "say \"hi\""}]
    line_out = run_sql(db, "SELECT id, s FROM t WHERE id = 1", mode="line").stdout
    assert line_out == "id = 1\ns = a,b\n"


def test_null_value_modes(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (a INTEGER, b TEXT)", "INSERT INTO t (a, b) VALUES (1, NULL)")
    assert run_sql(db, "SELECT a, b FROM t", mode="csv").stdout == "a,b\n1,\n"
    assert run_sql(db, "SELECT a, b FROM t", mode="list", extra=["--nullvalue", "NULL"]).stdout == "1|NULL\n"
    assert json.loads(run_sql(db, "SELECT a, b FROM t", mode="json").stdout) == [{"a": 1, "b": None}]


def test_stdin_script(tmp_path):
    db = make_db(tmp_path)
    script = "CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER);\nINSERT INTO t (v) VALUES (10), (20);\nSELECT sum(v) FROM t;\n"
    p = run([db, "--mode", "csv"], stdin=script)
    assert p.returncode == 0, p.stderr
    assert p.stdout == "sum(v)\n30\n"


def test_command_file(tmp_path):
    db = make_db(tmp_path)
    f = tmp_path / "script.sql"
    f.write_text("CREATE TABLE t (x INTEGER);\nINSERT INTO t (x) VALUES (1), (2), (3);\nSELECT count(*) FROM t;\n")
    p = run([db, "-f", str(f), "--mode", "csv"])
    assert p.returncode == 0, p.stderr
    assert p.stdout == "count(*)\n3\n"
    assert scalar(db, "SELECT sum(x) FROM t") == "6"


def test_incorrect_sql_exit_code(tmp_path):
    db = make_db(tmp_path)
    p = run_sql(db, "SELECT * FROM missing", check=False)
    assert p.returncode == 1
    assert "Error: no such table: missing" in p.stderr


def test_readonly_mode(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (a INTEGER)", "INSERT INTO t (a) VALUES (5)")
    p = run([db, "--readonly", "-c", "SELECT a FROM t", "--mode", "csv"])
    assert p.returncode == 0
    assert p.stdout == "a\n5\n"
    p = run([db, "--readonly", "-c", "INSERT INTO t (a) VALUES (6)"])
    assert p.returncode == 1
    assert "readonly" in p.stderr
    assert scalar(db, "SELECT count(*) FROM t") == "1"
    p = run([str(tmp_path / "nope.db"), "--readonly", "-c", "SELECT * FROM t"])
    assert p.returncode == 1


def test_stats_flag(tmp_path):
    db = make_db(tmp_path)
    p = run([db, "-c", "CREATE TABLE t (a INTEGER)", "-c", "INSERT INTO t (a) VALUES (1), (2)", "--stats"])
    assert p.returncode == 0
    assert "Time:" in p.stderr and "changes: 2" in p.stderr


def test_dot_tables_schema_indexes_dbinfo(tmp_path):
    db = fixture_db(tmp_path)
    p = run([db, "-c", ".tables"])
    assert p.returncode == 0
    assert p.stdout.split() == ["customers", "orders", "products"]
    p = run([db, "-c", ".schema customers"])
    assert "CREATE TABLE customers" in p.stdout
    assert "id INTEGER PRIMARY KEY" in p.stdout
    assert "tier TEXT DEFAULT 'basic'" in p.stdout
    p = run([db, "-c", ".indexes orders"])
    assert p.stdout.split() == ["idx_orders_customer", "idx_orders_status"]
    p = run([db, "-c", ".dbinfo"])
    info = dict(line.split(": ", 1) for line in p.stdout.strip().splitlines())
    assert info["page_size"] == "4096"
    assert int(info["page_count"]) >= 4
    assert info["tables"] == "3"
    assert info["indexes"] == "4"  # 3 explicit indexes + 1 auto index for the TEXT primary key
    assert int(info["file_size"]) == int(info["page_count"]) * 4096


def test_dot_dump_roundtrip(tmp_path):
    src = fixture_db(tmp_path, "src.db")
    dump = run([src, "-c", ".dump"]).stdout
    assert "CREATE TABLE customers" in dump
    assert "INSERT INTO orders" in dump
    dst = make_db(tmp_path, "dst.db")
    p = run([dst, "--mode", "csv"], stdin=dump)
    assert p.returncode == 0, p.stderr
    assert scalar(dst, "SELECT count(*) FROM customers") == "5"
    assert scalar(dst, "SELECT count(*) FROM orders") == "9"
    assert scalar(src, "SELECT sum(amount) FROM orders") == scalar(dst, "SELECT sum(amount) FROM orders")
    assert scalar(src, "SELECT count(*) FROM customers WHERE tier IS NULL") == "1"
    assert scalar(dst, "SELECT count(*) FROM customers WHERE tier IS NULL") == "1"


def test_dot_read_mode_headers(tmp_path):
    db = make_db(tmp_path)
    f = tmp_path / "part.sql"
    f.write_text("CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT); INSERT INTO t (name) VALUES ('x'), ('y');")
    p = run([db, "-c", ".read %s" % f, "-c", ".headers on", "-c", ".mode list",
             "-c", ".separator ;", "-c", "SELECT * FROM t ORDER BY id"])
    assert p.returncode == 0, p.stderr
    assert p.stdout == "id;name\n1;x\n2;y\n"
    p = run([db, "-c", ".notacommand"])
    assert "unknown command" in p.stderr
    p = run([db, "-c", ".read /nonexistent/file.sql"])
    assert "cannot open" in p.stderr


def test_explain_query_plan_uses_index(tmp_path):
    db = fixture_db(tmp_path)
    p = run_sql(db, "EXPLAIN QUERY PLAN SELECT * FROM orders WHERE customer_id = 1", mode="csv")
    assert "SEARCH orders USING INDEX idx_orders_customer" in p.stdout
    p = run_sql(db, "EXPLAIN QUERY PLAN SELECT * FROM orders WHERE amount = 10", mode="csv")
    assert "SCAN orders" in p.stdout


def test_pipe_bail_and_no_bail(tmp_path):
    db = make_db(tmp_path)
    script = "INSERT INTO nope VALUES (1);\nSELECT 1;\n"
    p = run([db, "--mode", "csv"], stdin=script)
    assert p.returncode == 1
    assert "no such table" in p.stderr
    p = run([db, "--mode", "csv", "--no-bail"], stdin=script)
    assert p.returncode == 1
    assert p.stdout == "1\n1\n"
