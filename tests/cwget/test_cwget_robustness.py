"""Malformed HTTP, abrupt-close and URL-error tests for cwget.

All servers are local raw TCP sockets; no external network is used.
"""
import os
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "apps", "cwget", "bin", "cwget")


class RawServer:
    def __init__(self, payload=b"", close_reset=False, delay=0.0):
        self.payload = payload
        self.close_reset = close_reset
        self.delay = delay
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        self._stop = False
        threading.Thread(target=self._loop, daemon=True).start()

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
            conn.settimeout(1.0)
            try:
                conn.recv(65536)
            except OSError:
                pass
            if self.delay:
                time.sleep(self.delay)
            if self.close_reset:
                conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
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


def cwget(*args, timeout=15, cwd=None):
    return subprocess.run([BIN, "-q", "--tries", "1", "--retry-delay", "0", *args],
                          capture_output=True, text=True, timeout=timeout, cwd=cwd)


class RobustnessTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="cwget-robust-")

    def _fetch(self, server, name="out.bin"):
        target = os.path.join(self.tmp, name)
        start = time.time()
        p = cwget("--timeout", "2", "-O", target,
                  "http://127.0.0.1:%d/%s" % (server.port, name))
        elapsed = time.time() - start
        self.assertLess(elapsed, 5.0, "cwget hung")
        return p, target

    def test_garbage_response_returns_network_error(self):
        srv = RawServer(b"NOT HTTP JUNK\r\n\r\n")
        try:
            p, target = self._fetch(srv)
            self.assertEqual(p.returncode, 4, p.stderr)
            self.assertIn("HTTP/0.9", p.stderr)
            self.assertFalse(os.path.getsize(target) if os.path.exists(target) else False)
        finally:
            srv.close()

    def test_empty_response_returns_network_error(self):
        srv = RawServer(b"")
        try:
            p, _ = self._fetch(srv, "empty")
            self.assertEqual(p.returncode, 4, p.stderr)
            self.assertIn("Empty reply", p.stderr)
        finally:
            srv.close()

    def test_truncated_body_is_reported_as_network_error(self):
        srv = RawServer(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nabc")
        try:
            p, target = self._fetch(srv, "trunc")
            self.assertEqual(p.returncode, 4, p.stderr)
            self.assertTrue("remaining" in p.stderr or "missing" in p.stderr, p.stderr)
            # only the received prefix may exist; no success line is printed
            if os.path.exists(target):
                self.assertLessEqual(os.path.getsize(target), 3)
        finally:
            srv.close()

    def test_connection_reset_returns_network_error(self):
        srv = RawServer(close_reset=True)
        try:
            p, _ = self._fetch(srv, "reset")
            self.assertEqual(p.returncode, 4, p.stderr)
        finally:
            srv.close()

    def test_connection_refused_returns_network_error(self):
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
        s.close()
        target = os.path.join(self.tmp, "refused")
        p = cwget("-O", target, "http://127.0.0.1:%d/x" % port)
        self.assertEqual(p.returncode, 4, p.stderr)
        self.assertFalse(os.path.exists(target) and os.path.getsize(target) > 0)

    def test_oversized_response_headers_do_not_break_valid_body(self):
        payload = b"HTTP/1.1 200 OK\r\nX-Big: " + b"a" * 100000 + b"\r\nContent-Length: 4\r\n\r\nbody"
        srv = RawServer(payload)
        try:
            p, target = self._fetch(srv, "bigheader")
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertEqual(open(target, "rb").read(), b"body")
        finally:
            srv.close()

    def test_stalled_server_times_out_with_network_error(self):
        srv = RawServer(delay=3.0, payload=b"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n")
        try:
            start = time.time()
            p, _ = self._fetch(srv, "stall")
            self.assertEqual(p.returncode, 4, p.stderr)
            self.assertLess(time.time() - start, 2.5)
        finally:
            srv.close()

    def test_invalid_scheme_and_missing_host_errors(self):
        for url in ["ftp://example.com/x", "notaurl"]:
            p = cwget(url, cwd=self.tmp)
            self.assertEqual(p.returncode, 2, (url, p.returncode, p.stderr))
            self.assertIn("not an http:// or https:// URL", p.stderr)
        p = cwget("http://", cwd=self.tmp)
        self.assertEqual(p.returncode, 4, p.stderr)
        self.assertIn("No host", p.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
