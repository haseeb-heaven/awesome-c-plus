#!/usr/bin/env python3
"""Key expiry, TTL, SCAN family and database-selection tests for credis."""
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import Err, Server  # noqa: E402


class ExpiryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = Server()

    @classmethod
    def tearDownClass(cls):
        cls.srv.cleanup()

    def setUp(self):
        self.c = self.srv.client()
        self.c.cmd("FLUSHALL")

    def tearDown(self):
        self.c.close()

    def test_ttl_state(self):
        c = self.c
        self.assertEqual(c.cmd("TTL", "missing"), -2)
        self.assertEqual(c.cmd("PTTL", "missing"), -2)
        c.cmd("SET", "k", "v")
        self.assertEqual(c.cmd("TTL", "k"), -1)
        self.assertEqual(c.cmd("PTTL", "k"), -1)
        self.assertEqual(c.cmd("EXPIRE", "k", "100"), 1)
        self.assertTrue(95 <= c.cmd("TTL", "k") <= 100)
        self.assertTrue(90000 < c.cmd("PTTL", "k") <= 100000)
        self.assertEqual(c.cmd("PERSIST", "k"), 1)
        self.assertEqual(c.cmd("PERSIST", "k"), 0)
        self.assertEqual(c.cmd("TTL", "k"), -1)
        self.assertEqual(c.cmd("EXPIRE", "missing", "10"), 0)

    def test_expire_options(self):
        c = self.c
        c.cmd("SET", "k", "v")
        self.assertEqual(c.cmd("EXPIRE", "k", "100", "XX"), 0)   # no TTL yet
        self.assertEqual(c.cmd("EXPIRE", "k", "100", "NX"), 1)
        self.assertEqual(c.cmd("EXPIRE", "k", "50", "NX"), 0)
        self.assertEqual(c.cmd("EXPIRE", "k", "200", "GT"), 1)
        self.assertEqual(c.cmd("EXPIRE", "k", "100", "GT"), 0)
        self.assertEqual(c.cmd("EXPIRE", "k", "50", "LT"), 1)
        self.assertTrue(40 <= c.cmd("TTL", "k") <= 50)
        self.assertEqual(c.cmd("EXPIRE", "k", "90", "XX"), 1)
        self.assertTrue(isinstance(c.cmd("EXPIRE", "k", "1", "NX", "XX"), Err))
        self.assertTrue(isinstance(c.cmd("EXPIRE", "k", "1", "BOGUS"), Err))
        self.assertTrue(isinstance(c.cmd("EXPIRE", "k", "abc"), Err))

    def test_past_expiry_deletes_key(self):
        c = self.c
        c.cmd("SET", "k", "v")
        self.assertEqual(c.cmd("EXPIRE", "k", "-1"), 1)
        self.assertIsNone(c.cmd("GET", "k"))
        self.assertEqual(c.cmd("EXISTS", "k"), 0)
        c.cmd("SET", "k2", "v")
        self.assertEqual(c.cmd("EXPIREAT", "k2", "1"), 1)  # 1970 -> gone
        self.assertEqual(c.cmd("EXISTS", "k2"), 0)

    def test_pexpireat_and_expiretime(self):
        c = self.c
        c.cmd("SET", "k", "v")
        target = int(time.time() * 1000) + 60000
        self.assertEqual(c.cmd("PEXPIREAT", "k", str(target)), 1)
        self.assertEqual(c.cmd("PEXPIRETIME", "k"), target // 1000 * 1000 + (target % 1000))
        self.assertEqual(c.cmd("EXPIRETIME", "k"), target // 1000)
        self.assertTrue(50 <= c.cmd("TTL", "k") <= 60)
        self.assertEqual(c.cmd("EXPIRETIME", "nottl"), -2)

    def test_expiry_is_lazy_and_active(self):
        c = self.c
        c.cmd("SET", "short", "v", "PX", "120")
        time.sleep(0.25)
        self.assertIsNone(c.cmd("GET", "short"))     # lazy expiry on access
        self.assertEqual(c.cmd("EXISTS", "short"), 0)
        # active expiry runs in the background without access
        c.cmd("SET", "bg", "v", "PX", "120")
        time.sleep(0.6)
        self.assertEqual(c.cmd("EXISTS", "bg"), 0)

    def test_expiry_on_collections(self):
        c = self.c
        c.cmd("RPUSH", "l", "a")
        c.cmd("PEXPIRE", "l", "100")
        c.cmd("HSET", "h", "f", "v")
        c.cmd("PEXPIRE", "h", "100")
        c.cmd("SADD", "s", "m")
        c.cmd("PEXPIRE", "s", "100")
        c.cmd("ZADD", "z", "1", "m")
        c.cmd("PEXPIRE", "z", "100")
        time.sleep(0.25)
        self.assertEqual(c.cmd("DBSIZE"), 0)
        self.assertEqual(c.cmd("LLEN", "l"), 0)
        self.assertEqual(c.cmd("HGETALL", "h"), [])
        self.assertEqual(c.cmd("SMEMBERS", "s"), [])
        self.assertEqual(c.cmd("ZRANGE", "z", "0", "-1"), [])

    def test_set_clears_and_keeps_ttl(self):
        c = self.c
        c.cmd("SET", "k", "v", "EX", "100")
        c.cmd("SET", "k", "v2")
        self.assertEqual(c.cmd("TTL", "k"), -1)
        c.cmd("SET", "k", "v", "EX", "100")
        c.cmd("SET", "k", "v3", "KEEPTTL")
        self.assertTrue(c.cmd("TTL", "k") > 0)
        c.cmd("SET", "k", "v", "EX", "100")
        c.cmd("GETSET", "k", "v4")  # GETSET clears the TTL
        self.assertEqual(c.cmd("TTL", "k"), -1)

    def test_rename_preserves_ttl(self):
        c = self.c
        c.cmd("SET", "k", "v", "EX", "100")
        c.cmd("RENAME", "k", "k2")
        self.assertTrue(c.cmd("TTL", "k2") > 0)
        c.cmd("COPY", "k2", "k3")
        self.assertTrue(c.cmd("TTL", "k3") > 0)


class ScanTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = Server()

    @classmethod
    def tearDownClass(cls):
        cls.srv.cleanup()

    def setUp(self):
        self.c = self.srv.client()
        self.c.cmd("FLUSHALL")

    def tearDown(self):
        self.c.close()

    def test_scan_full_iteration(self):
        c = self.c
        for i in range(300):
            c.cmd("SET", "k:%d" % i, i)
        seen = set()
        cursor = "0"
        rounds = 0
        while True:
            cursor, keys = c.cmd("SCAN", cursor, "COUNT", "25")
            seen.update(keys)
            rounds += 1
            if cursor == "0":
                break
            self.assertLess(rounds, 200)
        self.assertEqual(len(seen), 300)
        self.assertEqual(seen, {"k:%d" % i for i in range(300)})

    def test_scan_match_and_type(self):
        c = self.c
        c.cmd("SET", "user:1", "a")
        c.cmd("SET", "user:2", "b")
        c.cmd("RPUSH", "list:1", "x")
        c.cmd("HSET", "hash:1", "f", "v")
        seen = []
        cursor = "0"
        while True:
            cursor, keys = c.cmd("SCAN", cursor, "MATCH", "user:*", "COUNT", "100")
            seen.extend(keys)
            if cursor == "0":
                break
        self.assertEqual(sorted(seen), ["user:1", "user:2"])
        seen = []
        cursor = "0"
        while True:
            cursor, keys = c.cmd("SCAN", cursor, "TYPE", "list", "COUNT", "100")
            seen.extend(keys)
            if cursor == "0":
                break
        self.assertEqual(seen, ["list:1"])
        self.assertTrue(isinstance(c.cmd("SCAN", "notanumber"), Err))
        self.assertTrue(isinstance(c.cmd("SCAN", "0", "BOGUS", "x"), Err))

    def test_hscan_sscan_zscan(self):
        c = self.c
        c.cmd("HSET", "h", "f1", "v1", "f2", "v2", "g1", "v3")
        cur, items = c.cmd("HSCAN", "h", "0")
        self.assertEqual(cur, "0")
        d = dict(zip(items[0::2], items[1::2]))
        self.assertEqual(d, {"f1": "v1", "f2": "v2", "g1": "v3"})
        cur, items = c.cmd("HSCAN", "h", "0", "MATCH", "f*")
        self.assertEqual(sorted(items[0::2]), ["f1", "f2"])
        c.cmd("SADD", "s", "m1", "m2")
        cur, items = c.cmd("SSCAN", "s", "0")
        self.assertEqual(sorted(items), ["m1", "m2"])
        c.cmd("ZADD", "z", "1.5", "m1")
        cur, items = c.cmd("ZSCAN", "z", "0")
        self.assertEqual(items, ["m1", "1.5"])
        self.assertTrue(isinstance(c.cmd("HSCAN", "s", "0"), Err))
        self.assertEqual(c.cmd("HSCAN", "missing", "0"), ["0", []])

    def test_select_dbsize_flush(self):
        c = self.c
        c.cmd("SET", "a", "1")
        self.assertEqual(c.cmd("DBSIZE"), 1)
        self.assertEqual(c.cmd("SELECT", "1"), "OK")
        self.assertEqual(c.cmd("DBSIZE"), 0)
        c.cmd("SET", "b", "2")
        self.assertEqual(c.cmd("DBSIZE"), 1)
        self.assertEqual(c.cmd("SELECT", "0"), "OK")
        self.assertEqual(c.cmd("GET", "a"), "1")
        self.assertIsNone(c.cmd("GET", "b"))
        self.assertEqual(c.cmd("FLUSHDB"), "OK")
        self.assertEqual(c.cmd("DBSIZE"), 0)
        self.assertEqual(c.cmd("SELECT", "1"), "OK")
        self.assertEqual(c.cmd("GET", "b"), "2")
        self.assertEqual(c.cmd("FLUSHALL"), "OK")
        self.assertEqual(c.cmd("DBSIZE"), 0)
        self.assertTrue(isinstance(c.cmd("SELECT", "999"), Err))
        self.assertTrue(isinstance(c.cmd("SELECT", "abc"), Err))


if __name__ == "__main__":
    unittest.main(verbosity=2)
