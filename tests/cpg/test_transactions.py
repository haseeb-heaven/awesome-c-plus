"""MVCC transaction tests: commit/rollback, snapshot isolation, conflicts."""
import threading
import unittest

from harness import CpgServer, PgError


class TransactionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = CpgServer().start()

    @classmethod
    def tearDownClass(cls):
        cls.server.cleanup()

    def setUp(self):
        self.a = self.server.connect()
        self.b = self.server.connect()
        self.a.simple("DROP TABLE IF EXISTS acct")
        self.a.simple("CREATE TABLE acct (id INT PRIMARY KEY, balance INT NOT NULL)")

    def tearDown(self):
        for c in (self.a, self.b):
            try:
                if c.ready_status != "I":
                    c.simple("ROLLBACK")
                c.close()
            except Exception:
                pass

    def test_rollback_undoes_multiple_statements(self):
        self.a.simple("INSERT INTO acct VALUES (1, 100)")
        self.a.simple("BEGIN")
        self.a.simple("INSERT INTO acct VALUES (2, 200)")
        self.a.simple("UPDATE acct SET balance = 999 WHERE id = 1")
        self.assertEqual(self.a.rows("SELECT balance FROM acct WHERE id = 1"), [["999"]])
        self.a.simple("ROLLBACK")
        self.assertEqual(self.a.rows("SELECT id, balance FROM acct ORDER BY id"), [["1", "100"]])
        self.assertEqual(self.a.ready_status, "I")

    def test_commit_persists_across_connections(self):
        self.a.simple("INSERT INTO acct VALUES (1, 100)")
        self.a.simple("BEGIN")
        self.a.simple("UPDATE acct SET balance = 150 WHERE id = 1")
        self.a.simple("COMMIT")
        self.assertEqual(self.b.rows("SELECT balance FROM acct WHERE id = 1"), [["150"]])

    def test_uncommitted_invisible_to_others(self):
        self.a.simple("INSERT INTO acct VALUES (1, 100)")
        self.a.simple("BEGIN")
        self.a.simple("INSERT INTO acct VALUES (2, 200)")
        self.assertEqual(self.b.rows("SELECT count(*) FROM acct"), [["1"]])
        self.a.simple("COMMIT")
        self.assertEqual(self.b.rows("SELECT count(*) FROM acct"), [["2"]])

    def test_snapshot_isolation_repeatable_read(self):
        self.a.simple("INSERT INTO acct VALUES (1, 100)")
        self.b.simple("BEGIN")
        self.assertEqual(self.b.rows("SELECT balance FROM acct WHERE id = 1"), [["100"]])
        self.a.simple("UPDATE acct SET balance = 500 WHERE id = 1")
        self.a.simple("INSERT INTO acct VALUES (2, 7)")
        # b still sees its snapshot
        self.assertEqual(self.b.rows("SELECT balance FROM acct WHERE id = 1"), [["100"]])
        self.assertEqual(self.b.rows("SELECT count(*) FROM acct"), [["1"]])
        self.b.simple("COMMIT")
        self.assertEqual(self.b.rows("SELECT balance FROM acct WHERE id = 1"), [["500"]])
        self.assertEqual(self.b.rows("SELECT count(*) FROM acct"), [["2"]])

    def test_read_your_own_writes(self):
        self.a.simple("BEGIN")
        self.a.simple("INSERT INTO acct VALUES (1, 10)")
        self.assertEqual(self.a.rows("SELECT balance FROM acct WHERE id = 1"), [["10"]])
        self.a.simple("UPDATE acct SET balance = 20 WHERE id = 1")
        self.assertEqual(self.a.rows("SELECT balance FROM acct WHERE id = 1"), [["20"]])
        self.a.simple("DELETE FROM acct WHERE id = 1")
        self.assertEqual(self.a.rows("SELECT count(*) FROM acct"), [["0"]])
        self.a.simple("ROLLBACK")

    def test_first_updater_wins_conflict(self):
        self.a.simple("INSERT INTO acct VALUES (1, 100)")
        self.a.simple("BEGIN")
        self.b.simple("BEGIN")
        self.a.simple("UPDATE acct SET balance = 110 WHERE id = 1")
        with self.assertRaises(PgError) as ctx:
            self.b.simple("UPDATE acct SET balance = 120 WHERE id = 1")
        self.assertEqual(ctx.exception.code, "40001")
        self.assertEqual(self.b.ready_status, "E")
        self.a.simple("COMMIT")
        # b's transaction is aborted until rollback
        with self.assertRaises(PgError) as ctx:
            self.b.simple("SELECT * FROM acct")
        self.assertEqual(ctx.exception.code, "25P02")
        self.b.simple("ROLLBACK")
        self.assertEqual(self.b.rows("SELECT balance FROM acct WHERE id = 1"), [["110"]])

    def test_delete_conflict(self):
        self.a.simple("INSERT INTO acct VALUES (1, 100)")
        self.a.simple("BEGIN")
        self.b.simple("BEGIN")
        self.a.simple("DELETE FROM acct WHERE id = 1")
        with self.assertRaises(PgError) as ctx:
            self.b.simple("DELETE FROM acct WHERE id = 1")
        self.assertEqual(ctx.exception.code, "40001")
        self.a.simple("COMMIT")
        self.b.simple("ROLLBACK")
        self.assertEqual(self.a.rows("SELECT count(*) FROM acct"), [["0"]])

    def test_inserts_do_not_conflict(self):
        self.a.simple("BEGIN")
        self.b.simple("BEGIN")
        self.a.simple("INSERT INTO acct VALUES (1, 10)")
        self.b.simple("INSERT INTO acct VALUES (2, 20)")
        self.a.simple("COMMIT")
        self.b.simple("COMMIT")
        self.assertEqual(self.a.rows("SELECT count(*) FROM acct"), [["2"]])

    def test_aborted_transaction_behaviour(self):
        self.a.simple("BEGIN")
        with self.assertRaises(PgError):
            self.a.simple("INSERT INTO acct VALUES (1, 1), (1, 2)")
        self.assertEqual(self.a.ready_status, "E")
        with self.assertRaises(PgError) as ctx:
            self.a.simple("SELECT 1")
        self.assertEqual(ctx.exception.code, "25P02")
        # COMMIT on an aborted transaction acts as ROLLBACK
        _, _, tag = self.a.query("COMMIT")
        self.assertEqual(tag, "ROLLBACK")
        self.assertEqual(self.a.rows("SELECT count(*) FROM acct"), [["0"]])

    def test_autocommit_after_statement_error(self):
        with self.assertRaises(PgError):
            self.a.simple("INSERT INTO acct VALUES (1, 1), (1, 2)")
        self.assertEqual(self.a.rows("SELECT count(*) FROM acct"), [["0"]])
        self.a.simple("INSERT INTO acct VALUES (1, 1)")
        self.assertEqual(self.a.rows("SELECT count(*) FROM acct"), [["1"]])

    def test_ddl_inside_transaction_rejected(self):
        self.a.simple("BEGIN")
        with self.assertRaises(PgError) as ctx:
            self.a.simple("CREATE TABLE nope (id INT)")
        self.assertEqual(ctx.exception.code, "25001")
        self.a.simple("ROLLBACK")
        with self.assertRaises(PgError):
            self.a.simple("SELECT * FROM nope")

    def test_disconnect_rolls_back_open_transaction(self):
        c = self.server.connect()
        c.simple("BEGIN")
        c.simple("INSERT INTO acct VALUES (10, 10)")
        c.close()
        import time
        time.sleep(0.2)
        self.assertEqual(self.b.rows("SELECT count(*) FROM acct WHERE id = 10"), [["0"]])

    def test_unique_constraint_across_concurrent_transactions(self):
        self.a.simple("BEGIN")
        self.b.simple("BEGIN")
        self.a.simple("INSERT INTO acct VALUES (7, 1)")
        with self.assertRaises(PgError) as ctx:
            self.b.simple("INSERT INTO acct VALUES (7, 2)")
        self.assertEqual(ctx.exception.code, "23505")
        self.b.simple("ROLLBACK")
        self.a.simple("COMMIT")
        self.assertEqual(self.a.rows("SELECT count(*) FROM acct WHERE id = 7"), [["1"]])

    def test_explicit_begin_twice_is_noop(self):
        self.a.simple("BEGIN")
        self.a.simple("INSERT INTO acct VALUES (1, 1)")
        _, _, tag = self.a.query("BEGIN")
        self.assertEqual(tag, "BEGIN")
        self.a.simple("COMMIT")
        self.assertEqual(self.a.rows("SELECT count(*) FROM acct"), [["1"]])

    def test_commit_without_begin(self):
        _, _, tag = self.a.query("COMMIT")
        self.assertEqual(tag, "COMMIT")
        _, _, tag = self.a.query("ROLLBACK")
        self.assertEqual(tag, "ROLLBACK")


if __name__ == "__main__":
    unittest.main()
