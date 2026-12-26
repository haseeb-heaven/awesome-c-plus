#!/usr/bin/env python3
"""String and key-space command tests for credis."""
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import Err, Server  # noqa: E402


class StringCommandTests(unittest.TestCase):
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

    # -- SET / GET -----------------------------------------------------------
    def test_set_get_variants(self):
        c = self.c
        self.assertEqual(c.cmd("SET", "k", "v1"), "OK")
        self.assertEqual(c.cmd("GET", "k"), "v1")
        self.assertEqual(c.cmd("SET", "k", "v2", "NX"), None)       # NX refuses existing
        self.assertEqual(c.cmd("GET", "k"), "v1")
        self.assertEqual(c.cmd("SET", "k", "v2", "XX"), "OK")      # XX updates existing
        self.assertEqual(c.cmd("GET", "k"), "v2")
        self.assertEqual(c.cmd("SET", "new", "v", "XX"), None)     # XX refuses missing
        self.assertIsNone(c.cmd("GET", "new"))
        self.assertEqual(c.cmd("SET", "k", "v3", "GET"), "v2")     # GET returns old value
        self.assertEqual(c.cmd("SET", "brand", "v", "GET"), None)
        self.assertTrue(isinstance(c.cmd("SET", "k", "v", "NX", "XX"), Err))

    def test_set_expiry_options(self):
        c = self.c
        self.assertEqual(c.cmd("SET", "e", "v", "EX", "100"), "OK")
        ttl = c.cmd("TTL", "e")
        self.assertTrue(90 <= ttl <= 100, ttl)
        c.cmd("SET", "e", "v", "PX", "5000")
        pttl = c.cmd("PTTL", "e")
        self.assertTrue(0 < pttl <= 5000, pttl)
        c.cmd("SET", "e", "v2", "KEEPTTL")
        self.assertTrue(c.cmd("PTTL", "e") > 0)
        c.cmd("SET", "e", "v3")
        self.assertEqual(c.cmd("TTL", "e"), -1)
        future = int(time.time()) + 300
        c.cmd("SET", "e", "v4", "EXAT", str(future))
        self.assertTrue(290 <= c.cmd("TTL", "e") <= 300)
        ms = int(time.time() * 1000) + 200000
        c.cmd("SET", "e", "v5", "PXAT", str(ms))
        self.assertTrue(c.cmd("PTTL", "e") > 0)
        self.assertTrue(isinstance(c.cmd("SET", "e", "v", "EX", "0"), Err))
        self.assertTrue(isinstance(c.cmd("SET", "e", "v", "EX", "abc"), Err))
        self.assertTrue(isinstance(c.cmd("SET", "e", "v", "EX", "1", "PX", "2"), Err))
        self.assertTrue(isinstance(c.cmd("SET", "e", "v", "BOGUS"), Err))

    def test_setnx_setex_psetex(self):
        c = self.c
        self.assertEqual(c.cmd("SETNX", "nx", "1"), 1)
        self.assertEqual(c.cmd("SETNX", "nx", "2"), 0)
        self.assertEqual(c.cmd("GET", "nx"), "1")
        self.assertEqual(c.cmd("SETEX", "ex", "100", "v"), "OK")
        self.assertTrue(90 <= c.cmd("TTL", "ex") <= 100)
        self.assertEqual(c.cmd("PSETEX", "px", "100000", "v"), "OK")
        self.assertTrue(c.cmd("PTTL", "px") > 90000)
        self.assertTrue(isinstance(c.cmd("SETEX", "ex", "0", "v"), Err))

    def test_getset_getdel_getex(self):
        c = self.c
        self.assertIsNone(c.cmd("GETSET", "g", "1"))
        self.assertEqual(c.cmd("GETSET", "g", "2"), "1")
        self.assertEqual(c.cmd("GETDEL", "g"), "2")
        self.assertIsNone(c.cmd("GET", "g"))
        c.cmd("SET", "g2", "v")
        self.assertEqual(c.cmd("GETEX", "g2"), "v")
        self.assertEqual(c.cmd("TTL", "g2"), -1)
        self.assertEqual(c.cmd("GETEX", "g2", "EX", "50"), "v")
        self.assertTrue(40 <= c.cmd("TTL", "g2") <= 50)
        self.assertEqual(c.cmd("GETEX", "g2", "PERSIST"), "v")
        self.assertEqual(c.cmd("TTL", "g2"), -1)
        self.assertIsNone(c.cmd("GETEX", "missing"))

    def test_mget_mset_msetnx(self):
        c = self.c
        self.assertEqual(c.cmd("MSET", "a", "1", "b", "2", "c", "3"), "OK")
        self.assertEqual(c.cmd("MGET", "a", "b", "nope", "c"), ["1", "2", None, "3"])
        self.assertTrue(isinstance(c.cmd("MSET", "a", "1", "b"), Err))
        self.assertEqual(c.cmd("MSETNX", "x", "1", "y", "2"), 1)
        self.assertEqual(c.cmd("MSETNX", "y", "9", "z", "3"), 0)
        self.assertIsNone(c.cmd("GET", "z"))
        # MGET on a non-string returns nil for that key instead of an error
        c.cmd("RPUSH", "listk", "a")
        self.assertEqual(c.cmd("MGET", "a", "listk"), ["1", None])

    def test_incr_decr_family(self):
        c = self.c
        self.assertEqual(c.cmd("INCR", "n"), 1)
        self.assertEqual(c.cmd("INCRBY", "n", "10"), 11)
        self.assertEqual(c.cmd("DECR", "n"), 10)
        self.assertEqual(c.cmd("DECRBY", "n", "4"), 6)
        self.assertEqual(c.cmd("GET", "n"), "6")
        c.cmd("SET", "big", "9223372036854775807")
        r = c.cmd("INCR", "big")
        self.assertTrue(isinstance(r, Err) and "overflow" in r)
        c.cmd("SET", "small", "-9223372036854775808")
        r = c.cmd("DECR", "small")
        self.assertTrue(isinstance(r, Err) and "overflow" in r)
        c.cmd("SET", "txt", "abc")
        self.assertEqual(c.cmd("INCR", "txt"), "ERR value is not an integer or out of range")
        self.assertTrue(isinstance(c.cmd("INCRBY", "n", "x"), Err))
        self.assertTrue(isinstance(c.cmd("INCRBYFLOAT", "n", "x"), Err))

    def test_incrbyfloat(self):
        c = self.c
        self.assertEqual(c.cmd("SET", "f", "10.5"), "OK")
        self.assertEqual(c.cmd("INCRBYFLOAT", "f", "0.1"), "10.6")
        self.assertEqual(c.cmd("INCRBYFLOAT", "f", "-0.6"), "10")
        c.cmd("SET", "f2", "abc")
        self.assertEqual(c.cmd("INCRBYFLOAT", "f2", "1"), "ERR value is not a valid float")
        # INCR preserves the TTL
        c.cmd("SET", "f3", "5", "EX", "100")
        c.cmd("INCR", "f3")
        self.assertTrue(c.cmd("TTL", "f3") > 0)

    def test_append_strlen_getrange_setrange(self):
        c = self.c
        self.assertEqual(c.cmd("APPEND", "s", "Hello"), 5)
        self.assertEqual(c.cmd("APPEND", "s", " World"), 11)
        self.assertEqual(c.cmd("GET", "s"), "Hello World")
        self.assertEqual(c.cmd("STRLEN", "s"), 11)
        self.assertEqual(c.cmd("STRLEN", "missing"), 0)
        self.assertEqual(c.cmd("GETRANGE", "s", "0", "4"), "Hello")
        self.assertEqual(c.cmd("GETRANGE", "s", "-5", "-1"), "World")
        self.assertEqual(c.cmd("GETRANGE", "s", "100", "200"), "")
        self.assertEqual(c.cmd("GETRANGE", "missing", "0", "-1"), "")
        self.assertEqual(c.cmd("SETRANGE", "s", "6", "C+"), 11)
        self.assertEqual(c.cmd("GET", "s"), "Hello C+rld")
        self.assertEqual(c.cmd("SETRANGE", "pad", "3", "x"), 4)
        self.assertEqual(c.cmd("GET", "pad"), "\x00\x00\x00x")
        self.assertTrue(isinstance(c.cmd("SETRANGE", "s", "-1", "x"), Err))

    def test_bit_operations(self):
        c = self.c
        self.assertEqual(c.cmd("SETBIT", "bits", "7", "1"), 0)
        self.assertEqual(c.cmd("GET", "bits"), "\x01")
        self.assertEqual(c.cmd("GETBIT", "bits", "7"), 1)
        self.assertEqual(c.cmd("GETBIT", "bits", "6"), 0)
        self.assertEqual(c.cmd("SETBIT", "bits", "7", "0"), 1)
        self.assertEqual(c.cmd("SETBIT", "bits", "0", "1"), 0)
        self.assertEqual(c.cmd("BitCount", "bits"), 1)
        c.cmd("SET", "bc", "foobar")
        self.assertEqual(c.cmd("BITCOUNT", "bc"), 26)
        self.assertEqual(c.cmd("BITCOUNT", "bc", "0", "0"), 4)
        self.assertEqual(c.cmd("BITCOUNT", "bc", "1", "1"), 6)
        c.cmd("SET", "b1", "abc")
        c.cmd("SET", "b2", "abc")
        self.assertEqual(c.cmd("BITOP", "AND", "dest", "b1", "b2"), 3)
        self.assertEqual(c.cmd("GET", "dest"), "abc")
        self.assertEqual(c.cmd("BITOP", "XOR", "dest", "b1", "b2"), 3)
        self.assertEqual(c.cmd("GET", "dest"), "\x00\x00\x00")
        self.assertTrue(isinstance(c.cmd("BITOP", "NOPE", "dest", "b1"), Err))

    # -- keyspace -------------------------------------------------------------
    def test_del_exists_type(self):
        c = self.c
        c.cmd("MSET", "k1", "1", "k2", "2")
        self.assertEqual(c.cmd("EXISTS", "k1", "k2", "k3", "k1"), 3)
        self.assertEqual(c.cmd("DEL", "k1", "k1", "missing"), 1)
        self.assertEqual(c.cmd("UNLINK", "k2"), 1)
        self.assertEqual(c.cmd("TYPE", "k3"), "none")
        c.cmd("RPUSH", "l", "a")
        c.cmd("SADD", "s", "a")
        c.cmd("HSET", "h", "f", "v")
        c.cmd("ZADD", "z", "1", "m")
        self.assertEqual(c.cmd("TYPE", "l"), "list")
        self.assertEqual(c.cmd("TYPE", "s"), "set")
        self.assertEqual(c.cmd("TYPE", "h"), "hash")
        self.assertEqual(c.cmd("TYPE", "z"), "zset")
        self.assertEqual(c.cmd("TOUCH", "l", "nope", "s"), 2)

    def test_keys_patterns(self):
        c = self.c
        for k in ("user:1", "user:2", "user:10", "post:1"):
            c.cmd("SET", k, "v")
        self.assertEqual(sorted(c.cmd("KEYS", "user:*")), ["user:1", "user:10", "user:2"])
        self.assertEqual(sorted(c.cmd("KEYS", "user:?")), ["user:1", "user:2"])
        self.assertEqual(sorted(c.cmd("KEYS", "*")), ["post:1", "user:1", "user:10", "user:2"])
        self.assertEqual(c.cmd("KEYS", "nomatch*"), [])

    def test_rename_renamex_copy(self):
        c = self.c
        c.cmd("SET", "src", "value")
        c.cmd("EXPIRE", "src", "100")
        self.assertEqual(c.cmd("RENAME", "src", "dst"), "OK")
        self.assertIsNone(c.cmd("GET", "src"))
        self.assertEqual(c.cmd("GET", "dst"), "value")
        self.assertTrue(c.cmd("TTL", "dst") > 0)
        self.assertTrue(isinstance(c.cmd("RENAME", "nosuch", "x"), Err))
        c.cmd("SET", "other", "o")
        self.assertEqual(c.cmd("RENAMENX", "dst", "other"), 0)
        self.assertEqual(c.cmd("RENAMENX", "dst", "fresh"), 1)
        self.assertEqual(c.cmd("GET", "fresh"), "value")
        c.cmd("SET", "c1", "1")
        self.assertEqual(c.cmd("COPY", "c1", "c2"), 1)
        self.assertEqual(c.cmd("GET", "c2"), "1")
        self.assertEqual(c.cmd("COPY", "c1", "c2"), 0)
        self.assertEqual(c.cmd("COPY", "c1", "c2", "REPLACE"), 1)
        self.assertEqual(c.cmd("COPY", "c1", "c3", "DB", "3"), 1)
        self.assertIsNone(c.cmd("GET", "c3"))
        c.cmd("SELECT", "3")
        self.assertEqual(c.cmd("GET", "c3"), "1")
        c.cmd("SELECT", "0")

    def test_randomkey(self):
        c = self.c
        self.assertIsNone(c.cmd("RANDOMKEY"))
        c.cmd("SET", "only", "1")
        self.assertEqual(c.cmd("RANDOMKEY"), "only")

    def test_object_encoding(self):
        c = self.c
        c.cmd("SET", "short", "x")
        c.cmd("SET", "long", "y" * 100)
        c.cmd("RPUSH", "ol", "a")
        self.assertEqual(c.cmd("OBJECT", "ENCODING", "short"), "embstr")
        self.assertEqual(c.cmd("OBJECT", "ENCODING", "long"), "raw")
        self.assertEqual(c.cmd("OBJECT", "ENCODING", "ol"), "quicklist")
        self.assertTrue(isinstance(c.cmd("OBJECT", "ENCODING", "nope"), Err))
        self.assertTrue(isinstance(c.cmd("OBJECT", "WHAT"), Err))

    def test_wrong_type_errors_everywhere(self):
        c = self.c
        c.cmd("SET", "str", "v")
        for args in (("LPUSH", "str", "a"), ("SADD", "str", "a"), ("HSET", "str", "f", "v"),
                     ("ZADD", "str", "1", "m"), ("LPOP", "str"), ("SMEMBERS", "str"),
                     ("HGET", "str", "f"), ("ZSCORE", "str", "m"), ("LRANGE", "str", "0", "-1")):
            r = c.cmd(*args)
            self.assertIsInstance(r, Err, args)
            self.assertTrue(str(r).startswith("WRONGTYPE"), args)


if __name__ == "__main__":
    unittest.main(verbosity=2)
