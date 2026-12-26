#!/usr/bin/env python3
"""Persistence tests for credis: RDB-like snapshots and the append-only file."""
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import Err, Server  # noqa: E402

SAMPLE = {
    "str": ("string", "hello world"),
    "list": ("list", ["a", "b", "c"]),
    "hash": ("hash", {"f1": "v1", "f2": "v2"}),
    "set": ("set", {"m1", "m2"}),
    "zset": ("zset", {"m1": "1.5", "m2": "2.5"}),
}


def populate(c):
    c.cmd("SET", "str", "hello world")
    c.cmd("RPUSH", "list", "a", "b", "c")
    c.cmd("HSET", "hash", "f1", "v1", "f2", "v2")
    c.cmd("SADD", "set", "m1", "m2")
    c.cmd("ZADD", "zset", "1.5", "m1", "2.5", "m2")
    c.cmd("SET", "withttl", "v", "EX", "1000")


def verify(tc, c, ttl=True):
    tc.assertEqual(c.cmd("GET", "str"), "hello world")
    tc.assertEqual(c.cmd("LRANGE", "list", "0", "-1"), ["a", "b", "c"])
    flat = c.cmd("HGETALL", "hash")
    tc.assertEqual(dict(zip(flat[0::2], flat[1::2])), {"f1": "v1", "f2": "v2"})
    tc.assertEqual(sorted(c.cmd("SMEMBERS", "set")), ["m1", "m2"])
    tc.assertEqual(c.cmd("ZRANGE", "zset", "0", "-1", "WITHSCORES"), ["m1", "1.5", "m2", "2.5"])
    if ttl:
        tc.assertEqual(c.cmd("GET", "withttl"), "v")
        tc.assertTrue(c.cmd("TTL", "withttl") > 0)
        tc.assertLessEqual(c.cmd("TTL", "withttl"), 1000)


class SnapshotTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="credis-snap-")

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_save_and_restart(self):
        s = Server(keep_dir=self.dir)
        c = s.client()
        populate(c)
        self.assertEqual(c.cmd("SAVE"), "OK")
        self.assertTrue(os.path.exists(os.path.join(self.dir, "dump.rdb")))
        c.close()
        s.stop()
        s2 = Server(keep_dir=self.dir)
        c2 = s2.client()
        verify(self, c2, ttl=True)
        self.assertEqual(c2.cmd("DBSIZE"), 6)
        c2.close()
        s2.cleanup()

    def test_bgsave_and_lastsave(self):
        s = Server(keep_dir=self.dir)
        c = s.client()
        before = c.cmd("LASTSAVE")
        populate(c)
        self.assertEqual(c.cmd("BGSAVE"), "Background saving started")
        self.assertGreaterEqual(c.cmd("LASTSAVE"), before)
        c.close()
        s.stop()
        s2 = Server(keep_dir=self.dir)
        verify(self, s2.client())
        s2.cleanup()

    def test_shutdown_saves(self):
        s = Server(keep_dir=self.dir)
        c = s.client()
        populate(c)
        c.send_raw(b"*1\r\n$8\r\nSHUTDOWN\r\n")
        time.sleep(0.3)
        self.assertEqual(s.proc.poll(), 0)
        s.stop()
        s2 = Server(keep_dir=self.dir)
        verify(self, s2.client())
        s2.cleanup()

    def test_snapshot_preserves_multiple_databases(self):
        s = Server(keep_dir=self.dir)
        c = s.client()
        c.cmd("SELECT", "2")
        c.cmd("SET", "in-db2", "yes")
        c.cmd("SELECT", "0")
        c.cmd("SAVE")
        c.close()
        s.stop()
        s2 = Server(keep_dir=self.dir)
        c2 = s2.client()
        c2.cmd("SELECT", "2")
        self.assertEqual(c2.cmd("GET", "in-db2"), "yes")
        c2.close()
        s2.cleanup()

    def test_corrupted_snapshot_is_rejected(self):
        s = Server(keep_dir=self.dir)
        c = s.client()
        populate(c)
        c.cmd("SAVE")
        c.close()
        s.stop()
        path = os.path.join(self.dir, "dump.rdb")
        data = bytearray(open(path, "rb").read())
        data[-1] ^= 0xFF  # break the CRC trailer
        open(path, "wb").write(bytes(data))
        s2 = Server(keep_dir=self.dir)
        c2 = s2.client()
        self.assertEqual(c2.cmd("PING"), "PONG")  # server still starts
        self.assertEqual(c2.cmd("DBSIZE"), 0)     # bad snapshot was refused
        c2.close()
        s2.cleanup()

    def test_truncated_snapshot_is_rejected(self):
        s = Server(keep_dir=self.dir)
        c = s.client()
        populate(c)
        c.cmd("SAVE")
        c.close()
        s.stop()
        path = os.path.join(self.dir, "dump.rdb")
        data = open(path, "rb").read()
        open(path, "wb").write(data[:len(data) // 2])
        s2 = Server(keep_dir=self.dir)
        c2 = s2.client()
        self.assertEqual(c2.cmd("PING"), "PONG")
        self.assertEqual(c2.cmd("DBSIZE"), 0)
        c2.close()
        s2.cleanup()


class AofTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="credis-aof-")

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_aof_replay_across_restart(self):
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        c = s.client()
        populate(c)
        c.cmd("INCR", "counter")
        c.cmd("INCRBY", "counter", "10")
        c.cmd("APPEND", "app", "ab")
        c.cmd("APPEND", "app", "cd")
        c.cmd("SET", "gone", "x")
        c.cmd("DEL", "gone")
        c.cmd("SET", "shortttl", "v", "PX", "150")
        c.cmd("SPOP", "set")
        c.cmd("SETRANGE", "str", "0", "HELLO")
        c.cmd("SET", "expiring", "v", "EX", "500")
        c.cmd("EXPIRE", "expiring", "800")
        c.cmd("INCRBYFLOAT", "fl", "1.25")
        c.cmd("SADD", "sa", "a", "b")
        c.cmd("SADD", "sb", "b", "c")
        c.cmd("SINTERSTORE", "sint", "sa", "sb")
        c.cmd("RPUSH", "lm1", "x", "y")
        c.cmd("LMOVE", "lm1", "lm2", "LEFT", "RIGHT")
        c.cmd("GETEX", "str", "EX", "500")
        c.cmd("HINCRBY", "hn", "f", "3")
        c.cmd("ZINCRBY", "zinc", "2.5", "m")
        c.close()
        self.assertTrue(os.path.exists(os.path.join(self.dir, "appendonly.aof")))
        time.sleep(0.3)  # let shortttl expire before restart
        s.stop()
        s2 = Server("--appendonly", "yes", keep_dir=self.dir)
        c2 = s2.client()
        self.assertEqual(c2.cmd("GET", "str"), "HELLO world")
        self.assertEqual(c2.cmd("LRANGE", "list", "0", "-1"), ["a", "b", "c"])
        flat = c2.cmd("HGETALL", "hash")
        self.assertEqual(dict(zip(flat[0::2], flat[1::2])), {"f1": "v1", "f2": "v2"})
        self.assertEqual(c2.cmd("SCARD", "set"), 1)
        self.assertEqual(c2.cmd("ZRANGE", "zset", "0", "-1", "WITHSCORES"), ["m1", "1.5", "m2", "2.5"])
        self.assertEqual(c2.cmd("GET", "counter"), "11")
        self.assertEqual(c2.cmd("GET", "app"), "abcd")
        self.assertIsNone(c2.cmd("GET", "gone"))
        self.assertIsNone(c2.cmd("GET", "shortttl"))
        self.assertEqual(c2.cmd("GET", "fl"), "1.25")
        self.assertEqual(c2.cmd("SMEMBERS", "sint"), ["b"])
        self.assertEqual(c2.cmd("LRANGE", "lm1", "0", "-1"), ["y"])
        self.assertEqual(c2.cmd("LRANGE", "lm2", "0", "-1"), ["x"])
        self.assertTrue(400 <= c2.cmd("TTL", "str") <= 500)
        self.assertEqual(c2.cmd("HGET", "hn", "f"), "3")
        self.assertEqual(c2.cmd("ZSCORE", "zinc", "m"), "2.5")
        ttl = c2.cmd("TTL", "expiring")
        self.assertTrue(700 <= ttl <= 800, ttl)
        self.assertTrue(c2.cmd("TTL", "withttl") > 0)
        c2.close()
        s2.cleanup()

    def test_bgrewriteaof_and_restart(self):
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        c = s.client()
        populate(c)
        for i in range(20):
            c.cmd("INCR", "counter")
        c.cmd("DEL", "counter")
        self.assertEqual(c.cmd("BGREWRITEAOF"), "Background append only file rewriting started")
        size_after = os.path.getsize(os.path.join(self.dir, "appendonly.aof"))
        c.close()
        s.stop()
        s2 = Server("--appendonly", "yes", keep_dir=self.dir)
        c2 = s2.client()
        verify(self, c2)
        self.assertIsNone(c2.cmd("GET", "counter"))
        c2.close()
        s2.cleanup()
        # rewriting produced a compact file (much smaller than the append log)
        self.assertGreater(size_after, 0)
        self.assertLess(size_after, 4096)

    def test_aof_can_be_enabled_at_runtime(self):
        s = Server(keep_dir=self.dir)
        c = s.client()
        c.cmd("SET", "before", "1")
        self.assertEqual(c.cmd("CONFIG", "SET", "appendonly", "yes"), "OK")
        c.cmd("SET", "after", "2")
        info = c.cmd("INFO", "persistence")
        self.assertIn("aof_enabled:1", info)
        c.close()
        s.stop()
        # the rewrite captured "before" and the append captured "after"
        s2 = Server("--appendonly", "yes", keep_dir=self.dir)
        c2 = s2.client()
        self.assertEqual(c2.cmd("GET", "before"), "1")
        self.assertEqual(c2.cmd("GET", "after"), "2")
        c2.close()
        s2.cleanup()

    def test_aof_survives_without_snapshot(self):
        s = Server("--appendonly", "yes", keep_dir=self.dir)
        c = s.client()
        c.cmd("SET", "k", "v")
        c.close()
        s.stop()
        self.assertFalse(os.path.exists(os.path.join(self.dir, "dump.rdb")))
        s2 = Server("--appendonly", "yes", keep_dir=self.dir)
        self.assertEqual(s2.client().cmd("GET", "k"), "v")
        s2.cleanup()


if __name__ == "__main__":
    unittest.main(verbosity=2)
