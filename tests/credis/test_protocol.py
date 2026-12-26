#!/usr/bin/env python3
"""Wire-protocol tests for credis: RESP2, RESP3, inline, pipelining, negative cases."""
import os
import socket
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import Client, Err, ProtocolError, Server, encode  # noqa: E402


class ProtocolTests(unittest.TestCase):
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

    # -- RESP2 basics ----------------------------------------------------
    def test_simple_string_and_integer_replies(self):
        self.assertEqual(self.c.cmd("PING"), "PONG")
        self.assertEqual(self.c.cmd("SET", "proto:k", "v"), "OK")
        self.assertEqual(self.c.cmd("INCR", "proto:n"), 1)
        self.assertIsInstance(self.c.cmd("DBSIZE"), int)

    def test_bulk_string_with_crlf_and_binary(self):
        payload = "line1\r\nline2\x00tail"
        self.assertEqual(self.c.cmd("SET", "proto:bin", payload), "OK")
        self.assertEqual(self.c.cmd("GET", "proto:bin"), payload)
        raw = self.c.cmd_bytes("GET", "proto:bin")
        self.assertEqual(raw, payload.encode("latin-1"))

    def test_large_value_roundtrip(self):
        big = "x" * (1024 * 1024)
        self.assertEqual(self.c.cmd("SET", "proto:big", big), "OK")
        self.assertEqual(len(self.c.cmd("GET", "proto:big")), 1024 * 1024)
        self.assertEqual(self.c.cmd("STRLEN", "proto:big"), 1024 * 1024)

    def test_nil_bulk_and_null_array(self):
        self.assertIsNone(self.c.cmd("GET", "proto:missing"))
        self.assertIsNone(self.c.cmd("LPOP", "proto:missing"))

    def test_inline_commands(self):
        self.c.send_raw("PING\r\n")
        self.assertEqual(self.c.read_reply(), "PONG")
        self.c.send_raw("SET inline key\r\n")
        self.assertEqual(self.c.read_reply(), "OK")
        self.c.send_raw("GET inline\r\n")
        self.assertEqual(self.c.read_reply(), "key")
        # quoted inline arguments
        self.c.send_raw('SET quoted "hello world"\r\n')
        self.assertEqual(self.c.read_reply(), "OK")
        self.c.send_raw("GET quoted\r\n")
        self.assertEqual(self.c.read_reply(), "hello world")

    def test_pipelined_commands(self):
        payload = b""
        for i in range(50):
            payload += encode("SET", "pipe:%d" % i, i)
        payload += encode("GET", "pipe:42")
        self.c.send_raw(payload)
        for i in range(50):
            self.assertEqual(self.c.read_reply(), "OK")
        self.assertEqual(self.c.read_reply(), "42")

    def test_command_split_across_packets(self):
        data = encode("SET", "split:k", "split-v")
        for i in range(0, len(data), 3):
            self.c.send_raw(data[i:i + 3])
            time.sleep(0.005)
        self.assertEqual(self.c.read_reply(), "OK")
        self.assertEqual(self.c.cmd("GET", "split:k"), "split-v")

    def test_empty_and_zero_multibulk_are_ignored(self):
        self.c.send_raw(b"*0\r\n")
        self.c.send_raw(encode("PING"))
        self.assertEqual(self.c.read_reply(), "PONG")

    def test_leading_newlines_are_skipped(self):
        self.c.send_raw(b"\r\n\r\n")
        self.c.send_raw(encode("PING"))
        self.assertEqual(self.c.read_reply(), "PONG")

    # -- RESP3 -------------------------------------------------------------
    def test_hello3_switches_protocol(self):
        c3 = self.srv.client()
        hello = c3.cmd("HELLO", "3")
        self.assertIsInstance(hello, dict)
        self.assertEqual(hello["server"], "credis")
        self.assertEqual(hello["proto"], 3)
        self.assertEqual(hello["mode"], "standalone")
        self.assertEqual(hello["role"], "master")
        self.assertEqual(hello["modules"], [])
        # null is "_" in RESP3
        self.assertIsNone(c3.cmd("GET", "no-such-key"))
        # HGETALL is a map in RESP3
        c3.cmd("HSET", "h3", "f1", "v1", "f2", "v2")
        self.assertEqual(c3.cmd("HGETALL", "h3"), {"f1": "v1", "f2": "v2"})
        # ZSCORE is a double reply in RESP3
        c3.cmd("ZADD", "z3", "1.5", "m")
        self.assertEqual(c3.cmd("ZSCORE", "z3", "m"), 1.5)
        # SMEMBERS is a set type
        c3.cmd("SADD", "s3", "a")
        self.assertEqual(c3.cmd("SMEMBERS", "s3"), ["a"])
        c3.close()

    def test_hello2_returns_flat_array_in_resp2(self):
        c2 = self.srv.client()
        hello = c2.cmd("HELLO", "2")
        self.assertIsInstance(hello, list)
        self.assertIn("server", hello)
        self.assertIn("credis", hello)
        self.assertEqual(c2.cmd("HGETALL", "no-such-hash"), [])
        c2.close()

    def test_hello_bad_protocol_version(self):
        r = self.c.cmd("HELLO", "9")
        self.assertIsInstance(r, Err)
        self.assertTrue(r.startswith("NOPROTO"))

    # -- negative tests ------------------------------------------------------
    def test_unknown_command_message(self):
        r = self.c.cmd("NOSUCHCMD", "a", "b")
        self.assertIsInstance(r, Err)
        self.assertTrue(r.startswith("ERR unknown command 'NOSUCHCMD', with args beginning with: 'a' 'b'"))

    def test_wrong_arity_message(self):
        r = self.c.cmd("GET")
        self.assertIsInstance(r, Err)
        self.assertEqual(r, "ERR wrong number of arguments for 'get' command")

    def test_wrongtype_on_string_key(self):
        self.c.cmd("SET", "wt", "x")
        r = self.c.cmd("LPUSH", "wt", "a")
        self.assertIsInstance(r, Err)
        self.assertTrue(r.startswith("WRONGTYPE"))
        r2 = self.c.cmd("GET", "wt")  # unchanged
        self.assertEqual(r2, "x")

    def test_protocol_error_invalid_multibulk_length(self):
        c = self.srv.client()
        c.send_raw(b"*abc\r\n")
        r = c.read_reply()
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("ERR Protocol error: invalid multibulk length"))
        with self.assertRaises((ProtocolError, OSError)):
            c.cmd("PING")
        c.close()

    def test_protocol_error_invalid_bulk_length(self):
        c = self.srv.client()
        c.send_raw(b"*1\r\n$-5\r\n")
        r = c.read_reply()
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("ERR Protocol error: invalid bulk length"))
        c.close()

    def test_protocol_error_missing_dollar(self):
        c = self.srv.client()
        c.send_raw(b"*2\r\n$3\r\nGET\r\n+nope\r\n")
        r = c.read_reply()
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("ERR Protocol error: expected '$'"))
        c.close()

    def test_protocol_error_unbalanced_quotes(self):
        c = self.srv.client()
        c.send_raw(b'SET key "unterminated\r\n')
        r = c.read_reply()
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("ERR Protocol error: unbalanced quotes in request"))
        c.close()

    def test_server_survives_bad_clients(self):
        for bad in (b"*abc\r\n", b"*1\r\n$-1\r\n", b"*1\r\n$999999999\r\n"):
            c = self.srv.client()
            c.send_raw(bad)
            c.close()
        # the server is still healthy
        self.assertEqual(self.c.cmd("PING"), "PONG")

    def test_error_does_not_close_connection(self):
        r1 = self.c.cmd("INCR", "notanumber")
        r2 = self.c.cmd("SET", "notanumber", "abc")
        self.assertEqual(r2, "OK")
        r3 = self.c.cmd("INCR", "notanumber")
        self.assertIsInstance(r3, Err)
        self.assertEqual(r3, "ERR value is not an integer or out of range")
        self.assertEqual(self.c.cmd("PING"), "PONG")
        self.assertEqual(r1, 1)  # created the key = 1 first

    def test_quit_closes_connection(self):
        c = self.srv.client()
        self.assertEqual(c.cmd("QUIT"), "OK")
        with self.assertRaises((ProtocolError, OSError)):
            c.cmd("PING")
        c.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
