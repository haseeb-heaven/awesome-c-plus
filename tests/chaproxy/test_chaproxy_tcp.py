"""TCP-mode load balancer tests for chaproxy."""
import hashlib
import json
import os
import socket
import sys
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import helpers as H  # noqa: E402


def echo_roundtrip(port, payload, timeout=5.0, half_close=False):
    s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
    try:
        s.settimeout(timeout)
        s.sendall(payload)
        s.shutdown(socket.SHUT_WR)
        chunks = []
        while True:
            data = s.recv(65536)
            if not data:
                break
            chunks.append(data)
        return b"".join(chunks)
    finally:
        s.close()


class TcpProxyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.a = H.TcpServer("a", mode="echo")
        cls.b = H.TcpServer("b", mode="echo")
        cls.port = H.free_port()
        cls.stats_port = H.free_port()
        cfg = H.make_config(
            cls.port, [{"name": "echo", "servers": [cls.a.addr, cls.b.addr]}],
            mode="tcp", stats_port=cls.stats_port, retries=1, routes=[],
            extra_lines=["health_check_interval_ms 0"])
        cls.proxy = H.ProxyProc(cfg, port=cls.port)

    @classmethod
    def tearDownClass(cls):
        cls.proxy.stop()
        cls.a.close()
        cls.b.close()

    def test_round_robin_over_tcp(self):
        names = []
        for _ in range(4):
            reply = echo_roundtrip(self.port, b"hello")
            name, _, rest = reply.partition(b":")
            self.assertEqual(rest, b"hello")
            names.append(name.decode())
        # round-robin alternates; the shared proxy may start on either server
        self.assertEqual(set(names), {"a", "b"})
        for i in range(len(names) - 1):
            self.assertNotEqual(names[i], names[i + 1], names)

    def test_large_payload_integrity(self):
        payload = os.urandom(256 * 1024)
        reply = echo_roundtrip(self.port, payload, timeout=10)
        name, _, rest = reply.partition(b":")
        self.assertIn(name, (b"a", b"b"))
        self.assertEqual(len(rest), len(payload))
        self.assertEqual(hashlib.sha256(rest).hexdigest(), hashlib.sha256(payload).hexdigest())

    def test_bidirectional_streaming_many_messages(self):
        s = socket.create_connection(("127.0.0.1", self.port), timeout=5)
        try:
            s.settimeout(5)
            first = True
            for i in range(20):
                msg = ("message-%d" % i).encode()
                s.sendall(msg)
                buf = b""
                while len(buf) < len(msg):
                    chunk = s.recv(4096)
                    self.assertTrue(chunk)
                    buf += chunk
                if first:
                    name, _, buf = buf.partition(b":")
                    self.assertIn(name, (b"a", b"b"))
                    first = False
                self.assertEqual(buf, msg)
        finally:
            s.close()

    def test_half_close_propagates(self):
        reply = echo_roundtrip(self.port, b"final", half_close=True)
        name, _, rest = reply.partition(b":")
        self.assertIn(name, (b"a", b"b"))
        self.assertEqual(rest, b"final")

    def test_stats_for_tcp_mode(self):
        echo_roundtrip(self.port, b"stats-probe")
        status, _, body = H.http_request(self.stats_port, "GET", "/stats.json")
        self.assertEqual(status, 200)
        stats = json.loads(body)
        self.assertEqual(stats["mode"], "tcp")
        self.assertGreaterEqual(stats["tcp"]["connections"], 1)
        self.assertGreaterEqual(stats["tcp"]["failures"], 0)
        self.assertGreaterEqual(stats["bytes"]["tcp_client_to_upstream"], 11)
        self.assertEqual(stats["pools"][0]["name"], "echo")
        _, _, text = H.http_request(self.stats_port, "GET", "/stats")
        self.assertIn(b"connections:", text)
        _, _, metrics = H.http_request(self.stats_port, "GET", "/metrics")
        self.assertIn(b'chaproxy_bytes_total{direction="tcp_up"}', metrics)
        self.assertIn(b"chaproxy_server_healthy{pool=\"echo\"", metrics)


class TcpTimeoutTests(unittest.TestCase):
    def test_idle_timeout_closes_connection(self):
        echo = H.TcpServer("echo", mode="echo")
        port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "echo", "servers": [echo.addr]}], mode="tcp", routes=[],
            extra_lines=["idle_timeout_ms 250", "health_check_interval_ms 0"])
        proxy = H.ProxyProc(cfg, port=port)
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=3)
            try:
                s.settimeout(3)
                s.sendall(b"ping")
                self.assertEqual(s.recv(64), b"echo:ping")
                time.sleep(0.6)
                self.assertEqual(s.recv(64), b"")
            finally:
                s.close()
        finally:
            proxy.stop()
            echo.close()


class TcpBalancingTests(unittest.TestCase):
    def test_least_connections_over_tcp(self):
        hold = H.TcpServer("hold", mode="hold")
        echo = H.TcpServer("echo", mode="echo")
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "echo", "servers": [hold.addr, echo.addr]}],
            mode="tcp", algorithm="least_connections", stats_port=stats_port,
            routes=[], extra_lines=["health_check_interval_ms 0"])
        proxy = H.ProxyProc(cfg, port=port)
        try:
            # first connection lands on the hold server and stays open
            busy = socket.create_connection(("127.0.0.1", port), timeout=3)
            try:
                busy.sendall(b"hold-connection")
                time.sleep(0.15)
                # the next two connections must avoid the busy server
                for _ in range(2):
                    reply = echo_roundtrip(port, b"fast")
                    self.assertTrue(reply.startswith(b"echo:"), reply[:30])
                    self.assertEqual(reply[len(b"echo:"):], b"fast")
            finally:
                busy.close()
            stats = proxy.stats(stats_port)
            self.assertEqual(stats["pools"][0]["algorithm"], "least_connections")
        finally:
            proxy.stop()
            hold.close()
            echo.close()


class TcpFailoverTests(unittest.TestCase):
    def test_failover_to_live_server(self):
        live = H.TcpServer("live", mode="echo")
        dead = H.dead_port()
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "echo", "servers": ["127.0.0.1:%d" % dead, live.addr]}],
            mode="tcp", retries=1, stats_port=stats_port, routes=[],
            extra_lines=["health_check_interval_ms 0"])
        proxy = H.ProxyProc(cfg, port=port)
        try:
            for _ in range(4):
                reply = echo_roundtrip(port, b"failover")
                self.assertEqual(reply, b"live:failover")
            stats = proxy.stats(stats_port)
            self.assertGreaterEqual(stats["requests"]["retries"], 1)
            self.assertGreaterEqual(stats["tcp"]["failures"], 1)
            dead_server = stats["pools"][0]["servers"][0]
            self.assertGreaterEqual(dead_server["failures"], 1)
        finally:
            proxy.stop()
            live.close()

    def test_all_servers_down_closes_client(self):
        d1 = H.dead_port()
        d2 = H.dead_port()
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "echo", "servers": ["127.0.0.1:%d" % d1,
                                                "127.0.0.1:%d" % d2]}],
            mode="tcp", retries=1, stats_port=stats_port, routes=[],
            extra_lines=["health_check_interval_ms 0"])
        proxy = H.ProxyProc(cfg, port=port)
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=3)
            try:
                s.settimeout(3)
                s.sendall(b"anyone?")
                try:
                    data = s.recv(64)
                except ConnectionResetError:
                    data = b""
                self.assertEqual(data, b"")
            finally:
                s.close()
            time.sleep(0.1)
            stats = proxy.stats(stats_port)
            self.assertGreaterEqual(stats["tcp"]["failures"], 2)
            self.assertGreaterEqual(stats["requests"]["failed"], 1)
        finally:
            proxy.stop()

    def test_drop_server_fails_over(self):
        dropper = H.TcpServer("drop", mode="drop")
        live = H.TcpServer("live", mode="echo")
        port = H.free_port()
        stats_port = H.free_port()
        cfg = H.make_config(
            port, [{"name": "echo", "servers": [dropper.addr, live.addr]}],
            mode="tcp", retries=1, stats_port=stats_port, routes=[],
            extra_lines=["health_check_interval_ms 0"])
        proxy = H.ProxyProc(cfg, port=port)
        try:
            # a server that accepts and immediately closes is a valid TCP
            # connect, so the relay ends cleanly (empty reply) for that
            # connection; the healthy upstream still receives traffic and the
            # proxy never hangs on the half-dead connection.
            first = echo_roundtrip(port, b"one")
            second = echo_roundtrip(port, b"two")
            replies = [first, second]
            self.assertTrue(any(r.startswith(b"live:") for r in replies), replies)
            for r in replies:
                self.assertIn(r, (b"", b"live:one", b"live:two"))
            # the proxy is still healthy and serving stats
            status, _, _ = H.http_request(stats_port, "GET", "/health")
            self.assertEqual(status, 200)
        finally:
            proxy.stop()
            dropper.close()
            live.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
