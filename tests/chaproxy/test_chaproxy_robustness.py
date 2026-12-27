"""Robustness tests for chaproxy: malformed upstreams, fuzzed client
requests and abrupt client disconnects."""
import os
import random
import socket
import sys
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import helpers as H  # noqa: E402


class RawUpstream:
    """A raw TCP server that answers every request with fixed bytes."""

    def __init__(self, payload):
        self.payload = payload
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        self.addr = "127.0.0.1:%d" % self.port
        self._stop = False
        self.thread = threading.Thread(target=self._loop, daemon=True)
        self.thread.start()

    def _loop(self):
        self.sock.settimeout(0.2)
        while not self._stop:
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            threading.Thread(target=self._serve, args=(conn,), daemon=True).start()

    def _serve(self, conn):
        try:
            conn.recv(65536)
            if self.payload:
                conn.sendall(self.payload)
        except OSError:
            pass
        finally:
            conn.close()

    def close(self):
        self._stop = True
        try:
            self.sock.close()
        except OSError:
            pass


class RobustnessTests(unittest.TestCase):
    def _proxy_for(self, upstream, extra=()):
        port = H.free_port()
        cfg = H.make_config(port, [{"name": "up", "servers": [upstream]}],
                            extra_lines=["health_check_interval_ms 0", "response_timeout_ms 500"] + list(extra))
        return H.ProxyProc(cfg, port=port), port

    def test_garbage_upstream_returns_502_and_proxy_stays_alive(self):
        up = RawUpstream(b"NOT HTTP GARBAGE\r\n\r\n")
        proxy, port = self._proxy_for(up.addr)
        try:
            st, _, body = H.http_request(port, "GET", "/x")
            self.assertEqual(st, 502)
            self.assertIn(b"malformed upstream", body)
            st2, _, _ = H.http_request(port, "GET", "/y")
            self.assertEqual(st2, 502)
            self.assertTrue(H.pid_alive(proxy.proc))
        finally:
            proxy.stop()
            up.close()

    def test_upstream_closing_without_response_returns_502(self):
        up = RawUpstream(b"")
        proxy, port = self._proxy_for(up.addr)
        try:
            st, _, body = H.http_request(port, "GET", "/x")
            self.assertEqual(st, 502)
            self.assertIn(b"without a response", body)
            self.assertTrue(H.pid_alive(proxy.proc))
        finally:
            proxy.stop()
            up.close()

    def test_malformed_chunked_and_oversized_content_length_do_not_hang(self):
        payloads = [
            b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZZ\r\nabc\r\n0\r\n\r\n",
            b"HTTP/1.1 200 OK\r\nContent-Length: 999999999\r\n\r\nshort",
        ]
        for payload in payloads:
            up = RawUpstream(payload)
            proxy, port = self._proxy_for(up.addr)
            try:
                out = H.raw_exchange(port, b"GET /x HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n",
                                     timeout=2.0, read_until_close=True)
                self.assertIn(b"HTTP/1.1 200 OK", out)
                self.assertIsNone(proxy.proc.poll())
                # a second request still gets a bounded response quickly
                start = time.time()
                out2 = H.raw_exchange(port, b"GET /y HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n",
                                      timeout=2.0, read_until_close=True)
                self.assertLess(time.time() - start, 3.0)
                self.assertTrue(out2)
            finally:
                proxy.stop()
                up.close()

    def test_seeded_fuzz_requests_never_kill_proxy(self):
        up = H.Upstream("ok")
        proxy, port = self._proxy_for(up.addr)
        rng = random.Random(20261227)
        try:
            for _ in range(40):
                data = bytes(rng.randrange(256) for _ in range(rng.randint(1, 80)))
                try:
                    s = socket.create_connection(("127.0.0.1", port), timeout=2)
                    s.sendall(data)
                    s.close()
                except OSError:
                    pass
            st, _, _ = H.http_request(port, "GET", "/hello")
            self.assertEqual(st, 200)
            self.assertIsNone(proxy.proc.poll())
        finally:
            proxy.stop()
            up.close()

    def test_client_aborts_mid_request_and_proxy_recovers(self):
        up = H.Upstream("ok")
        proxy, port = self._proxy_for(up.addr)
        try:
            for _ in range(5):
                s = socket.create_connection(("127.0.0.1", port), timeout=3)
                s.sendall(b"GET / HTTP/1.1\r\nHost: x\r\n")
                s.close()
            for _ in range(3):
                s = socket.create_connection(("127.0.0.1", port), timeout=3)
                s.sendall(b"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 50\r\n\r\nabc")
                s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER,
                             __import__("struct").pack("ii", 1, 0))
                s.close()
            st, _, body = H.http_request(port, "GET", "/after")
            self.assertEqual(st, 200)
            self.assertIn(b'"path": "/after"', body)
        finally:
            proxy.stop()
            up.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
