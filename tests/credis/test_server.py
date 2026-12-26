#!/usr/bin/env python3
"""Server-level command tests for credis: INFO, CONFIG, CLIENT, COMMAND, AUTH, RESET."""
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import Err, Server  # noqa: E402


def parse_info(text):
    out = {}
    section = None
    for line in text.splitlines():
        if line.startswith("#"):
            section = line[1:].strip()
        elif ":" in line:
            k, v = line.split(":", 1)
            out[k] = v
    return out


class ServerInfoTests(unittest.TestCase):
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

    def test_ping_echo_time(self):
        c = self.c
        self.assertEqual(c.cmd("PING"), "PONG")
        self.assertEqual(c.cmd("PING", "hello"), "hello")
        self.assertEqual(c.cmd("ECHO", "abc"), "abc")
        t = c.cmd("TIME")
        self.assertEqual(len(t), 2)
        self.assertAlmostEqual(int(t[0]), int(time.time()), delta=5)

    def test_info_sections(self):
        c = self.c
        c.cmd("SET", "k", "v")
        c.cmd("GET", "k")
        c.cmd("GET", "missing")
        info = parse_info(c.cmd("INFO"))
        self.assertEqual(info["credis_version"], "1.0.0")
        self.assertEqual(info["redis_mode"], "standalone")
        self.assertEqual(info["role"], "master")
        self.assertEqual(int(info["tcp_port"]), self.srv.port)
        self.assertGreaterEqual(int(info["connected_clients"]), 1)
        self.assertGreaterEqual(int(info["total_commands_processed"]), 3)
        self.assertGreaterEqual(int(info["keyspace_hits"]), 1)
        self.assertGreaterEqual(int(info["keyspace_misses"]), 1)
        self.assertEqual(info["aof_enabled"], "0")
        self.assertIn("db0:keys=1", c.cmd("INFO", "keyspace"))
        srv = parse_info(c.cmd("INFO", "server"))
        self.assertNotIn("used_memory", srv)
        self.assertIn("used_memory", c.cmd("INFO", "memory"))
        self.assertIn("cmdstat_get", c.cmd("INFO", "all"))
        self.assertEqual(c.cmd("INFO", "nonexistent-section"), "")

    def test_config_get_set(self):
        c = self.c
        res = c.cmd("CONFIG", "GET", "appendonly")
        self.assertEqual(res, ["appendonly", "no"])
        res = c.cmd("CONFIG", "GET", "dir")
        self.assertEqual(res[0], "dir")
        self.assertEqual(res[1], self.srv.dir)
        res = c.cmd("CONFIG", "GET", "maxmemory")
        self.assertEqual(res, ["maxmemory", "0"])
        res = c.cmd("CONFIG", "GET", "nosuchparam")
        self.assertEqual(res, [])
        self.assertEqual(c.cmd("CONFIG", "SET", "appendfsync", "always"), "OK")
        self.assertEqual(c.cmd("CONFIG", "GET", "appendfsync"), ["appendfsync", "always"])
        self.assertTrue(isinstance(c.cmd("CONFIG", "SET", "nosuchparam", "1"), Err))
        self.assertTrue(isinstance(c.cmd("CONFIG", "SET", "appendfsync", "sometimes"), Err))
        self.assertTrue(isinstance(c.cmd("CONFIG", "GET"), Err))
        self.assertEqual(c.cmd("CONFIG", "SET", "appendfsync", "everysec"), "OK")

    def test_client_subcommands(self):
        c = self.c
        cid = c.cmd("CLIENT", "ID")
        self.assertIsInstance(cid, int)
        self.assertIsNone(c.cmd("CLIENT", "GETNAME"))
        self.assertEqual(c.cmd("CLIENT", "SETNAME", "tester"), "OK")
        self.assertEqual(c.cmd("CLIENT", "GETNAME"), "tester")
        self.assertTrue(isinstance(c.cmd("CLIENT", "SETNAME", "bad name"), Err))
        self.assertEqual(c.cmd("CLIENT", "SETINFO", "lib-name", "unittest"), "OK")
        info = c.cmd("CLIENT", "INFO")
        self.assertIn("name=tester", info)
        self.assertIn("db=0", info)
        listing = c.cmd("CLIENT", "LIST")
        self.assertIn("id=%d" % cid, listing)
        self.assertTrue(isinstance(c.cmd("CLIENT", "NOPE"), Err))

    def test_command_introspection(self):
        c = self.c
        count = c.cmd("COMMAND", "COUNT")
        self.assertGreater(count, 120)
        self.assertEqual(c.cmd("COMMAND", "DOCS"), [])  # a RESP2 flat map is an empty array
        info = c.cmd("COMMAND", "INFO", "get", "set", "nosuch")
        self.assertEqual(info[0][0], "get")
        self.assertEqual(info[1][0], "set")
        self.assertIsNone(info[2])
        full = c.cmd("COMMAND")
        self.assertEqual(len(full), count)
        names = {row[0] for row in full}
        for expected in ("get", "set", "zadd", "subscribe", "multi", "info", "scan"):
            self.assertIn(expected, names)

    def test_memory_usage(self):
        c = self.c
        c.cmd("SET", "mk", "value")
        self.assertGreater(c.cmd("MEMORY", "USAGE", "mk"), 0)
        self.assertIsNone(c.cmd("MEMORY", "USAGE", "nope"))
        self.assertIn("no memory problems", c.cmd("MEMORY", "DOCTOR"))

    def test_reset(self):
        c = self.c
        c.cmd("SELECT", "1")
        c.cmd("CLIENT", "SETNAME", "xx")
        c.cmd("MULTI")
        self.assertEqual(c.cmd("RESET"), "RESET")
        self.assertTrue(isinstance(c.cmd("EXEC"), Err))  # no longer in MULTI
        self.assertIsNone(c.cmd("CLIENT", "GETNAME"))
        c.cmd("SET", "k", "v")
        self.assertEqual(c.cmd("DBSIZE"), 1)  # back on db 0

    def test_monitor_sees_commands(self):
        mon = self.srv.client()
        self.assertEqual(mon.cmd("MONITOR"), "OK")
        self.c.cmd("SET", "monk", "monv")
        line = mon.read_reply()
        self.assertIn('"SET"', line)
        self.assertIn('"monk"', line)
        mon.close()

    def test_debug_sleep_and_lolwut(self):
        c = self.c
        self.assertEqual(c.cmd("DEBUG", "SLEEP", "0.01"), "OK")
        self.assertIn("credis", c.cmd("LOLWUT"))
        self.assertTrue(isinstance(c.cmd("DEBUG", "NOPE"), Err))


class AuthTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = Server("--requirepass", "s3cret")

    @classmethod
    def tearDownClass(cls):
        cls.srv.cleanup()

    def test_no_auth_required_error(self):
        c = self.srv.client()
        r = c.cmd("GET", "k")
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("NOAUTH"))
        self.assertEqual(c.cmd("PING"), Err("NOAUTH Authentication required."))
        r = c.cmd("AUTH", "wrong")
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("WRONGPASS"))
        r = c.cmd("AUTH", "someone", "s3cret")
        self.assertTrue(str(r).startswith("WRONGPASS"))
        self.assertEqual(c.cmd("AUTH", "s3cret"), "OK")
        self.assertEqual(c.cmd("SET", "k", "v"), "OK")
        self.assertEqual(c.cmd("GET", "k"), "v")
        c.close()

    def test_auth_via_hello(self):
        c = self.srv.client()
        r = c.cmd("HELLO", "3", "AUTH", "default", "s3cret", "SETNAME", "authed")
        self.assertIsInstance(r, dict)
        self.assertEqual(r["proto"], 3)
        self.assertEqual(c.cmd("CLIENT", "GETNAME"), "authed")
        c.close()

    def test_unauthenticated_hello_fails(self):
        c = self.srv.client()
        r = c.cmd("HELLO", "3")
        self.assertIsInstance(r, Err)
        self.assertTrue(str(r).startswith("NOAUTH"))
        c.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
