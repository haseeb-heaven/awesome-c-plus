#!/usr/bin/env python3
"""Conformance tests for credis against the official Redis tools.

Two groups:
  * RedisCliTests drive the official redis-cli against credis.
  * DifferentialTests run the same command stream against credis and a real
    redis-server and assert that the replies match.

Skipped automatically when redis-cli / redis-server are not installed.
"""
import os
import shutil
import subprocess
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import Err, RedisServer, Server, redis_available  # noqa: E402


def redis_cli(port, *args, stdin=None):
    return subprocess.run(["redis-cli", "-p", str(port), "--no-auth-warning"] + list(args),
                          input=stdin, capture_output=True, text=True, timeout=20)


@unittest.skipUnless(redis_available(), "redis-cli / redis-server not installed")
class RedisCliTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = Server()
        cls.p = cls.srv.port

    @classmethod
    def tearDownClass(cls):
        cls.srv.cleanup()

    def test_redis_cli_ping_and_set_get(self):
        r = redis_cli(self.p, "PING")
        self.assertEqual(r.stdout.strip(), "PONG")
        # redis-cli exits 0 even for error replies; the message is on stdout/stderr
        redis_cli(self.p, "SET", "cli:key", "cli-value")
        r = redis_cli(self.p, "GET", "cli:key")
        self.assertEqual(r.stdout.strip(), "cli-value")
        r = redis_cli(self.p, "SET", "cli:key", "nx-value", "NX")
        self.assertIn(r.stdout.strip(), ("", "(nil)"))  # non-interactive redis-cli prints nothing for nil
        r = redis_cli(self.p, "TYPE", "cli:key")
        self.assertEqual(r.stdout.strip(), "string")

    def test_redis_cli_collections(self):
        redis_cli(self.p, "RPUSH", "cli:list", "a", "b", "c")
        r = redis_cli(self.p, "LRANGE", "cli:list", "0", "-1")
        self.assertEqual(r.stdout.split(), ["a", "b", "c"])
        redis_cli(self.p, "HSET", "cli:hash", "f", "v")
        r = redis_cli(self.p, "HGET", "cli:hash", "f")
        self.assertEqual(r.stdout.strip(), "v")
        redis_cli(self.p, "ZADD", "cli:zset", "1", "one", "2", "two")
        r = redis_cli(self.p, "ZRANGE", "cli:zset", "0", "-1", "WITHSCORES")
        self.assertEqual(r.stdout.split(), ["one", "1", "two", "2"])

    def test_redis_cli_pipe_mode(self):
        payload = "SET pipe:a 1\nSET pipe:b 2\nINCR pipe:a\nGET pipe:b\n"
        r = redis_cli(self.p, stdin=payload)
        self.assertIn("OK", r.stdout)
        self.assertIn("2", r.stdout)

    def test_redis_cli_scan(self):
        for i in range(20):
            redis_cli(self.p, "SET", "scankey:%d" % i, "v")
        r = redis_cli(self.p, "--scan", "--pattern", "scankey:*")
        keys = [ln for ln in r.stdout.split() if ln.startswith("scankey:")]
        self.assertEqual(len(keys), 20)

    def test_redis_cli_info(self):
        r = redis_cli(self.p, "INFO", "server")
        self.assertIn("redis_version:", r.stdout)
        self.assertIn("credis_version:1.0.0", r.stdout)
        r = redis_cli(self.p, "INFO", "keyspace")
        self.assertRegex(r.stdout, r"db0:keys=\d+")

    def test_redis_cli_resp3(self):
        r = redis_cli(self.p, "-3", "PING")
        self.assertEqual(r.stdout.strip(), "PONG")
        r = redis_cli(self.p, "-3", "HELLO", "3")
        self.assertIn("server", r.stdout)
        self.assertIn("credis", r.stdout)

    def test_redis_cli_multi(self):
        r = redis_cli(self.p, "MULTI")
        self.assertEqual(r.stdout.strip(), "OK")
        payload = "MULTI\nSET tx:a 1\nINCR tx:a\nEXEC\n"
        r = redis_cli(self.p, stdin=payload)
        self.assertIn("OK", r.stdout)
        self.assertIn("QUEUED", r.stdout)
        self.assertIn("2", r.stdout)

    def test_redis_cli_bad_command(self):
        r = redis_cli(self.p, "NOSUCHCOMMAND")
        self.assertIn("unknown command", r.stdout + r.stderr)


@unittest.skipUnless(redis_available(), "redis-cli / redis-server not installed")
class DifferentialTests(unittest.TestCase):
    """Run identical command streams against credis and real redis-server."""

    @classmethod
    def setUpClass(cls):
        cls.ours = Server()
        cls.ref = RedisServer()
        cls.ref_version = redis_cli(cls.ref.port, "INFO", "server").stdout
        if "redis_version:" not in cls.ref_version:
            cls.ref.cleanup()
            raise unittest.SkipTest("reference redis-server did not answer INFO")

    @classmethod
    def tearDownClass(cls):
        cls.ours.cleanup()
        cls.ref.cleanup()

    def compare(self, commands, sort_results=False):
        a = self.ours.client()
        b = self.ref.client()
        a.cmd("FLUSHALL")
        b.cmd("FLUSHALL")
        diffs = []
        for cmd in commands:
            if isinstance(cmd, tuple) and cmd and cmd[0] == "SORTED":
                ra = a.cmd(*cmd[1:])
                rb = b.cmd(*cmd[1:])
                if isinstance(ra, list):
                    ra, rb = sorted(ra), sorted(rb) if isinstance(rb, list) else rb
            else:
                ra = a.cmd(*cmd)
                rb = b.cmd(*cmd)
            if isinstance(ra, Err) or isinstance(rb, Err):
                # compare the error class (first word) and the message
                if str(ra) != str(rb):
                    diffs.append((cmd, ra, rb))
            elif ra != rb:
                diffs.append((cmd, ra, rb))
        a.close()
        b.close()
        if diffs:
            msg = "\n".join("  %r -> ours=%r redis=%r" % d for d in diffs[:25])
            self.fail("%d differences between credis and redis-server:\n%s" % (len(diffs), msg))

    def test_strings_differential(self):
        self.compare([
            ("SET", "k", "v"), ("GET", "k"), ("SET", "k", "v2", "NX"), ("SET", "k", "v3", "XX"),
            ("SET", "new", "1", "XX"), ("SET", "k", "v4", "GET"), ("GET", "k"),
            ("SETNX", "k", "x"), ("SETNX", "nk", "x"), ("GET", "nk"),
            ("MSET", "a", "1", "b", "2"), ("MGET", "a", "b", "zz"), ("MSETNX", "b", "9", "c", "3"),
            ("INCR", "cnt"), ("INCRBY", "cnt", "9"), ("DECR", "cnt"), ("DECRBY", "cnt", "3"),
            ("GET", "cnt"), ("INCRBYFLOAT", "fl", "1.5"), ("INCRBYFLOAT", "fl", "0.5"),
            ("APPEND", "ap", "foo"), ("APPEND", "ap", "bar"), ("GET", "ap"), ("STRLEN", "ap"),
            ("GETRANGE", "ap", "0", "2"), ("GETRANGE", "ap", "-3", "-1"),
            ("SETRANGE", "ap", "1", "XY"), ("GET", "ap"),
            ("SETBIT", "bits", "7", "1"), ("GETBIT", "bits", "7"), ("GETBIT", "bits", "6"),
            ("BITCOUNT", "ap"), ("BITCOUNT", "ap", "0", "0"),
            ("SET", "bc1", "abc"), ("SET", "bc2", "xyz"), ("BITOP", "AND", "bd", "bc1", "bc2"),
            ("GET", "bd"), ("BITOP", "OR", "bd", "bc1", "bc2"), ("GET", "bd"),
            ("SET", "txt", "hello"), ("INCR", "txt"),
            ("SETEX", "se", "100", "v"), ("PSETEX", "pe", "100000", "v"),
            ("GETSET", "se", "n"), ("GETDEL", "se"), ("GET", "se"),
        ])

    def test_lists_differential(self):
        self.compare([
            ("RPUSH", "l", "a", "b", "c"), ("LPUSH", "l", "z"), ("LRANGE", "l", "0", "-1"),
            ("LLEN", "l"), ("LINDEX", "l", "1"), ("LINDEX", "l", "-1"), ("LINDEX", "l", "99"),
            ("LSET", "l", "0", "Z"), ("LRANGE", "l", "0", "-1"), ("LSET", "l", "99", "x"),
            ("LPOP", "l"), ("RPOP", "l"), ("LPOP", "l", "2"), ("LPOP", "missing"),
            ("LPOP", "missing", "2"),
            ("RPUSH", "m", "a", "b", "a", "c", "a"), ("LREM", "m", "1", "a"), ("LRANGE", "m", "0", "-1"),
            ("LREW", "m"), ("LRANGE", "m", "0", "-1"),
            ("LTRIM", "m", "0", "1"), ("LRANGE", "m", "0", "-1"),
            ("LINSERT", "m", "BEFORE", "b", "x"), ("LINSERT", "m", "AFTER", "b", "y"),
            ("LINSERT", "m", "BEFORE", "nope", "q"), ("LRANGE", "m", "0", "-1"),
            ("RPUSH", "p", "a", "b", "c", "b"), ("LPOS", "p", "b"), ("LPOS", "p", "b", "RANK", "2"),
            ("LPOS", "p", "b", "RANK", "-1"), ("LPOS", "p", "b", "COUNT", "0"), ("LPOS", "p", "zz"),
            ("LMOVE", "p", "p2", "LEFT", "RIGHT"), ("LRANGE", "p2", "0", "-1"),
            ("RPOPLPUSH", "p2", "p"), ("LRANGE", "p", "0", "-1"),
            ("LPUSHX", "nope", "x"), ("RPUSHX", "p", "x"), ("LRANGE", "p", "0", "-1"),
            ("LRANGE", "missing", "0", "-1"), ("LLEN", "missing"),
        ])

    def test_hashes_differential(self):
        self.compare([
            ("HSET", "h", "f1", "v1", "f2", "v2"), ("HGET", "h", "f1"), ("HGET", "h", "zz"),
            ("HMGET", "h", "f1", "zz", "f2"), ("HSET", "h", "f1", "x"), ("HGET", "h", "f1"),
            ("HSETNX", "h", "f1", "nope"), ("HSETNX", "h", "f3", "v3"), ("HLEN", "h"),
            ("HEXISTS", "h", "f3"), ("HEXISTS", "h", "zz"), ("HSTRLEN", "h", "f2"),
            ("SORTED", "HKEYS", "h"), ("SORTED", "HVALS", "h"), ("SORTED", "HGETALL", "h"),
            ("HDEL", "h", "f1", "zz"), ("HLEN", "h"),
            ("HINCRBY", "h", "n", "3"), ("HINCRBY", "h", "n", "-1"), ("HGET", "h", "n"),
            ("HINCRBYFLOAT", "h", "fl", "1.25"), ("HINCRBYFLOAT", "h", "fl", "0.75"),
            ("HSET", "h", "txt", "abc"), ("HINCRBY", "h", "txt", "1"),
            ("HGETALL", "missing"), ("HLEN", "missing"), ("HKEYS", "missing"),
        ])

    def test_sets_differential(self):
        self.compare([
            ("SADD", "s1", "a", "b", "c", "d"), ("SADD", "s2", "c", "d", "e"),
            ("SCARD", "s1"), ("SISMEMBER", "s1", "a"), ("SISMEMBER", "s1", "z"),
            ("SMISMEMBER", "s1", "a", "z", "d"),
            ("SORTED", "SMEMBERS", "s1"), ("SORTED", "SINTER", "s1", "s2"),
            ("SORTED", "SUNION", "s1", "s2"), ("SORTED", "SDIFF", "s1", "s2"),
            ("SINTERSTORE", "dst", "s1", "s2"), ("SORTED", "SMEMBERS", "dst"),
            ("SUNIONSTORE", "dst2", "s1", "s2"), ("SDIFFSTORE", "dst3", "s1", "s2"),
            ("SINTERCARD", "2", "s1", "s2"), ("SINTERCARD", "2", "s1", "s2", "LIMIT", "1"),
            ("SREM", "s1", "a", "zz"), ("SORTED", "SMEMBERS", "s1"),
            ("SMOVE", "s1", "s2", "b"), ("SMOVE", "s1", "s2", "nope"),
            ("SORTED", "SMEMBERS", "s2"),
            ("SMEMBERS", "missing"), ("SCARD", "missing"),
        ])

    def test_zsets_differential(self):
        self.compare([
            ("ZADD", "z", "1", "a", "2", "b", "3", "c", "4", "d"), ("ZCARD", "z"),
            ("ZSCORE", "z", "b"), ("ZSCORE", "z", "zz"), ("ZRANK", "z", "c"), ("ZREVRANK", "z", "c"),
            ("ZRANK", "z", "zz"),
            ("ZRANGE", "z", "0", "-1"), ("ZRANGE", "z", "0", "-1", "WITHSCORES"),
            ("ZRANGE", "z", "1", "2"), ("ZREVRANGE", "z", "0", "1"),
            ("ZRANGE", "z", "2", "3", "BYSCORE"), ("ZRANGE", "z", "(2", "+inf", "BYSCORE"),
            ("ZRANGE", "z", "4", "1", "BYSCORE", "REV"),
            ("ZRANGE", "z", "-inf", "+inf", "BYSCORE", "LIMIT", "1", "2"),
            ("ZRANGEBYSCORE", "z", "2", "3"), ("ZRANGEBYSCORE", "z", "-inf", "+inf", "LIMIT", "0", "2"),
            ("ZREVRANGEBYSCORE", "z", "+inf", "2", "LIMIT", "0", "2"),
            ("ZRANGEBYLEX", "z", "[b", "[c"), ("ZLEXCOUNT", "z", "-", "+"),
            ("ZCOUNT", "z", "2", "3"), ("ZCOUNT", "z", "(2", "3"),
            ("ZINCRBY", "z", "2.5", "b"), ("ZSCORE", "z", "b"),
            ("ZADD", "z", "NX", "9", "a", "5", "e"), ("ZSCORE", "z", "a"), ("ZSCORE", "z", "e"),
            ("ZADD", "z", "XX", "7", "zz"), ("ZSCORE", "z", "zz"),
            ("ZADD", "z", "GT", "1", "a"), ("ZSCORE", "z", "a"),
            ("ZADD", "z", "LT", "1", "a"), ("ZSCORE", "z", "a"),
            ("ZADD", "z", "CH", "5", "e", "6", "f"), ("ZCARD", "z"),
            ("ZADD", "z", "INCR", "1", "a"), ("ZADD", "z", "NX", "INCR", "1", "a"),
            ("ZMSCORE", "z", "a", "b", "zz"),
            ("ZPOPMIN", "z"), ("ZPOPMAX", "z", "2"), ("ZRANGE", "z", "0", "-1"),
            ("ZREM", "z", "d", "zz"), ("ZREMRANGEBYRANK", "z", "0", "0"),
            ("ZRANGE", "z", "0", "-1"), ("ZREMRANGEBYSCORE", "z", "-inf", "+inf"),
            ("EXISTS", "z"), ("ZRANGE", "missing", "0", "-1"),
            ("ZADD", "z2", "1", "b", "1", "a", "1", "c"), ("ZRANGE", "z2", "0", "-1"),
            ("ZREVRANGE", "z2", "0", "-1"), ("ZRANGEBYLEX", "z2", "-", "+"), ("ZRANGEBYLEX", "z2", "[a", "(c"),
        ])

    def test_keyspace_and_transactions_differential(self):
        self.compare([
            ("MSET", "k1", "1", "k2", "2", "k3", "3"), ("EXISTS", "k1", "k2", "zz"), ("DEL", "k1", "zz"),
            ("TYPE", "k2"), ("TYPE", "zz"), ("SORTED", "KEYS", "*"),
            ("RENAME", "k2", "k2b"), ("GET", "k2b"), ("RENAME", "zz", "x"), ("RENAMENX", "k2b", "k3"),
            ("COPY", "k3", "k3c"), ("GET", "k3c"), ("COPY", "k3", "k3c"), ("COPY", "k3", "k3c", "REPLACE"),
            ("SORTED", "KEYS", "k*"), ("FLUSHDB",), ("DBSIZE",),
            ("MULTI",), ("SET", "tx", "1"), ("INCR", "tx"), ("GET", "tx"), ("EXEC",), ("GET", "tx"),
            ("MULTI",), ("SET", "tx", "2"), ("DISCARD",), ("GET", "tx"), ("EXEC",), ("DISCARD",),
            ("MULTI",), ("NOSUCH", "x"), ("EXEC",),
            ("SET", "str", "v"), ("MULTI",), ("LPUSH", "str", "a"), ("INCR", "n"), ("EXEC",),
            ("WATCH", "tx"), ("MULTI",), ("SET", "tx", "3"), ("EXEC",), ("GET", "tx"),
            ("UNWATCH",), ("PING",), ("ECHO", "hi"),
        ])

    def test_errors_differential(self):
        self.compare([
            ("SET", "s", "abc"), ("INCR", "s"), ("INCRBY", "s", "x"), ("DECRBY", "s", "1"),
            ("INCRBYFLOAT", "s", "1"), ("GET",), ("SET", "onlykey"), ("EXPIRE", "s", "abc"),
            ("EXPIRE", "s", "1", "BOGUS"), ("SET", "s", "v", "EX", "0"), ("SET", "s", "v", "BOGUS"),
            ("RPUSH", "l", "a"), ("LPUSH", "s", "a"), ("GET", "l"), ("HGET", "l", "f"),
            ("ZADD", "z", "notfloat", "m"), ("ZADD", "z", "1", "m", "2"), ("ZSCORE", "z", "m"),
            ("SELECT", "99999"), ("SELECT", "abc"), ("LPOP", "l", "-1"), ("ZADD", "z", "1", "m"),
            ("ZADD", "z", "NX", "XX", "1", "m"), ("ZRANGE", "z", "0", "-1", "LIMIT", "0", "1"),
            ("SETRANGE", "s", "-1", "x"), ("LINSERT", "l", "SIDEWAYS", "a", "b"),
            ("HSET", "h", "f"), ("PING", "a", "b"),
        ])

    def test_expiry_differential(self):
        cmds = [
            ("SET", "e", "v"), ("TTL", "e"), ("PTTL", "e"), ("EXPIRE", "e", "100"), ("TTL", "e"),
            ("EXPIRE", "e", "50", "NX"), ("EXPIRE", "e", "200", "GT"), ("EXPIRE", "e", "100", "GT"),
            ("PERSIST", "e"), ("TTL", "e"), ("PERSIST", "e"), ("EXPIRE", "missing", "10"),
            ("TTL", "missing"), ("PTTL", "missing"),
            ("SET", "e2", "v", "EX", "100"), ("SET", "e2", "v2", "KEEPTTL"), ("TTL", "e2"),
            ("SET", "e2", "v3"), ("TTL", "e2"),
            ("SET", "e3", "v", "EX", "100"), ("RENAME", "e3", "e4"), ("TTL", "e4"),
            ("EXPIRE", "e4", "-1"), ("EXISTS", "e4"),
            ("SET", "e5", "v"), ("PEXPIRE", "e5", "100000"), ("PTTL", "e5"),
            ("GETEX", "e5", "PERSIST"), ("TTL", "e5"),
        ]
        # TTL counts down: compare only stable replies (exact values where deterministic)
        a = self.ours.client()
        b = self.ref.client()
        for c in (a, b):
            c.cmd("FLUSHALL")
        diffs = []
        for cmd in cmds:
            ra, rb = a.cmd(*cmd), b.cmd(*cmd)
            if cmd[0] in ("TTL", "PTTL") and isinstance(ra, int) and isinstance(rb, int) and ra > 0 and rb > 0:
                if abs(ra - rb) > 2:
                    diffs.append((cmd, ra, rb))
                continue
            if isinstance(ra, Err) or isinstance(rb, Err):
                if str(ra) != str(rb):
                    diffs.append((cmd, ra, rb))
            elif ra != rb:
                diffs.append((cmd, ra, rb))
        a.close()
        b.close()
        self.assertEqual(diffs, [])

    def test_scan_differential_shape(self):
        a = self.ours.client()
        b = self.ref.client()
        for c in (a, b):
            c.cmd("FLUSHALL")
            for i in range(40):
                c.cmd("SET", "sk:%d" % i, i)
        for client in (a, b):
            seen = set()
            cursor = "0"
            while True:
                cursor, keys = client.cmd("SCAN", cursor, "MATCH", "sk:*", "COUNT", "10")
                seen.update(keys)
                if cursor == "0":
                    break
            self.assertEqual(len(seen), 40)
            cur, items = client.cmd("SCAN", "0")

            self.assertIsInstance(cur, str)
        a.close()
        b.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
