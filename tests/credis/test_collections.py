#!/usr/bin/env python3
"""List, hash, set and sorted-set command tests for credis."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import Err, Server  # noqa: E402


def to_dict(flat):
    return dict(zip(flat[0::2], flat[1::2]))


class CollectionTests(unittest.TestCase):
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

    # -- lists ---------------------------------------------------------------
    def test_list_push_pop(self):
        c = self.c
        self.assertEqual(c.cmd("RPUSH", "l", "a", "b", "c"), 3)
        self.assertEqual(c.cmd("LPUSH", "l", "z"), 4)
        self.assertEqual(c.cmd("LRANGE", "l", "0", "-1"), ["z", "a", "b", "c"])
        self.assertEqual(c.cmd("LLEN", "l"), 4)
        self.assertEqual(c.cmd("LINDEX", "l", "0"), "z")
        self.assertEqual(c.cmd("LINDEX", "l", "-1"), "c")
        self.assertIsNone(c.cmd("LINDEX", "l", "99"))
        self.assertEqual(c.cmd("LPOP", "l"), "z")
        self.assertEqual(c.cmd("RPOP", "l"), "c")
        self.assertEqual(c.cmd("LPOP", "l", "2"), ["a", "b"])
        self.assertEqual(c.cmd("EXISTS", "l"), 0)  # empty list key is removed
        self.assertIsNone(c.cmd("LPOP", "l"))
        self.assertIsNone(c.cmd("LPOP", "l", "2"))
        self.assertEqual(c.cmd("LPUSHX", "l", "x"), 0)
        self.assertEqual(c.cmd("RPUSHX", "l", "x"), 0)
        c.cmd("RPUSH", "l2", "a")
        self.assertEqual(c.cmd("RPUSHX", "l2", "b"), 2)

    def test_list_range_negative_and_edges(self):
        c = self.c
        c.cmd("RPUSH", "l", "a", "b", "c", "d", "e")
        self.assertEqual(c.cmd("LRANGE", "l", "0", "2"), ["a", "b", "c"])
        self.assertEqual(c.cmd("LRANGE", "l", "-2", "-1"), ["d", "e"])
        self.assertEqual(c.cmd("LRANGE", "l", "3", "100"), ["d", "e"])
        self.assertEqual(c.cmd("LRANGE", "l", "100", "200"), [])
        self.assertEqual(c.cmd("LRANGE", "l", "-100", "1"), ["a", "b"])
        self.assertEqual(c.cmd("LRANGE", "nokey", "0", "-1"), [])

    def test_list_set_rem_trim_insert(self):
        c = self.c
        c.cmd("RPUSH", "l", "a", "b", "c", "b", "d")
        self.assertEqual(c.cmd("LSET", "l", "0", "A"), "OK")
        self.assertEqual(c.cmd("LSET", "l", "-1", "D"), "OK")
        self.assertEqual(c.cmd("LRANGE", "l", "0", "-1"), ["A", "b", "c", "b", "D"])
        self.assertTrue(isinstance(c.cmd("LSET", "l", "99", "x"), Err))
        self.assertTrue(isinstance(c.cmd("LSET", "missing", "0", "x"), Err))
        self.assertEqual(c.cmd("LREM", "l", "0", "b"), 2)
        self.assertEqual(c.cmd("LRANGE", "l", "0", "-1"), ["A", "c", "D"])
        c.cmd("RPUSH", "l", "x", "y", "x")
        self.assertEqual(c.cmd("LREM", "l", "-1", "x"), 1)  # only the tail-most x
        self.assertEqual(c.cmd("LRANGE", "l", "0", "-1"), ["A", "c", "D", "x", "y"])
        self.assertEqual(c.cmd("LTRIM", "l", "1", "3"), "OK")
        self.assertEqual(c.cmd("LRANGE", "l", "0", "-1"), ["c", "D", "x"])
        self.assertEqual(c.cmd("LINSERT", "l", "BEFORE", "D", "new"), 4)
        self.assertEqual(c.cmd("LINSERT", "l", "AFTER", "D", "new2"), 5)
        self.assertEqual(c.cmd("LRANGE", "l", "0", "-1"), ["c", "new", "D", "new2", "x"])
        self.assertEqual(c.cmd("LINSERT", "l", "BEFORE", "zzz", "q"), -1)
        self.assertEqual(c.cmd("LINSERT", "missing", "BEFORE", "q", "q"), 0)
        self.assertTrue(isinstance(c.cmd("LINSERT", "l", "SIDEWAYS", "q", "q"), Err))
        self.assertEqual(c.cmd("LTRIM", "l", "5", "1"), "OK")
        self.assertEqual(c.cmd("EXISTS", "l"), 0)

    def test_list_position_and_moves(self):
        c = self.c
        c.cmd("RPUSH", "l", "a", "b", "c", "b", "b")
        self.assertEqual(c.cmd("LPOS", "l", "b"), 1)
        self.assertEqual(c.cmd("LPOS", "l", "b", "RANK", "2"), 3)
        self.assertEqual(c.cmd("LPOS", "l", "b", "RANK", "-1"), 4)
        self.assertEqual(c.cmd("LPOS", "l", "b", "COUNT", "0"), [1, 3, 4])
        self.assertEqual(c.cmd("LPOS", "l", "b", "COUNT", "2"), [1, 3])
        self.assertIsNone(c.cmd("LPOS", "l", "zzz"))
        self.assertTrue(isinstance(c.cmd("LPOS", "l", "b", "RANK", "0"), Err))
        self.assertEqual(c.cmd("LMOVE", "l", "l2", "LEFT", "RIGHT"), "a")
        self.assertEqual(c.cmd("LMOVE", "l", "l2", "RIGHT", "LEFT"), "b")
        self.assertEqual(c.cmd("LRANGE", "l2", "0", "-1"), ["b", "a"])
        self.assertEqual(c.cmd("RPOPLPUSH", "l2", "l"), "a")
        self.assertIsNone(c.cmd("LMOVE", "nokey", "l2", "LEFT", "LEFT"))

    # -- hashes ----------------------------------------------------------------
    def test_hash_basics(self):
        c = self.c
        self.assertEqual(c.cmd("HSET", "h", "f1", "v1", "f2", "v2"), 2)
        self.assertEqual(c.cmd("HSET", "h", "f1", "changed"), 0)
        self.assertEqual(c.cmd("HGET", "h", "f1"), "changed")
        self.assertIsNone(c.cmd("HGET", "h", "nope"))
        self.assertEqual(c.cmd("HMGET", "h", "f1", "nope", "f2"), ["changed", None, "v2"])
        self.assertEqual(c.cmd("HMSET", "h", "f3", "v3"), "OK")
        self.assertEqual(c.cmd("HLEN", "h"), 3)
        self.assertEqual(c.cmd("HEXISTS", "h", "f2"), 1)
        self.assertEqual(c.cmd("HEXISTS", "h", "zz"), 0)
        self.assertEqual(c.cmd("HSTRLEN", "h", "f2"), 2)
        self.assertEqual(c.cmd("HSETNX", "h", "f1", "x"), 0)
        self.assertEqual(c.cmd("HSETNX", "h", "f4", "v4"), 1)
        self.assertEqual(c.cmd("HDEL", "h", "f1", "f2", "nope"), 2)
        self.assertEqual(sorted(c.cmd("HKEYS", "h")), ["f3", "f4"])
        self.assertEqual(sorted(c.cmd("HVALS", "h")), ["v3", "v4"])
        self.assertEqual(to_dict(c.cmd("HGETALL", "h")), {"f3": "v3", "f4": "v4"})
        self.assertEqual(c.cmd("HDEL", "h", "f3", "f4"), 2)
        self.assertEqual(c.cmd("EXISTS", "h"), 0)
        self.assertEqual(c.cmd("HGETALL", "missing"), [])
        self.assertEqual(c.cmd("HLEN", "missing"), 0)
        self.assertTrue(isinstance(c.cmd("HSET", "h2", "onlyfield"), Err))

    def test_hash_incr_and_random(self):
        c = self.c
        self.assertEqual(c.cmd("HINCRBY", "h", "n", "5"), 5)
        self.assertEqual(c.cmd("HINCRBY", "h", "n", "-2"), 3)
        c.cmd("HSET", "h", "txt", "abc")
        self.assertEqual(c.cmd("HINCRBY", "h", "txt", "1"), "ERR hash value is not an integer")
        self.assertEqual(c.cmd("HINCRBYFLOAT", "h", "f", "1.5"), "1.5")
        self.assertEqual(c.cmd("HINCRBYFLOAT", "h", "f", "0.25"), "1.75")
        rf = c.cmd("HRANDFIELD", "h")
        self.assertIn(rf, ["n", "txt", "f"])
        fields = c.cmd("HRANDFIELD", "h", "10")
        self.assertEqual(sorted(fields), ["f", "n", "txt"])
        neg = c.cmd("HRANDFIELD", "h", "-5")
        self.assertEqual(len(neg), 5)
        self.assertTrue(set(neg) <= {"f", "n", "txt"})
        pairs = c.cmd("HRANDFIELD", "h", "2", "WITHVALUES")
        self.assertEqual(len(pairs), 4)
        self.assertEqual(c.cmd("HRANDFIELD", "missing"), None)
        self.assertEqual(c.cmd("HRANDFIELD", "missing", "3"), [])

    # -- sets -------------------------------------------------------------------
    def test_set_basics(self):
        c = self.c
        self.assertEqual(c.cmd("SADD", "s", "a", "b", "c", "a"), 3)
        self.assertEqual(c.cmd("SCARD", "s"), 3)
        self.assertEqual(sorted(c.cmd("SMEMBERS", "s")), ["a", "b", "c"])
        self.assertEqual(c.cmd("SISMEMBER", "s", "a"), 1)
        self.assertEqual(c.cmd("SISMEMBER", "s", "z"), 0)
        self.assertEqual(c.cmd("SMISMEMBER", "s", "a", "z", "c"), [1, 0, 1])
        self.assertEqual(c.cmd("SREM", "s", "a", "zz"), 1)
        self.assertEqual(c.cmd("SMOVE", "s", "s2", "b"), 1)
        self.assertEqual(c.cmd("SMOVE", "s", "s2", "b"), 0)
        self.assertEqual(c.cmd("SMEMBERS", "s2"), ["b"])
        self.assertEqual(c.cmd("SREM", "s", "c"), 1)
        self.assertEqual(c.cmd("EXISTS", "s"), 0)
        self.assertEqual(c.cmd("SMEMBERS", "missing"), [])

    def test_set_pop_and_random(self):
        c = self.c
        c.cmd("SADD", "s", "a", "b", "c")
        one = c.cmd("SPOP", "s")
        self.assertIn(one, ["a", "b", "c"])
        rest = c.cmd("SPOP", "s", "5")
        self.assertEqual(len(rest), 2)
        self.assertEqual(c.cmd("EXISTS", "s"), 0)
        self.assertIsNone(c.cmd("SPOP", "s"))
        self.assertEqual(c.cmd("SPOP", "s", "2"), [])
        c.cmd("SADD", "s2", "x")
        self.assertEqual(c.cmd("SRANDMEMBER", "s2"), "x")
        self.assertEqual(c.cmd("SRANDMEMBER", "s2", "3"), ["x"])
        self.assertEqual(c.cmd("SRANDMEMBER", "s2", "-3"), ["x", "x", "x"])
        self.assertIsNone(c.cmd("SRANDMEMBER", "nokey"))

    def test_set_algebra(self):
        c = self.c
        c.cmd("SADD", "s1", "a", "b", "c", "d")
        c.cmd("SADD", "s2", "c")
        c.cmd("SADD", "s3", "a", "c", "e")
        self.assertEqual(sorted(c.cmd("SINTER", "s1", "s2", "s3")), ["c"])
        self.assertEqual(sorted(c.cmd("SUNION", "s1", "s2", "s3")), ["a", "b", "c", "d", "e"])
        self.assertEqual(sorted(c.cmd("SDIFF", "s1", "s2", "s3")), ["b", "d"])
        self.assertEqual(c.cmd("SINTERSTORE", "dst", "s1", "s2", "s3"), 1)
        self.assertEqual(c.cmd("SMEMBERS", "dst"), ["c"])
        self.assertEqual(c.cmd("SUNIONSTORE", "dst2", "s2", "s3"), 3)
        self.assertEqual(c.cmd("SDIFFSTORE", "dst3", "s1", "s3"), 2)
        self.assertEqual(c.cmd("SINTERCARD", "2", "s1", "s3"), 2)
        self.assertEqual(c.cmd("SINTERCARD", "2", "s1", "s3", "LIMIT", "1"), 1)
        self.assertEqual(c.cmd("SINTERSTORE", "emptydst", "s1", "nokey"), 0)
        self.assertEqual(c.cmd("EXISTS", "emptydst"), 0)
        # storing into a source key is safe
        self.assertEqual(c.cmd("SINTERSTORE", "s1", "s1", "s2"), 1)
        self.assertEqual(c.cmd("SMEMBERS", "s1"), ["c"])

    # -- sorted sets -------------------------------------------------------------
    def test_zset_add_score_ranks(self):
        c = self.c
        self.assertEqual(c.cmd("ZADD", "z", "1", "a", "2", "b", "3", "c"), 3)
        self.assertEqual(c.cmd("ZADD", "z", "10", "a"), 0)
        self.assertEqual(c.cmd("ZCARD", "z"), 3)
        self.assertEqual(c.cmd("ZSCORE", "z", "a"), "10")
        self.assertIsNone(c.cmd("ZSCORE", "z", "nope"))
        self.assertEqual(c.cmd("ZRANK", "z", "b"), 0)
        self.assertEqual(c.cmd("ZRANK", "z", "c"), 1)
        self.assertEqual(c.cmd("ZRANK", "z", "a"), 2)
        self.assertIsNone(c.cmd("ZRANK", "z", "nope"))
        self.assertEqual(c.cmd("ZREVRANK", "z", "a"), 0)
        self.assertEqual(c.cmd("ZINCRBY", "z", "2.5", "b"), "4.5")
        self.assertEqual(c.cmd("ZMSCORE", "z", "a", "b", "nope"), ["10", "4.5", None])
        self.assertEqual(c.cmd("ZCOUNT", "z", "4", "10"), 2)
        self.assertEqual(c.cmd("ZCOUNT", "z", "(4.5", "10"), 1)
        self.assertEqual(c.cmd("ZCOUNT", "z", "-inf", "+inf"), 3)
        self.assertTrue(isinstance(c.cmd("ZADD", "z", "notanumber", "m"), Err))
        self.assertTrue(isinstance(c.cmd("ZADD", "z", "1", "m", "2"), Err))

    def test_zset_zadd_options(self):
        c = self.c
        c.cmd("ZADD", "z", "1", "a")
        self.assertEqual(c.cmd("ZADD", "z", "NX", "5", "a", "2", "b"), 1)  # a untouched, b added
        self.assertEqual(c.cmd("ZSCORE", "z", "a"), "1")
        self.assertEqual(c.cmd("ZADD", "z", "XX", "5", "a", "7", "zz"), 0)
        self.assertEqual(c.cmd("ZSCORE", "z", "a"), "5")
        self.assertIsNone(c.cmd("ZSCORE", "z", "zz"))
        self.assertEqual(c.cmd("ZADD", "z", "GT", "3", "a"), 0)   # 3 < 5, ignored
        self.assertEqual(c.cmd("ZSCORE", "z", "a"), "5")
        self.assertEqual(c.cmd("ZADD", "z", "GT", "8", "a"), 0)
        self.assertEqual(c.cmd("ZSCORE", "z", "a"), "8")
        self.assertEqual(c.cmd("ZADD", "z", "LT", "9", "a"), 0)
        self.assertEqual(c.cmd("ZSCORE", "z", "a"), "8")
        self.assertEqual(c.cmd("ZADD", "z", "CH", "8", "a", "3", "b"), 1)  # only b changed
        self.assertEqual(c.cmd("ZADD", "z", "INCR", "2", "a"), "10")
        self.assertIsNone(c.cmd("ZADD", "z", "NX", "INCR", "2", "a"))
        self.assertTrue(isinstance(c.cmd("ZADD", "z", "NX", "XX", "1", "m"), Err))
        self.assertTrue(isinstance(c.cmd("ZADD", "z", "INCR", "1", "a", "2", "b"), Err))

    def test_zset_ranges(self):
        c = self.c
        c.cmd("ZADD", "z", "1", "a", "2", "b", "3", "c", "4", "d")
        self.assertEqual(c.cmd("ZRANGE", "z", "0", "-1"), ["a", "b", "c", "d"])
        self.assertEqual(c.cmd("ZRANGE", "z", "1", "2"), ["b", "c"])
        self.assertEqual(c.cmd("ZREVRANGE", "z", "0", "1"), ["d", "c"])
        self.assertEqual(c.cmd("ZRANGE", "z", "0", "-1", "WITHSCORES"), ["a", "1", "b", "2", "c", "3", "d", "4"])
        self.assertEqual(c.cmd("ZRANGE", "z", "2", "3", "BYSCORE"), ["b", "c"])
        self.assertEqual(c.cmd("ZRANGE", "z", "(2", "+inf", "BYSCORE"), ["c", "d"])
        self.assertEqual(c.cmd("ZRANGE", "z", "4", "1", "BYSCORE", "REV"), ["d", "c", "b", "a"])
        self.assertEqual(c.cmd("ZRANGE", "z", "4", "2", "BYSCORE", "REV"), ["d", "c", "b"])
        self.assertEqual(c.cmd("ZRANGE", "z", "-inf", "+inf", "BYSCORE", "LIMIT", "1", "2"), ["b", "c"])
        self.assertEqual(c.cmd("ZRANGEBYSCORE", "z", "2", "3"), ["b", "c"])
        self.assertEqual(c.cmd("ZRANGEBYSCORE", "z", "-inf", "+inf", "LIMIT", "0", "2"), ["a", "b"])
        self.assertEqual(c.cmd("ZREVRANGEBYSCORE", "z", "+inf", "2", "LIMIT", "0", "2"), ["d", "c"])
        self.assertEqual(c.cmd("ZRANGEBYLEX", "z", "[b", "[c"), ["b", "c"])
        self.assertEqual(c.cmd("ZLEXCOUNT", "z", "-", "+"), 4)
        self.assertEqual(c.cmd("ZRANGE", "missing", "0", "-1"), [])
        self.assertTrue(isinstance(c.cmd("ZRANGE", "z", "0", "-1", "LIMIT", "0", "1"), Err))

    def test_zset_removal_and_pop(self):
        c = self.c
        c.cmd("ZADD", "z", "1", "a", "2", "b", "3", "c", "4", "d")
        self.assertEqual(c.cmd("ZPOPMIN", "z"), ["a", "1"])
        self.assertEqual(c.cmd("ZPOPMAX", "z", "2"), ["d", "4", "c", "3"])
        self.assertEqual(c.cmd("ZREM", "z", "b", "nope"), 1)
        self.assertEqual(c.cmd("EXISTS", "z"), 0)
        self.assertEqual(c.cmd("ZPOPMIN", "z"), [])
        c.cmd("ZADD", "z2", "1", "a", "2", "b", "3", "c", "4", "d")
        self.assertEqual(c.cmd("ZREMRANGEBYRANK", "z2", "0", "1"), 2)
        self.assertEqual(c.cmd("ZRANGE", "z2", "0", "-1"), ["c", "d"])
        self.assertEqual(c.cmd("ZREMRANGEBYSCORE", "z2", "3", "3"), 1)
        self.assertEqual(c.cmd("ZRANGE", "z2", "0", "-1"), ["d"])
        self.assertEqual(c.cmd("ZREMRANGEBYLEX", "z2", "[d", "[d"), 1)
        self.assertEqual(c.cmd("EXISTS", "z2"), 0)

    def test_zset_ordering_ties(self):
        c = self.c
        c.cmd("ZADD", "z", "1", "b", "1", "a", "1", "c")
        self.assertEqual(c.cmd("ZRANGE", "z", "0", "-1"), ["a", "b", "c"])
        self.assertEqual(c.cmd("ZREVRANGE", "z", "0", "-1"), ["c", "b", "a"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
