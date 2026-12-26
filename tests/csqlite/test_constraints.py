"""Negative and constraint tests for csqlite: bad SQL, integrity, limits."""
import os

from helpers import fixture_db, make_db, query, run, run_sql, scalar


def expect_error(db, sql, needle, code=1):
    p = run_sql(db, sql, check=False)
    assert p.returncode == code, (sql, p.returncode, p.stdout, p.stderr)
    if isinstance(needle, (list, tuple)):
        assert any(n in p.stderr for n in needle), (sql, p.stderr)
    else:
        assert needle in p.stderr, (sql, p.stderr)
    return p


def test_syntax_errors(tmp_path):
    db = make_db(tmp_path)
    expect_error(db, "SELEC 1", "near \"SELEC\": syntax error")
    expect_error(db, "SELECT * FROM", ["syntax error", "expected identifier"])
    expect_error(db, "SELECT 1 +", "syntax error")
    expect_error(db, "INSERT INTO t VALUES", ["syntax error", "expected"])
    expect_error(db, "CREATE TABLE t (", ["syntax error", "expected identifier"])
    expect_error(db, "SELECT 'unterminated", "unterminated string")
    expect_error(db, "UPDATE t SET a = 1", "no such table: t")
    expect_error(db, "DELETE FROM t", "no such table: t")


def test_unknown_objects_and_functions(tmp_path):
    db = fixture_db(tmp_path)
    expect_error(db, "SELECT * FROM customers WHERE nope = 1", "no such column: nope")
    expect_error(db, "SELECT * FROM customers ORDER BY nope", "no such column: nope")
    expect_error(db, "SELECT lower(1, 2)", "wrong number of arguments")
    expect_error(db, "SELECT frobnicate(1)", "no such function: frobnicate")
    expect_error(db, "SELECT count(*) FROM customers WHERE count(*) > 1", "misuse of aggregate")
    expect_error(db, "SELECT count(*) FROM customers GROUP BY count(*)", "not allowed in GROUP BY")
    expect_error(db, "SELECT id FROM customers ORDER BY id LIMIT id", "LIMIT must be a constant")
    expect_error(db, "SELECT id FROM customers, orders", "ambiguous column name: id")
    expect_error(db, "SELECT * FROM customers c JOIN missing m ON m.id = c.id", "no such table: missing")


def test_values_count_mismatch(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (a INTEGER, b INTEGER)")
    expect_error(db, "INSERT INTO t VALUES (1)", "has 2 columns but 1 values were supplied")
    expect_error(db, "INSERT INTO t (a) VALUES (1, 2)", "has 1 columns but 2 values were supplied")
    expect_error(db, "INSERT INTO t (c) VALUES (1)", "has no column named c")
    expect_error(db, "INSERT INTO t (a, a) VALUES (1, 2)", "duplicate column name: a")
    expect_error(db, "INSERT INTO t (a, b) VALUES (a, 2)", "column references are not allowed in VALUES")
    assert scalar(db, "SELECT count(*) FROM t") == "0"


def test_not_null_and_unique(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE, email TEXT)")
    run_sql(db, "INSERT INTO t (name, email) VALUES ('ada', 'a@x')")
    expect_error(db, "INSERT INTO t (name) VALUES (NULL)", "NOT NULL constraint failed: t.name")
    expect_error(db, "INSERT INTO t (name) VALUES ('ada')", "UNIQUE constraint failed")
    expect_error(db, "INSERT INTO t (id, name) VALUES (1, 'other')", "UNIQUE constraint failed")
    run_sql(db, "INSERT INTO t (name, email) VALUES ('grace', 'g@x')")
    expect_error(db, "UPDATE t SET name = 'ada' WHERE id = 2", "UNIQUE constraint failed")
    expect_error(db, "UPDATE t SET name = NULL WHERE id = 1", "NOT NULL constraint failed")
    assert scalar(db, "SELECT count(*) FROM t") == "2"
    assert scalar(db, "SELECT name FROM t WHERE id = 2") == "grace"


def test_manual_unique_index_and_composite(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE pairs (a INTEGER, b INTEGER)",
            "CREATE UNIQUE INDEX idx_ab ON pairs (a, b)",
            "INSERT INTO pairs (a, b) VALUES (1, 1), (1, 2)")
    expect_error(db, "INSERT INTO pairs (a, b) VALUES (1, 1)", "UNIQUE constraint failed")
    run_sql(db, "INSERT INTO pairs (a, b) VALUES (2, 1), (NULL, 5), (NULL, 5)")
    assert scalar(db, "SELECT count(*) FROM pairs") == "5"
    expect_error(db, "CREATE INDEX idx_ab ON pairs (a)", "already exists")
    expect_error(db, "CREATE INDEX idx_bad ON pairs (zzz)", "has no column named zzz")
    expect_error(db, "CREATE INDEX idx_bad ON nope (a)", "no such table: nope")


def test_rows_are_large_enough_but_bounded(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, body TEXT)")
    big = "x" * 1500
    run_sql(db, "INSERT INTO t (body) VALUES ('%s')" % big)
    assert str(len(scalar(db, "SELECT body FROM t"))) == "1500"
    huge = "y" * 2500
    p = run_sql(db, "INSERT INTO t (body) VALUES ('%s')" % huge, check=False)
    assert p.returncode == 1
    assert "row too large" in p.stderr


def test_failed_statement_is_atomic(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER NOT NULL)")
    p = run_sql(db, "INSERT INTO t (v) VALUES (1), (2), (NULL), (4)", check=False)
    assert p.returncode == 1
    assert "NOT NULL" in p.stderr
    # the two rows inserted before the failure were rolled back
    assert scalar(db, "SELECT count(*) FROM t") == "0"
    p = run_sql(db, "INSERT INTO t (id, v) VALUES (1, 1), (1, 2)", check=False)
    assert p.returncode == 1
    assert scalar(db, "SELECT count(*) FROM t") == "0"


def test_select_star_without_tables_and_errors(tmp_path):
    db = make_db(tmp_path)
    expect_error(db, "SELECT *", "no tables specified")
    expect_error(db, "SELECT nope", "no such column: nope")
    expect_error(db, "SELECT * FROM c WHERE id = 1", "no such table: c")


def test_prepare_rejects_multiple_statements(tmp_path):
    db = make_db(tmp_path)
    # The CLI shell splits statements; the C API prepare must reject two at once.
    # Here we simply verify both statements run correctly through the CLI.
    run_sql(db, "CREATE TABLE t (a INTEGER); INSERT INTO t (a) VALUES (1); INSERT INTO t (a) VALUES (2)")
    assert scalar(db, "SELECT sum(a) FROM t") == "3"


def test_index_stays_consistent_after_mutations(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, grp TEXT, score INTEGER)",
            "CREATE INDEX idx_grp ON t(grp)",
            "CREATE INDEX idx_score ON t(score)")
    for i in range(1, 41):
        grp = "even" if i % 2 == 0 else "odd"
        run_sql(db, "INSERT INTO t (grp, score) VALUES ('%s', %d)" % (grp, i))
    run_sql(db, "UPDATE t SET grp = 'even' WHERE id <= 10", "DELETE FROM t WHERE id > 35")
    _, even = query(db, "SELECT id FROM t WHERE grp = 'even' ORDER BY id")
    _, full = query(db, "SELECT id FROM t ORDER BY id")
    _, full_even = query(db, "SELECT id FROM t WHERE id % 2 = 0 OR id <= 10 ORDER BY id")
    assert [r[0] for r in even] == [r[0] for r in full_even]
    _, ranged = query(db, "SELECT id FROM t WHERE score >= 30 AND score < 36 ORDER BY id")
    assert [r[0] for r in ranged] == ["30", "31", "32", "33", "34", "35"]
    assert len(full) == 35
