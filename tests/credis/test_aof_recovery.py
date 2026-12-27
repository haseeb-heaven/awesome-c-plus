"""Crash-recovery and corruption tests for credis' append-only file (AOF).

The server must start with an AOF that ends mid-record, contains garbage or
was left behind by a SIGKILL; complete records before the damage must survive
and the server must keep serving.
"""
import os
import shutil
import signal
import tempfile
import unittest

from resp import Server


def _aof(d):
    return os.path.join(d, "appendonly.aof")


class AofRecoveryTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="credis-aof-recovery-")

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def _seed(self, n):
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        c = s.client()
        for i in range(n):
            self.assertEqual(c.cmd("SET", "k%d" % i, "v%d" % i), "OK")
        c.close()
        s.stop()
        self.assertTrue(os.path.exists(_aof(self.dir)))

    def test_truncated_aof_record_keeps_complete_prefix(self):
        self._seed(5)
        data = open(_aof(self.dir), "rb").read()
        open(_aof(self.dir), "wb").write(data[:-5])
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        try:
            c = s.client()
            self.assertEqual(c.cmd("PING"), "PONG")
            for i in range(4):
                self.assertEqual(c.cmd("GET", "k%d" % i), "v%d" % i)
            self.assertIsNone(c.cmd("GET", "k4"))
            self.assertEqual(c.cmd("SET", "after", "ok"), "OK")
            c.close()
        finally:
            s.stop()
        s2 = Server("--appendonly", "yes", keep_dir=self.dir)
        try:
            c2 = s2.client()
            self.assertEqual(c2.cmd("GET", "after"), "ok")
            self.assertEqual(c2.cmd("GET", "k0"), "v0")
            c2.close()
        finally:
            s2.stop()

    def test_aof_truncated_to_zero_starts_empty(self):
        self._seed(3)
        open(_aof(self.dir), "wb").close()
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        try:
            c = s.client()
            self.assertEqual(c.cmd("DBSIZE"), 0)
            self.assertEqual(c.cmd("SET", "fresh", "1"), "OK")
            self.assertEqual(c.cmd("GET", "fresh"), "1")
            c.close()
        finally:
            s.stop()

    def test_aof_with_garbage_mid_file_does_not_crash_server(self):
        self._seed(3)
        with open(_aof(self.dir), "ab") as f:
            f.write(b"\x00\xff garbage not resp\r\n*2\r\n")
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        try:
            c = s.client()
            self.assertEqual(c.cmd("PING"), "PONG")
            for i in range(3):
                self.assertEqual(c.cmd("GET", "k%d" % i), "v%d" % i)
            self.assertEqual(c.cmd("SET", "still_works", "yes"), "OK")
            self.assertEqual(c.cmd("GET", "still_works"), "yes")
            c.close()
        finally:
            s.stop()

    def test_aof_with_unknown_command_is_skipped(self):
        self._seed(2)
        # A syntactically valid RESP command that this server does not implement
        with open(_aof(self.dir), "ab") as f:
            f.write(b"*2\r\n$10\r\nFROBNICATE\r\n$1\r\nx\r\n")
            f.write(b"*3\r\n$3\r\nSET\r\n$5\r\nafter\r\n$2\r\nok\r\n")
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        try:
            c = s.client()
            self.assertEqual(c.cmd("GET", "k0"), "v0")
            self.assertEqual(c.cmd("GET", "after"), "ok")
            c.close()
        finally:
            s.stop()

    def test_stale_aof_rewrite_temp_file_is_ignored(self):
        self._seed(2)
        with open(_aof(self.dir) + ".tmp", "wb") as f:
            f.write(b"this is a leftover partial rewrite file")
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        try:
            c = s.client()
            self.assertEqual(c.cmd("GET", "k0"), "v0")
            self.assertEqual(c.cmd("GET", "k1"), "v1")
            c.close()
        finally:
            s.stop()

    def test_sigkill_after_acknowledged_writes_keeps_them(self):
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        c = s.client()
        for i in range(20):
            self.assertEqual(c.cmd("SET", "kill%d" % i, "v%d" % i), "OK")
        c.close()
        s.proc.send_signal(signal.SIGKILL)
        s.proc.wait(timeout=5)
        s.proc = None
        s2 = Server("--appendonly", "yes", keep_dir=self.dir)
        try:
            c2 = s2.client()
            for i in range(20):
                self.assertEqual(c2.cmd("GET", "kill%d" % i), "v%d" % i)
            c2.close()
        finally:
            s2.stop()


if __name__ == "__main__":
    unittest.main(verbosity=2)
