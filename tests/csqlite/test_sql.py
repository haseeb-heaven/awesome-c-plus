"""SQL feature tests for csqlite: DDL, DML, expressions, aggregates, joins."""
import json

from helpers import fixture_db, json_rows, make_db, query, run_sql, scalar


def rows(db, sql):
    _, r = query(db, sql)
    return r


def test_literals_and_arithmetic(tmp_path):
    db = make_db(tmp_path)
    _, r = query(db, "SELECT 1 + 2 * 3 AS x, 7 / 2 AS d, 7 % 3 AS m, 1 / 0 AS z, -5 AS neg, 2.5 * 2 AS f")
    assert r == [["7", "3", "1", "", "-5", "5"]]
    _, r = query(db, "SELECT 'it''s' AS s, 'a' || 'b' || 'c' AS c, (10 - 4) * 3 AS p")
    assert r == [["it's", "abc", "18"]]


def test_where_comparison_and_logic(tmp_path):
    db = fixture_db(tmp_path)
    _, r = query(db, "SELECT name FROM customers WHERE city = 'London' AND (tier = 'gold' OR tier IS NULL) ORDER BY name")
    assert [x[0] for x in r] == ["Ada", "Ken"]
    _, r = query(db, "SELECT count(*) FROM orders WHERE amount >= 40.25 AND amount < 120.5")
    assert r == [["4"]]


def test_like_in_between_null(tmp_path):
    db = fixture_db(tmp_path)
    _, r = query(db, "SELECT name FROM customers WHERE name LIKE 'm%' ORDER BY name")
    assert [x[0] for x in r] == ["Margaret"]
    _, r = query(db, "SELECT name FROM customers WHERE name LIKE 'm%g%'")
    assert [x[0] for x in r] == ["Margaret"]
    _, r = query(db, "SELECT name FROM customers WHERE name NOT LIKE '%a%' ORDER BY name")
    assert [x[0] for x in r] == ["Ken", "Linus"]
    _, r = query(db, "SELECT count(*) FROM customers WHERE tier IN ('gold', 'silver')")
    assert r == [["3"]]
    _, r = query(db, "SELECT count(*) FROM customers WHERE tier NOT IN ('gold', NULL)")
    assert r == [["0"]]  # NOT IN with NULL yields NULL for every row
    _, r = query(db, "SELECT title FROM products WHERE price BETWEEN 9.5 AND 59.0 ORDER BY price")
    assert [x[0] for x in r] == ["Cable", "Mouse", "Keyboard"]
    _, r = query(db, "SELECT count(*) FROM customers WHERE city IS NOT NULL AND tier IS NULL")
    assert r == [["1"]]
    _, r = query(db, "SELECT count(*) FROM customers WHERE tier IS NULL OR city = 'Helsinki'")
    assert r == [["2"]]


def test_scalar_functions(tmp_path):
    db = make_db(tmp_path)
    _, r = query(db, "SELECT upper('abc'), lower('ABC'), length('hello'), abs(-7), abs(-2.5)")
    assert r == [["ABC", "abc", "5", "7", "2.5"]]
    _, r = query(db, "SELECT coalesce(NULL, NULL, 'x'), ifnull(NULL, 5), typeof(1), typeof(1.5), typeof('a'), typeof(NULL)")
    assert r == [["x", "5", "integer", "real", "text", "null"]]
    _, r = query(db, "SELECT round(2.345, 2), round(2.5), substr('abcdef', 2, 3), substr('abcdef', -2), trim('  hi  '), ltrim('xxhi', 'x')")
    assert r == [["2.35", "3", "bcd", "ef", "hi", "hi"]]
    _, r = query(db, "SELECT cast('42' AS INTEGER) + 1, cast(7 AS TEXT) || '!', cast('3.5' AS REAL) * 2")
    assert r == [["43", "7!", "7"]]
    _, r = query(db, "SELECT CASE WHEN 1 = 2 THEN 'no' WHEN 2 > 1 THEN 'yes' ELSE 'other' END AS c, "
                     "CASE 3 WHEN 1 THEN 'one' WHEN 3 THEN 'three' END AS d")
    assert r == [["yes", "three"]]


def test_aggregates_group_having(tmp_path):
    db = fixture_db(tmp_path)
    _, r = query(db, "SELECT count(*), count(tier), count(DISTINCT tier), min(id), max(id) FROM customers")
    assert r == [["5", "4", "3", "1", "5"]]
    _, r = query(db, "SELECT status, count(*) AS n, sum(amount) AS total FROM orders GROUP BY status ORDER BY n DESC")
    assert r == [["open", "5", "225.75"], ["shipped", "3", "470.49"], ["cancelled", "1", "15"]]
    _, r = query(db, "SELECT city, count(*) AS n FROM customers GROUP BY city HAVING count(*) > 1 ORDER BY city")
    assert r == [["London", "2"], ["New York", "2"]]
    _, r = query(db, "SELECT customer_id, avg(amount) AS a FROM orders GROUP BY customer_id ORDER BY customer_id")
    assert [x[0] for x in r] == ["1", "2", "3", "4"]
    assert abs(float(r[0][1]) - (120.5 + 80.0 + 33.0) / 3) < 1e-9
    _, r = query(db, "SELECT count(*) FROM orders WHERE status = 'nope' GROUP BY status")
    assert r == []  # no group for an empty input
    _, r = query(db, "SELECT count(*), sum(amount), avg(amount), min(amount), max(amount) FROM orders WHERE status = 'nope'")
    assert r == [["0", "", "", "", ""]]
    _, r = query(db, "SELECT tier, count(*) FROM customers GROUP BY tier ORDER BY tier")
    assert r[0] == ["", "1"]  # NULL group sorts first


def test_order_by_limit_distinct(tmp_path):
    db = fixture_db(tmp_path)
    _, r = query(db, "SELECT id, amount FROM orders ORDER BY amount DESC, id ASC LIMIT 3")
    assert r == [["3", "250"], ["1", "120.5"], ["7", "99.99"]]
    _, r = query(db, "SELECT id FROM orders ORDER BY id LIMIT 2 OFFSET 3")
    assert r == [["4"], ["5"]]
    _, r = query(db, "SELECT DISTINCT status FROM orders ORDER BY status")
    assert r == [["cancelled"], ["open"], ["shipped"]]
    _, r = query(db, "SELECT name, tier FROM customers ORDER BY tier, name LIMIT 2")
    # NULL tier sorts before text
    assert r == [["Ken", ""], ["Linus", "basic"]]


def test_joins(tmp_path):
    db = fixture_db(tmp_path)
    _, r = query(db, "SELECT c.name, o.amount FROM customers c JOIN orders o ON o.customer_id = c.id "
                     "WHERE c.id = 2 ORDER BY o.amount")
    assert r == [["Grace", "40.25"], ["Grace", "250"]]
    _, r = query(db, "SELECT count(*) FROM customers c LEFT JOIN orders o ON o.customer_id = c.id")
    assert r == [["10"]]
    _, r = query(db, "SELECT c.name, o.id FROM customers c LEFT JOIN orders o ON o.customer_id = c.id "
                     "WHERE o.id IS NULL")
    assert r == [["Ken", ""]]
    _, r = query(db, "SELECT count(*) FROM customers CROSS JOIN orders")
    assert r == [["45"]]
    _, r = query(db, "SELECT c.name, count(*) AS n FROM customers c JOIN orders o ON o.customer_id = c.id "
                     "GROUP BY c.name ORDER BY n DESC, c.name LIMIT 2")
    assert r == [["Ada", "3"], ["Grace", "2"]]
    _, r = query(db, "SELECT customers.name, orders.status FROM customers, orders "
                     "WHERE customers.id = orders.customer_id AND orders.id = 1")
    assert r == [["Ada", "shipped"]]


def test_affinity_and_defaults(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, n INTEGER, r REAL, s TEXT, d INTEGER DEFAULT 5)",
            "INSERT INTO t (n, r, s) VALUES ('42', '3.5', 99)")
    _, r = query(db, "SELECT n, typeof(n), r, typeof(r), s, typeof(s), d FROM t")
    assert r == [["42", "integer", "3.5", "real", "99", "text", "5"]]
    _, r = query(db, "SELECT count(*) FROM t WHERE n = 42")
    assert r == [["1"]]
    _, r = query(db, "SELECT count(*) FROM t WHERE s = '99'")
    assert r == [["1"]]


def test_primary_key_rowid_and_persistence(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, label TEXT NOT NULL)",
            "INSERT INTO items (label) VALUES ('a'), ('b')",
            "INSERT INTO items (id, label) VALUES (50, 'c')")
    _, r = query(db, "SELECT id, label, rowid FROM items ORDER BY id")
    assert r == [["1", "a", "1"], ["2", "b", "2"], ["50", "c", "50"]]
    run_sql(db, "INSERT INTO items (label) VALUES ('d')")
    assert scalar(db, "SELECT id FROM items WHERE label = 'd'") == "51"
    assert scalar(db, "SELECT label FROM items WHERE rowid = 50") == "c"
    # A fresh process sees everything committed.
    _, r = query(db, "SELECT count(*) FROM items")
    assert r == [["4"]]


def test_text_primary_key_unique(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE codes (code TEXT PRIMARY KEY, note TEXT)",
            "INSERT INTO codes (code, note) VALUES ('A', 'first')")
    p = run_sql(db, "INSERT INTO codes (code, note) VALUES ('A', 'dup')", check=False)
    assert p.returncode == 1
    assert "UNIQUE constraint failed" in p.stderr
    assert scalar(db, "SELECT count(*) FROM codes") == "1"


def test_update_primary_key_and_delete(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v TEXT)",
            "INSERT INTO t (v) VALUES ('a'), ('b'), ('c')",
            "UPDATE t SET id = 9, v = upper(v) WHERE v = 'b'",
            "DELETE FROM t WHERE v = 'c'")
    _, r = query(db, "SELECT id, v FROM t ORDER BY id")
    assert r == [["1", "a"], ["9", "B"]]


def test_create_drop_index_table_if_exists(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (a INTEGER, b TEXT)",
            "CREATE INDEX idx_a ON t(a)",
            "CREATE INDEX IF NOT EXISTS idx_a ON t(a)",
            "CREATE TABLE IF NOT EXISTS t (a INTEGER)")
    p = run_sql(db, "CREATE TABLE t (a INTEGER)", check=False)
    assert p.returncode == 1 and "already exists" in p.stderr
    run_sql(db, "DROP INDEX idx_a", "DROP INDEX IF EXISTS idx_a", "DROP TABLE t", "DROP TABLE IF EXISTS t")
    p = run_sql(db, "SELECT * FROM t", check=False)
    assert p.returncode == 1 and "no such table" in p.stderr


def test_explain_query_plan_and_index_scans(tmp_path):
    db = fixture_db(tmp_path)
    p = run_sql(db, "EXPLAIN QUERY PLAN SELECT * FROM orders WHERE status = 'open'")
    assert "USING INDEX idx_orders_status" in p.stdout
    # index scan path must return the same rows as a full scan
    by_index = rows(db, "SELECT id FROM orders WHERE status = 'open' ORDER BY id")
    assert by_index == [["2"], ["4"], ["6"], ["8"], ["9"]]
    ranged = rows(db, "SELECT id FROM orders WHERE amount > 100 ORDER BY id")
    assert ranged == [["1"], ["3"]]
    # joining on an indexed column uses an index for the inner table
    p = run_sql(db, "EXPLAIN QUERY PLAN SELECT * FROM customers c JOIN orders o ON o.customer_id = c.id")
    assert "USING INDEX idx_orders_customer" in p.stdout
    assert scalar(db, "SELECT count(*) FROM customers c JOIN orders o ON o.customer_id = c.id") == "9"


def test_pragmas_and_select_without_from(tmp_path):
    db = make_db(tmp_path)
    assert scalar(db, "PRAGMA journal_mode") == "delete"
    assert scalar(db, "PRAGMA page_size") == "4096"
    p = run_sql(db, "PRAGMA synchronous = OFF", check=True)
    assert p.stdout == ""
    assert scalar(db, "SELECT 6 * 7") == "42"


def test_expression_column_names_and_aliases(tmp_path):
    db = fixture_db(tmp_path)
    header, _ = query(db, "SELECT id AS ident, amount * 2 FROM orders WHERE id = 1")
    assert header == ["ident", "amount * 2"]
    header, _ = query(db, "SELECT c.* FROM customers c WHERE c.id = 1")
    assert header == ["id", "name", "city", "tier"]
