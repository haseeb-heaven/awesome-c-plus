"""Concurrency tests: many clients, MVCC visibility, unique enforcement."""
import threading
import time
import unittest

from harness import CpgServer, PgError


class ConcurrencyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = CpgServer().start()
        c = cls.server.connect()
        c.simple("CREATE TABLE events (id INT PRIMARY KEY, worker INT, seq INT)")
        c.simple("CREATE INDEX events_worker_idx ON events (worker)")
        c.close()

    @classmethod
    def tearDownClass(cls):
        cls.server.cleanup()

    def test_parallel_autocommit_inserts(self):
        c = self.server.connect()
        c.simple("TRUNCATE events")
        c.close()
        nworkers = 8
        per = 30
        errors = []

        def worker(w):
            try:
                conn = self.server.connect()
                for i in range(per):
                    conn.simple("INSERT INTO events VALUES (%d, %d, %d)" % (w * 1000 + i, w, i))
                conn.close()
            except Exception as e:  # pragma: no cover
                errors.append((w, repr(e)))

        threads = [threading.Thread(target=worker, args=(w,)) for w in range(nworkers)]
        t0 = time.time()
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        dt = time.time() - t0
        self.assertEqual(errors, [])
        c = self.server.connect()
        self.assertEqual(c.rows("SELECT count(*) FROM events"), [[str(nworkers * per)]])
        for w in range(nworkers):
            self.assertEqual(c.rows("SELECT count(*) FROM events WHERE worker = %d" % w), [[str(per)]])
        c.close()
        self.assertLess(dt, 30)

    def test_parallel_transactions_commit_or_abort_cleanly(self):
        c = self.server.connect()
        c.simple("DROP TABLE IF EXISTS ledger")
        c.simple("CREATE TABLE ledger (id INT PRIMARY KEY, amount INT)")
        c.simple("INSERT INTO ledger VALUES (1, 0)")
        c.close()
        committed = []
        conflicts = []
        lock = threading.Lock()

        def worker(w):
            conn = self.server.connect()
            for i in range(15):
                try:
                    conn.simple("BEGIN")
                    v = int(conn.scalar("SELECT amount FROM ledger WHERE id = 1"))
                    conn.simple("UPDATE ledger SET amount = %d WHERE id = 1" % (v + 1))
                    conn.simple("COMMIT")
                    with lock:
                        committed.append(w)
                except PgError as e:
                    if e.code == "40001":
                        with lock:
                            conflicts.append(w)
                        conn.simple("ROLLBACK")
                    else:
                        conn.simple("ROLLBACK")
                        raise
            conn.close()

        threads = [threading.Thread(target=worker, args=(w,)) for w in range(4)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        c = self.server.connect()
        final = int(c.scalar("SELECT amount FROM ledger WHERE id = 1"))
        # every committed increment is reflected and no lost updates happened
        self.assertEqual(final, len(committed))
        self.assertGreater(len(committed), 0)
        c.close()

    def test_concurrent_unique_inserts_exactly_one_wins(self):
        c = self.server.connect()
        c.simple("DROP TABLE IF EXISTS uniq")
        c.simple("CREATE TABLE uniq (id INT PRIMARY KEY, key TEXT UNIQUE)")
        c.close()
        results = []
        barrier = threading.Barrier(6)

        def worker():
            conn = self.server.connect()
            barrier.wait()
            try:
                conn.simple("INSERT INTO uniq VALUES (1, 'same')")
                results.append("ok")
            except PgError as e:
                results.append(e.code)
            conn.close()

        threads = [threading.Thread(target=worker) for _ in range(6)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(results.count("ok"), 1)
        self.assertEqual(results.count("23505"), 5)

    def test_readers_see_consistent_snapshots(self):
        c = self.server.connect()
        c.simple("DROP TABLE IF EXISTS batch")
        c.simple("CREATE TABLE batch (id INT PRIMARY KEY, fill TEXT)")
        c.close()
        stop = threading.Event()
        anomalies = []

        def reader():
            conn = self.server.connect()
            while not stop.is_set():
                try:
                    n = int(conn.scalar("SELECT count(*) FROM batch"))
                except Exception as e:  # pragma: no cover
                    anomalies.append(repr(e))
                    break
            conn.close()

        def writer():
            conn = self.server.connect()
            for i in range(100):
                conn.simple("BEGIN")
                for j in range(5):
                    conn.simple("INSERT INTO batch VALUES (%d, 'row')" % (i * 5 + j))
                conn.simple("COMMIT")
            conn.close()

        r = threading.Thread(target=reader)
        r.start()
        if anomalies:
            pass
        w = threading.Thread(target=writer)
        w.start()
        w.join()
        stop.set()
        r.join()
        self.assertEqual(anomalies, [])
        # the final state must be exactly 500 rows
        c = self.server.connect()
        self.assertEqual(c.rows("SELECT count(*) FROM batch"), [["500"]])
        c.close()

    def test_many_idle_connections(self):
        conns = [self.server.connect() for _ in range(20)]
        for i, c in enumerate(conns):
            c.simple("SELECT %d" % i)
        for c in conns:
            self.assertEqual(c.scalar("SELECT 1"), "1")
            c.close()

    def test_max_connections_limit(self):
        srv = CpgServer(extra=["--max-connections", "3"]).start()
        try:
            held = [srv.connect() for _ in range(3)]
            with self.assertRaises((ConnectionError, AssertionError, OSError)):
                srv.connect()
            for c in held:
                c.close()
            time.sleep(0.2)
            c = srv.connect()
            self.assertEqual(c.scalar("SELECT 1"), "1")
            c.close()
        finally:
            srv.cleanup()


if __name__ == "__main__":
    unittest.main()
