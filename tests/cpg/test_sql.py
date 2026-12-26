"""SQL behaviour tests for cpg (integration through the wire protocol)."""
import unittest

from harness import CpgServer, PgError


class SqlTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = CpgServer().start()

    @classmethod
    def tearDownClass(cls):
        cls.server.cleanup()

    def setUp(self):
        self.c = self.server.connect()
        self.c.simple("DROP TABLE IF EXISTS items")
        self.c.simple("CREATE TABLE items (id INT PRIMARY KEY, name TEXT NOT NULL, price DOUBLE PRECISION, qty INT DEFAULT 1, active BOOLEAN DEFAULT TRUE)")

    def tearDown(self):
        self.c.close()

    def test_insert_select_roundtrip(self):
        self.c.simple("INSERT INTO items (id, name, price) VALUES (1, 'apple', 1.5), (2, 'banana', 0.75), (3, 'cherry', 4.25)")
        cols, rows, tag = self.c.query("SELECT id, name, price, qty, active FROM items ORDER BY id")
        self.assertEqual(cols, ["id", "name", "price", "qty", "active"])
        self.assertEqual(rows, [
            ["1", "apple", "1.5", "1", "t"],
            ["2", "banana", "0.75", "1", "t"],
            ["3", "cherry", "4.25", "1", "t"],
        ])
        self.assertEqual(tag, "SELECT 3")

    def test_where_operators(self):
        self.c.simple("INSERT INTO items VALUES (1,'a',10,1,TRUE),(2,'b',20,2,FALSE),(3,'c',30,3,TRUE)")
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE price >= 20 ORDER BY id"), [["2"], ["3"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE id <> 2 ORDER BY id"), [["1"], ["3"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE price BETWEEN 10 AND 20 ORDER BY id"), [["1"], ["2"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE id IN (1,3) ORDER BY id"), [["1"], ["3"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE name LIKE 'a%'"), [["1"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE active = FALSE"), [["2"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE NOT (id = 1) ORDER BY id"), [["2"], ["3"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE price * qty > 50"), [["3"]])

    def test_nulls_and_three_valued_logic(self):
        self.c.simple("INSERT INTO items VALUES (1,'x',NULL,NULL,NULL)")
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE price IS NULL"), [["1"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE price IS NOT NULL"), [])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE price = 1 OR price IS NULL"), [["1"]])
        self.assertEqual(self.c.rows("SELECT id FROM items WHERE NOT (price = 1)"), [])
        self.assertEqual(self.c.rows("SELECT coalesce(price, -1), coalesce(qty, 0) FROM items"), [["-1", "0"]])

    def test_aggregates_and_group_by(self):
        self.c.simple("INSERT INTO items VALUES (1,'a',10,1,TRUE),(2,'a',20,2,TRUE),(3,'b',30,3,TRUE),(4,'b',NULL,4,TRUE)")
        rows = self.c.rows("SELECT name, count(*), count(price), sum(price), min(price), max(price), avg(price) FROM items GROUP BY name ORDER BY name")
        self.assertEqual(rows[0][0], "a")
        self.assertEqual(rows[0][1:], ["2", "2", "30.0", "10.0", "20.0", "15.0"])
        self.assertEqual(rows[1][0], "b")
        self.assertEqual(rows[1][1:4], ["2", "1", "30.0"])
        self.assertEqual(rows[1][4:], ["30.0", "30.0", "30.0"])
        self.assertEqual(self.c.rows("SELECT name FROM items GROUP BY name HAVING avg(price) > 20"), [["b"]])
        self.assertEqual(self.c.rows("SELECT count(*) FROM items WHERE name = 'zzz'"), [["0"]])
        self.assertEqual(self.c.rows("SELECT sum(price) FROM items WHERE name = 'zzz'"), [[None]])

    def test_order_by_limit_offset(self):
        self.c.simple("INSERT INTO items VALUES (1,'a',30,1,TRUE),(2,'b',10,1,TRUE),(3,'c',20,1,TRUE),(4,'d',NULL,1,TRUE)")
        self.assertEqual(self.c.rows("SELECT id FROM items ORDER BY price DESC NULLS LAST"), [["1"], ["3"], ["2"], ["4"]])
        self.assertEqual(self.c.rows("SELECT id FROM items ORDER BY price ASC NULLS FIRST"), [["4"], ["2"], ["3"], ["1"]])
        self.assertEqual(self.c.rows("SELECT id FROM items ORDER BY price ASC"), [["2"], ["3"], ["1"], ["4"]])
        self.assertEqual(self.c.rows("SELECT id FROM items ORDER BY id LIMIT 2"), [["1"], ["2"]])
        self.assertEqual(self.c.rows("SELECT id FROM items ORDER BY id LIMIT 2 OFFSET 1"), [["2"], ["3"]])
        self.assertEqual(self.c.rows("SELECT id FROM items ORDER BY id OFFSET 10"), [])
        self.assertEqual(self.c.rows("SELECT id FROM items ORDER BY 1 DESC LIMIT 1"), [["4"]])

    def test_distinct(self):
        self.c.simple("INSERT INTO items VALUES (1,'x',1,1,TRUE),(2,'x',2,1,TRUE),(3,'y',3,1,TRUE)")
        self.assertEqual(self.c.rows("SELECT DISTINCT name FROM items ORDER BY name"), [["x"], ["y"]])

    def test_update_and_delete_return_counts(self):
        self.c.simple("INSERT INTO items VALUES (1,'a',10,1,TRUE),(2,'b',20,1,TRUE),(3,'c',30,1,TRUE)")
        _, _, tag = self.c.query("UPDATE items SET price = price * 2, qty = qty + 5 WHERE id >= 2")
        self.assertEqual(tag, "UPDATE 2")
        self.assertEqual(self.c.rows("SELECT id, price, qty FROM items ORDER BY id"), [["1", "10.0", "1"], ["2", "40.0", "6"], ["3", "60.0", "6"]])
        _, _, tag = self.c.query("DELETE FROM items WHERE price > 50")
        self.assertEqual(tag, "DELETE 1")
        self.assertEqual(self.c.rows("SELECT id FROM items ORDER BY id"), [["1"], ["2"]])
        _, _, tag = self.c.query("UPDATE items SET qty = 0 WHERE id = 999")
        self.assertEqual(tag, "UPDATE 0")

    def test_joins(self):
        self.c.simple("CREATE TABLE orders (oid INT PRIMARY KEY, item_id INT, total INT)")
        self.c.simple("INSERT INTO items (id, name, price, qty) VALUES (1,'a',10,1),(2,'b',20,1)")
        self.c.simple("INSERT INTO orders VALUES (100, 1, 5), (101, 1, 7), (102, 3, 9)")
        rows = self.c.rows("SELECT i.name, o.total FROM items i JOIN orders o ON o.item_id = i.id ORDER BY o.oid")
        self.assertEqual(rows, [["a", "5"], ["a", "7"]])
        rows = self.c.rows("SELECT i.name, o.total FROM items i LEFT JOIN orders o ON o.item_id = i.id ORDER BY i.id, o.total")
        self.assertEqual(rows, [["a", "5"], ["a", "7"], ["b", None]])
        rows = self.c.rows("SELECT i.name, o.total FROM items AS i INNER JOIN orders AS o ON o.item_id = i.id WHERE o.total > 5")
        self.assertEqual(rows, [["a", "7"]])
        self.c.simple("DROP TABLE orders")

    def test_expressions_and_functions(self):
        self.assertEqual(self.c.scalar("SELECT 2 + 3 * 4"), "14")
        self.assertEqual(self.c.scalar("SELECT (2 + 3) * 4"), "20")
        self.assertEqual(self.c.scalar("SELECT 7 / 2"), "3")
        self.assertEqual(self.c.scalar("SELECT 7.0 / 2"), "3.5")
        self.assertEqual(self.c.scalar("SELECT -5 + 2"), "-3")
        self.assertEqual(self.c.scalar("SELECT lower('HeLLo')"), "hello")
        self.assertEqual(self.c.scalar("SELECT upper('HeLLo')"), "HELLO")
        self.assertEqual(self.c.scalar("SELECT length('hello')"), "5")
        self.assertEqual(self.c.scalar("SELECT 'a' || 'b' || 1"), "ab1")
        self.assertEqual(self.c.scalar("SELECT abs(-9)"), "9")
        self.assertEqual(self.c.scalar("SELECT round(3.14159, 2)"), "3.14")
        self.assertEqual(self.c.scalar("SELECT 1 = 1 AND 2 > 1"), "t")
        self.assertEqual(self.c.scalar("SELECT 1 = 2 OR NULL"), None)
        self.assertEqual(self.c.scalar("SELECT NULL IS NULL"), "t")
        self.assertEqual(self.c.scalar("SELECT 'abc' LIKE 'a_c'"), "t")
        self.assertEqual(self.c.scalar("SELECT 'abc' ILIKE 'A%'"), "t")
        self.assertEqual(self.c.scalar("SELECT concat('x', 1, 'y')"), "x1y")

    def test_large_integer_and_float(self):
        self.assertEqual(self.c.scalar("SELECT 9007199254740993"), "9007199254740993")
        self.assertEqual(self.c.scalar("SELECT 1.25 * 4"), "5.0")
        self.assertEqual(self.c.scalar("SELECT 1e3"), "1000.0")

    def test_create_table_if_not_exists_and_duplicate(self):
        self.c.simple("CREATE TABLE IF NOT EXISTS items (id INT)")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("CREATE TABLE items (id INT)")
        self.assertEqual(ctx.exception.code, "42P07")

    def test_constraints_and_coercion(self):
        self.c.simple("INSERT INTO items (id, name, price, qty, active) VALUES ('5', 'five', '1.5', '2', 'yes')")
        self.assertEqual(self.c.rows("SELECT id, price, qty, active FROM items"), [["5", "1.5", "2", "t"]])
        with self.assertRaises(PgError) as ctx:
            self.c.simple("INSERT INTO items (id, name) VALUES (5, 'dup')")
        self.assertEqual(ctx.exception.code, "23505")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("INSERT INTO items (id, name) VALUES (NULL, 'x')")
        self.assertEqual(ctx.exception.code, "23502")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("INSERT INTO items (id, name) VALUES (6, NULL)")
        self.assertEqual(ctx.exception.code, "23502")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("INSERT INTO items (id, name, price) VALUES ('abc', 'x', 1)")
        self.assertEqual(ctx.exception.code, "22P02")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("INSERT INTO items (id, name, active) VALUES (7, 'x', 'maybe')")
        self.assertEqual(ctx.exception.code, "22P02")
        # failed statements must not leave partial data
        self.assertEqual(self.c.rows("SELECT count(*) FROM items"), [["1"]])

    def test_negative_sql_errors(self):
        cases = [
            ("SELECT * FROM no_such_table", "42P01"),
            ("SELECT missing_col FROM items", "42703"),
            ("SELECT 1 / 0", "22012"),
            ("SELECT no_such_fn(1)", "42883"),
            ("SELECT count(*) FROM items WHERE count(*) > 1", "42803"),
            ("INSERT INTO items (id, name) VALUES (1)", "42601"),
            ("INSERT INTO items (id, nope) VALUES (1, 'x')", "42703"),
            ("UPDATE items SET nope = 1", "42703"),
            ("DELETE FROM nope", "42P01"),
            ("SELECT id, name FROM items WHERE id = 'not-an-int'", "22P02"),
            ("DROP TABLE nope", "42P01"),
            ("DROP INDEX nope", "42704"),
            ("SELECT * FROM items i, items i", None),
            ("CREATE INDEX idx_bad ON items (nope)", "42703"),
            ("CREATE INDEX idx_bad ON nope (id)", "42P01"),
            ("SELECT 1 FROM", "42601"),
            ("SELECT FROM", "42601"),
            ("INSERT INTO items VALUES", "42601"),
            ("UPDATE items WHERE id = 1", "42601"),
        ]
        for sql, code in cases:
            with self.subTest(sql=sql):
                with self.assertRaises(PgError) as ctx:
                    self.c.simple(sql)
                if code is not None:
                    self.assertEqual(ctx.exception.code, code)
                self.assertEqual(self.c.ready_status, "I")

    def test_truncate_and_drop(self):
        self.c.simple("INSERT INTO items VALUES (1,'a',1,1,TRUE)")
        self.c.simple("TRUNCATE TABLE items")
        self.assertEqual(self.c.rows("SELECT count(*) FROM items"), [["0"]])
        self.c.simple("INSERT INTO items VALUES (1,'a',1,1,TRUE)")
        self.c.simple("DROP TABLE items")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("SELECT * FROM items")
        self.assertEqual(ctx.exception.code, "42P01")
        self.setUp()

    def test_show_describe_show_tables(self):
        self.assertEqual(self.c.scalar("SHOW server_version"), "16.0 (cpg 1.0.0)")
        self.assertEqual(self.c.scalar("SHOW server_encoding"), "UTF8")
        self.assertEqual(self.c.scalar("SHOW transaction_isolation"), "snapshot isolation")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("SHOW no_such_setting")
        self.assertEqual(ctx.exception.code, "42704")
        cols, rows, _ = self.c.query("DESCRIBE items")
        self.assertEqual(cols, ["column", "type", "not_null", "default", "key"])
        names = [r[0] for r in rows]
        self.assertEqual(names, ["id", "name", "price", "qty", "active"])
        idrow = rows[0]
        self.assertEqual(idrow[1], "integer")
        self.assertEqual(idrow[2], "t")
        self.assertEqual(idrow[4], "PRIMARY KEY")
        self.assertEqual(rows[3][3], "1")
        tables = self.c.rows("SHOW TABLES")
        names = [r[0] for r in tables]
        self.assertIn("items", names)

    def test_index_dml_correctness(self):
        self.c.simple("CREATE TABLE books (id INT PRIMARY KEY, title TEXT, year INT)")
        self.c.simple("CREATE INDEX books_year_idx ON books (year)")
        self.c.simple("INSERT INTO books VALUES (1,'a',1999),(2,'b',2005),(3,'c',2010),(4,'d',1999)")
        self.c.simple("UPDATE books SET year = 2015 WHERE id = 2")
        self.c.simple("DELETE FROM books WHERE id = 4")
        self.assertEqual(self.c.rows("SELECT id FROM books WHERE year = 1999"), [["1"]])
        self.assertEqual(self.c.rows("SELECT id FROM books WHERE year >= 2010 ORDER BY year, id"), [["3"], ["2"]])
        self.assertEqual(self.c.rows("SELECT id FROM books WHERE year < 2000"), [["1"]])
        self.assertEqual(self.c.rows("SELECT id FROM books WHERE title = 'b'"), [["2"]])
        self.c.simple("INSERT INTO books VALUES (5, 'e', 2005)")
        self.assertEqual(self.c.rows("SELECT count(*) FROM books WHERE year = 2005"), [["1"]])
        self.c.simple("DROP INDEX books_year_idx")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("DROP INDEX books_pkey")
        self.assertEqual(ctx.exception.code, "2BP01")
        self.c.simple("DROP TABLE books")

    def test_unique_index_rejects_duplicates(self):
        self.c.simple("CREATE TABLE accounts (id INT PRIMARY KEY, email TEXT)")
        self.c.simple("CREATE UNIQUE INDEX accounts_email_idx ON accounts (email)")
        self.c.simple("INSERT INTO accounts VALUES (1, 'a@x'), (2, NULL), (3, NULL)")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("INSERT INTO accounts VALUES (4, 'a@x')")
        self.assertEqual(ctx.exception.code, "23505")
        self.c.simple("UPDATE accounts SET email = 'b@x' WHERE id = 2")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("UPDATE accounts SET email = 'b@x' WHERE id = 3")
        self.assertEqual(ctx.exception.code, "23505")
        self.c.simple("DROP TABLE accounts")

    def test_prepare_execute_deallocate(self):
        self.c.simple("INSERT INTO items VALUES (1,'a',10,1,TRUE),(2,'b',20,2,TRUE)")
        self.c.simple("PREPARE by_id (INT) AS SELECT name FROM items WHERE id = $1")
        self.assertEqual(self.c.rows("EXECUTE by_id(2)"), [["b"]])
        self.assertEqual(self.c.rows("EXECUTE by_id(1)"), [["a"]])
        self.c.simple("DEALLOCATE by_id")
        with self.assertRaises(PgError) as ctx:
            self.c.simple("EXECUTE by_id(1)")
        self.assertEqual(ctx.exception.code, "26000")

    def test_explain(self):
        rows = self.c.rows("EXPLAIN SELECT id FROM items WHERE id = 1")
        text = "\n".join(r[0] for r in rows)
        self.assertIn("Index Scan using items_pkey", text)
        rows = self.c.rows("EXPLAIN SELECT id FROM items WHERE name = 'a'")
        text = "\n".join(r[0] for r in rows)
        self.assertIn("Seq Scan", text)
        rows = self.c.rows("EXPLAIN ANALYZE SELECT id FROM items WHERE id = 1")
        self.assertTrue(any("Execution Time" in r[0] for r in rows))

    def test_set_is_accepted(self):
        for stmt in ("SET extra_float_digits = 3", "SET application_name = 'test'", "SET search_path TO public",
                     "SET SESSION datestyle = 'ISO'", "SET TRANSACTION ISOLATION LEVEL READ COMMITTED", "SET client_encoding TO 'UTF8'"):
            _, _, tag = self.c.query(stmt)
            self.assertEqual(tag, "SET")

    def test_unsupported_statements_report_sqlstate(self):
        for stmt in ("WITH x AS (SELECT 1) SELECT * FROM x", "ALTER TABLE items ADD COLUMN x INT", "COPY items TO '/tmp/x'",
                     "VACUUM", "SAVEPOINT sp", "ROLLBACK TO SAVEPOINT sp"):
            with self.subTest(stmt=stmt):
                with self.assertRaises(PgError) as ctx:
                    self.c.simple(stmt)
                self.assertIn(ctx.exception.code, ("0A000", "42601"))


if __name__ == "__main__":
    unittest.main()
