"""Persistence, WAL recovery, checkpointing and crash-durability tests."""
import os
import shutil
import tempfile
import time
import unittest

from harness import CpgServer, PgClient, PgError, ensure_built, run_cli


class PersistenceTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="cpg-persist-")

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_data_survives_normal_restart(self):
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        c.simple("CREATE TABLE notes (id INT PRIMARY KEY, body TEXT, tag TEXT)")
        c.simple("CREATE INDEX notes_tag_idx ON notes (tag)")
        for i in range(50):
            c.simple("INSERT INTO notes VALUES (%d, 'note %d', 't%d')" % (i, i, i % 5))
        c.simple("UPDATE notes SET body = 'edited' WHERE id = 7")
        c.simple("DELETE FROM notes WHERE id = 9")
        c.close()
        srv.stop()

        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        self.assertEqual(c.rows("SELECT count(*) FROM notes"), [["49"]])
        self.assertEqual(c.rows("SELECT body FROM notes WHERE id = 7"), [["edited"]])
        self.assertEqual(c.rows("SELECT count(*) FROM notes WHERE id = 9"), [["0"]])
        self.assertEqual(c.rows("SELECT id FROM notes WHERE tag = 't3' ORDER BY id LIMIT 3"), [["3"], ["8"], ["13"]])
        # index metadata survived, planner still uses it
        plan = "\n".join(r[0] for r in c.rows("EXPLAIN SELECT id FROM notes WHERE tag = 't1'"))
        self.assertIn("Index Scan using notes_tag_idx", plan)
        # new writes after restart keep working and obey constraints
        with self.assertRaises(PgError) as ctx:
            c.simple("INSERT INTO notes VALUES (1, 'dup', 'x')")
        self.assertEqual(ctx.exception.code, "23505")
        c.simple("INSERT INTO notes VALUES (1000, 'new', 'x')")
        c.close()
        srv.stop()

    def test_uncommitted_transaction_lost_on_restart(self):
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        c.simple("CREATE TABLE t (id INT)")
        c.simple("BEGIN")
        c.simple("INSERT INTO t VALUES (1)")
        c.simple("COMMIT")
        c.simple("BEGIN")
        c.simple("INSERT INTO t VALUES (2)")
        c.close()
        srv.stop()
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        self.assertEqual(c.rows("SELECT id FROM t"), [["1"]])
        c.close()
        srv.stop()

    def test_wal_sync_on_commit_survives_kill9(self):
        srv = CpgServer(data_dir=self.dir, wal_sync="on").start()
        c = srv.connect()
        c.simple("CREATE TABLE durable (id INT PRIMARY KEY, v TEXT)")
        for i in range(20):
            c.simple("INSERT INTO durable VALUES (%d, 'v%d')" % (i, i))
        c.close()
        srv.kill("KILL")
        srv = CpgServer(data_dir=self.dir, wal_sync="on").start()
        c = srv.connect()
        self.assertEqual(c.rows("SELECT count(*) FROM durable"), [["20"]])
        self.assertEqual(c.rows("SELECT v FROM durable WHERE id = 19"), [["v19"]])
        c.close()
        srv.stop()

    def test_uncommitted_write_lost_on_kill9(self):
        srv = CpgServer(data_dir=self.dir, wal_sync="on").start()
        c = srv.connect()
        c.simple("CREATE TABLE durable (id INT PRIMARY KEY)")
        c.simple("INSERT INTO durable VALUES (1)")
        c.simple("BEGIN")
        c.simple("INSERT INTO durable VALUES (2)")
        # commit happens only on COMMIT; kill the server before that
        srv.kill("KILL")
        c.close()
        srv = CpgServer(data_dir=self.dir, wal_sync="on").start()
        c = srv.connect()
        self.assertEqual(c.rows("SELECT id FROM durable"), [["1"]])
        c.close()
        srv.stop()

    def test_checkpoint_then_restart(self):
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        c.simple("CREATE TABLE k (id INT PRIMARY KEY, v TEXT)")
        c.simple("INSERT INTO k VALUES (1,'a'),(2,'b')")
        _, _, tag = c.query("CHECKPOINT")
        self.assertEqual(tag, "CHECKPOINT")
        self.assertTrue(os.path.exists(os.path.join(self.dir, "cpg.snapshot")))
        c.simple("INSERT INTO k VALUES (3,'c')")
        c.close()
        srv.stop()
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        self.assertEqual(c.rows("SELECT id, v FROM k ORDER BY id"), [["1", "a"], ["2", "b"], ["3", "c"]])
        c.close()
        srv.stop()

    def test_checkpoint_inside_transaction_rejected(self):
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        c.simple("BEGIN")
        with self.assertRaises(PgError) as ctx:
            c.simple("CHECKPOINT")
        self.assertEqual(ctx.exception.code, "25001")
        c.simple("ROLLBACK")
        c.close()
        srv.stop()

    def test_torn_wal_tail_is_ignored(self):
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        c.simple("CREATE TABLE t (id INT)")
        c.simple("INSERT INTO t VALUES (1)")
        c.close()
        srv.stop()
        wal = os.path.join(self.dir, "cpg.wal")
        size_before = os.path.getsize(wal)
        with open(wal, "ab") as f:
            f.write(b"\x43\x50\x47\x50" + os.urandom(4092))  # garbage page with bad CRC
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        self.assertEqual(c.rows("SELECT id FROM t"), [["1"]])
        c.simple("INSERT INTO t VALUES (2)")
        self.assertEqual(c.rows("SELECT count(*) FROM t"), [["2"]])
        c.close()
        srv.stop()
        self.assertGreaterEqual(os.path.getsize(wal), size_before)

    def test_corrupt_snapshot_refuses_to_start(self):
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        c.simple("CREATE TABLE t (id INT)")
        c.simple("CHECKPOINT")
        c.close()
        srv.stop()
        snap = os.path.join(self.dir, "cpg.snapshot")
        with open(snap, "r+b") as f:
            f.write(b"XXXX")
        binary = ensure_built()
        import subprocess
        r = subprocess.run([binary, "serve", "--data", self.dir, "--port", "0", "--wal-sync", "off"],
                           capture_output=True, text=True, timeout=10)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("corrupt snapshot", r.stderr)

    def test_drop_table_persists(self):
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        c.simple("CREATE TABLE gone (id INT)")
        c.simple("INSERT INTO gone VALUES (1)")
        c.simple("DROP TABLE gone")
        c.close()
        srv.stop()
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        with self.assertRaises(PgError) as ctx:
            c.simple("SELECT * FROM gone")
        self.assertEqual(ctx.exception.code, "42P01")
        c.close()
        srv.stop()

    def test_truncate_persists(self):
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        c.simple("CREATE TABLE tt (id INT)")
        c.simple("INSERT INTO tt VALUES (1),(2),(3)")
        c.simple("TRUNCATE tt")
        c.close()
        srv.stop()
        srv = CpgServer(data_dir=self.dir).start()
        c = srv.connect()
        self.assertEqual(c.rows("SELECT count(*) FROM tt"), [["0"]])
        c.simple("INSERT INTO tt VALUES (5)")
        self.assertEqual(c.rows("SELECT id FROM tt"), [["5"]])
        c.close()
        srv.stop()

    def test_initdb_creates_reusable_directory(self):
        binary = ensure_built()
        d = os.path.join(self.dir, "fresh")
        r = run_cli(["initdb", d])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("initialised", r.stdout)
        self.assertTrue(os.path.exists(os.path.join(d, "cpg.snapshot")))
        self.assertTrue(os.path.exists(os.path.join(d, "cpg.wal")))


if __name__ == "__main__":
    unittest.main()
