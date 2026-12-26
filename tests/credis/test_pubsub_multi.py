#!/usr/bin/env python3
"""Pub/Sub and MULTI/EXEC/WATCH tests for credis."""
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import Err, Server, encode  # noqa: E402


class PubSubTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = Server()

    @classmethod
    def tearDownClass(cls):
        cls.srv.cleanup()

    def setUp(self):
        self.sub = self.srv.client()
        self.pub = self.srv.client()

    def tearDown(self):
        self.sub.close()
        self.pub.close()

    def test_subscribe_publish_unsubscribe(self):
        self.sub.send_raw(encode("SUBSCRIBE", "news", "sport"))
        self.assertEqual(self.sub.read_reply(), ["subscribe", "news", 1])
        self.assertEqual(self.sub.read_reply(), ["subscribe", "sport", 2])
        self.assertEqual(self.pub.cmd("PUBLISH", "news", "hello"), 1)
        self.assertEqual(self.sub.read_reply(), ["message", "news", "hello"])
        self.assertEqual(self.pub.cmd("PUBLISH", "nobody", "x"), 0)
        self.sub.send_raw(encode("UNSUBSCRIBE", "news"))
        self.assertEqual(self.sub.read_reply(), ["unsubscribe", "news", 1])
        self.sub.send_raw(encode("UNSUBSCRIBE", "sport"))
        self.assertEqual(self.sub.read_reply(), ["unsubscribe", "sport", 0])

    def test_subscribed_mode_restricts_commands(self):
        self.sub.send_raw(b"*2\r\n$9\r\nSUBSCRIBE\r\n$2\r\nch\r\n")
        self.assertEqual(self.sub.read_reply(), ["subscribe", "ch", 1])
        r = self.sub.cmd("GET", "k")
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("ERR Can't execute 'get'"))
        # PING is allowed and returns an array in subscribed mode
        self.assertEqual(self.sub.cmd("PING"), ["pong", ""])
        self.assertEqual(self.sub.cmd("PING", "hi"), ["pong", "hi"])
        self.sub.cmd("UNSUBSCRIBE", "ch")
        self.assertEqual(self.sub.cmd("GET", "k"), None)

    def test_psubscribe(self):
        self.sub.send_raw(b"*2\r\n$10\r\nPSUBSCRIBE\r\n$6\r\nnews.*\r\n")
        self.assertEqual(self.sub.read_reply(), ["psubscribe", "news.*", 1])
        self.assertEqual(self.pub.cmd("PUBLISH", "news.tech", "c+"), 1)
        self.assertEqual(self.sub.read_reply(), ["pmessage", "news.*", "news.tech", "c+"])
        self.assertEqual(self.pub.cmd("PUBSUB", "NUMPAT"), 1)
        self.assertEqual(self.pub.cmd("PUBSUB", "NUMSUB", "news.tech"), ["news.tech", 0])
        self.assertEqual(self.pub.cmd("PUBSUB", "CHANNELS"), [])
        self.sub.send_raw(b"*1\r\n$12\r\nPUNSUBSCRIBE\r\n")
        self.assertEqual(self.sub.read_reply(), ["punsubscribe", "news.*", 0])
        self.assertEqual(self.pub.cmd("PUBSUB", "NUMPAT"), 0)

    def test_pubsub_channels_and_numsub(self):
        self.sub.send_raw(b"*2\r\n$9\r\nSUBSCRIBE\r\n$2\r\nc1\r\n")
        self.sub.read_reply()
        self.sub.send_raw(b"*2\r\n$9\r\nSUBSCRIBE\r\n$2\r\nc2\r\n")
        self.sub.read_reply()
        self.assertEqual(sorted(self.pub.cmd("PUBSUB", "CHANNELS")), ["c1", "c2"])
        self.assertEqual(sorted(self.pub.cmd("PUBSUB", "CHANNELS", "c*")), ["c1", "c2"])
        self.assertEqual(self.pub.cmd("PUBSUB", "NUMSUB", "c1", "nope"), ["c1", 1, "nope", 0])

    def test_unsubscribe_without_args(self):
        self.sub.send_raw(b"*2\r\n$9\r\nSUBSCRIBE\r\n$1\r\na\r\n")
        self.sub.read_reply()
        self.sub.send_raw(b"*2\r\n$9\r\nSUBSCRIBE\r\n$1\r\nb\r\n")
        self.sub.read_reply()
        self.sub.send_raw(b"*1\r\n$11\r\nUNSUBSCRIBE\r\n")
        got = [self.sub.read_reply(), self.sub.read_reply()]
        self.assertEqual(sorted([g[1] for g in got]), ["a", "b"])
        self.assertEqual([g[2] for g in got], [1, 0])
        # nothing subscribed: one message with a nil channel
        self.sub.send_raw(b"*1\r\n$11\r\nUNSUBSCRIBE\r\n")
        self.assertEqual(self.sub.read_reply(), ["unsubscribe", None, 0])

    def test_multiple_subscribers(self):
        s2 = self.srv.client()
        self.sub.send_raw(b"*2\r\n$9\r\nSUBSCRIBE\r\n$3\r\nfan\r\n")
        self.sub.read_reply()
        s2.send_raw(b"*2\r\n$9\r\nSUBSCRIBE\r\n$3\r\nfan\r\n")
        s2.read_reply()
        self.assertEqual(self.pub.cmd("PUBLISH", "fan", "go"), 2)
        self.assertEqual(self.sub.read_reply(), ["message", "fan", "go"])
        self.assertEqual(s2.read_reply(), ["message", "fan", "go"])
        s2.close()

    def test_subscribe_is_not_allowed_in_multi(self):
        self.pub.cmd("MULTI")
        r = self.pub.cmd("SUBSCRIBE", "x")
        self.assertIsInstance(r, Err)
        self.assertIn("is not allowed in transactions", str(r))
        self.assertEqual(self.pub.cmd("DISCARD"), "OK")


class TransactionTests(unittest.TestCase):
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

    def test_multi_exec_basic(self):
        c = self.c
        self.assertEqual(c.cmd("MULTI"), "OK")
        self.assertEqual(c.cmd("SET", "k", "v"), "QUEUED")
        self.assertEqual(c.cmd("INCR", "n"), "QUEUED")
        self.assertEqual(c.cmd("GET", "k"), "QUEUED")
        self.assertEqual(c.cmd("EXEC"), ["OK", 1, "v"])

    def test_discard(self):
        c = self.c
        c.cmd("MULTI")
        c.cmd("SET", "k", "v")
        self.assertEqual(c.cmd("DISCARD"), "OK")
        self.assertIsNone(c.cmd("GET", "k"))
        self.assertTrue(isinstance(c.cmd("EXEC"), Err))

    def test_errors_outside_and_inside_multi(self):
        c = self.c
        self.assertTrue(str(c.cmd("EXEC")).startswith("ERR EXEC without MULTI"))
        self.assertTrue(str(c.cmd("DISCARD")).startswith("ERR DISCARD without MULTI"))
        self.assertEqual(c.cmd("MULTI"), "OK")
        self.assertTrue(str(c.cmd("MULTI")).startswith("ERR MULTI calls can not be nested"))
        self.assertEqual(c.cmd("DISCARD"), "OK")

    def test_execabort_on_queue_error(self):
        c = self.c
        c.cmd("MULTI")
        r = c.cmd("NOSUCHCOMMAND", "x")
        self.assertIsInstance(r, Err)
        self.assertEqual(c.cmd("SET", "k", "v"), "QUEUED")
        r = c.cmd("EXEC")
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("EXECABORT"))
        self.assertIsNone(c.cmd("GET", "k"))
        # arity errors also abort
        c.cmd("MULTI")
        r = c.cmd("GET")
        self.assertIsInstance(r, Err)
        r = c.cmd("EXEC")
        self.assertTrue(str(r).startswith("EXECABORT"))

    def test_runtime_error_inside_exec(self):
        c = self.c
        c.cmd("SET", "str", "x")
        c.cmd("MULTI")
        self.assertEqual(c.cmd("LPUSH", "str", "a"), "QUEUED")  # wrong type at runtime
        self.assertEqual(c.cmd("INCR", "n"), "QUEUED")
        res = c.cmd("EXEC")
        self.assertEqual(len(res), 2)
        self.assertIsInstance(res[0], Err)
        self.assertTrue(str(res[0]).startswith("WRONGTYPE"))
        self.assertEqual(res[1], 1)

    def test_watch_happy_path(self):
        c = self.c
        c.cmd("SET", "wt", "1")
        self.assertEqual(c.cmd("WATCH", "wt"), "OK")
        self.assertEqual(c.cmd("MULTI"), "OK")
        c.cmd("INCR", "wt")
        self.assertEqual(c.cmd("EXEC"), [2])

    def test_watch_conflict_aborts(self):
        c1 = self.srv.client()
        c2 = self.srv.client()
        c1.cmd("SET", "wk", "1")
        self.assertEqual(c1.cmd("WATCH", "wk"), "OK")
        c2.cmd("SET", "wk", "changed")
        c1.cmd("MULTI")
        c1.cmd("SET", "wk", "mine")
        self.assertIsNone(c1.cmd("EXEC"))
        self.assertEqual(c1.cmd("GET", "wk"), "changed")
        c1.close()
        c2.close()

    def test_watch_same_key_untouched(self):
        c1 = self.srv.client()
        c2 = self.srv.client()
        c1.cmd("SET", "wk2", "1")
        c1.cmd("WATCH", "wk2")
        c2.cmd("SET", "other", "x")
        c1.cmd("MULTI")
        c1.cmd("SET", "wk2", "2")
        self.assertEqual(c1.cmd("EXEC"), ["OK"])
        c1.close()
        c2.close()

    def test_unwatch_and_watch_inside_multi(self):
        c = self.c
        c.cmd("SET", "k", "1")
        c.cmd("WATCH", "k")
        self.assertEqual(c.cmd("UNWATCH"), "OK")
        self.assertEqual(c.cmd("MULTI"), "OK")
        self.assertTrue(str(c.cmd("WATCH", "k")).startswith("ERR WATCH inside MULTI"))
        self.assertEqual(c.cmd("DISCARD"), "OK")

    def test_watch_flushdb_invalidates(self):
        c1 = self.srv.client()
        c2 = self.srv.client()
        c1.cmd("SET", "fk", "1")
        c1.cmd("WATCH", "fk")
        c2.cmd("FLUSHDB")
        c1.cmd("MULTI")
        c1.cmd("SET", "fk", "2")
        self.assertIsNone(c1.cmd("EXEC"))
        c1.close()
        c2.close()

    def test_multi_exec_expiry_and_pubsub_queued(self):
        c = self.c
        c.cmd("MULTI")
        c.cmd("SET", "mk", "v", "EX", "100")
        c.cmd("EXPIRE", "mk", "50")
        c.cmd("TTL", "mk")
        res = c.cmd("EXEC")
        self.assertEqual(res[0], "OK")
        self.assertEqual(res[1], 1)
        self.assertTrue(40 <= res[2] <= 100)


if __name__ == "__main__":
    unittest.main(verbosity=2)
