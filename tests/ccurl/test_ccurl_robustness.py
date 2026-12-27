"""Malformed-response, connection-reset and TLS failure tests for ccurl.

Each case spins up a raw TCP server that sends a malformed or abrupt reply and
asserts ccurl exits with the curl-compatible error code without hanging.
"""
import os
import socket
import struct
import subprocess
import threading
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "apps", "ccurl", "bin", "ccurl")


class RawServer:
    def __init__(self, payload=None, close_reset=False, delay=0.0):
        self.payload = payload
        self.close_reset = close_reset
        self.delay = delay
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.port = self.sock.getsockname()[1]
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


def curl(*args, timeout=10):
    return subprocess.run([BIN, "-sS", *args], capture_output=True, text=True, timeout=timeout)


class MalformedResponseTests(unittest.TestCase):
    def _check(self, payload, expect_codes, close_reset=False):
        srv = RawServer(payload, close_reset=close_reset)
        try:
            start = time.time()
            p = curl("--max-time", "3", "http://127.0.0.1:%d/x" % srv.port)
            elapsed = time.time() - start
            self.assertIn(p.returncode, expect_codes,
                          "rc=%d err=%r out=%r" % (p.returncode, p.stderr, p.stdout))
            self.assertLess(elapsed, 3.0, "ccurl hung on malformed response")
            self.assertEqual(p.stdout, "")
            return p
        finally:
            srv.close()

    def test_garbage_status_line_returns_receive_error(self):
        p = self._check(b"NOTHTTP junk\r\n\r\n", (56,))
        self.assertIn("(56)", p.stderr)

    def test_empty_reply_returns_52(self):
        p = self._check(b"", (52,))
        self.assertIn("(52)", p.stderr)

    def test_truncated_body_returns_18(self):
        p = self._check(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nabc", (18,))
        self.assertIn("(18)", p.stderr)

    def test_malformed_chunked_body_returns_56(self):
        self._check(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZZ\r\nabc\r\n0\r\n\r\n", (56,))

    def test_connection_reset_returns_56(self):
        self._check(None, (56,), close_reset=True)

    def test_truncated_headers_return_56(self):
        self._check(b"HTTP/1.1 200 OK\r\nX-Big: ", (56,))

    def test_connection_refused_returns_7(self):
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
        s.close()
        p = curl("http://127.0.0.1:%d/x" % port)
        self.assertEqual(p.returncode, 7, p.stderr)

    def test_invalid_urls_return_3(self):
        for url in ["http://", "http:///nohost", "http://[::bad"]:
            p = curl(url)
            self.assertEqual(p.returncode, 3, (url, p.returncode, p.stderr))

    def test_unsupported_scheme_returns_1(self):
        p = curl("ftp://example.com/x")
        self.assertEqual(p.returncode, 1, p.stderr)

    def test_tls_handshake_against_plain_server_fails_cleanly(self):
        srv = RawServer(b"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n")
        try:
            p = curl("--max-time", "3", "https://127.0.0.1:%d/x" % srv.port)
            self.assertNotEqual(p.returncode, 0)
            self.assertIn(p.returncode, (7, 35, 56, 52), p.stderr)
        finally:
            srv.close()

    def test_stalled_server_times_out_and_does_not_hang(self):
        srv = RawServer(delay=3.0, payload=b"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n")
        try:
            start = time.time()
            p = curl("-m", "0.3", "http://127.0.0.1:%d/x" % srv.port)
            elapsed = time.time() - start
            self.assertEqual(p.returncode, 28, p.stderr)
            self.assertLess(elapsed, 1.5)
        finally:
            srv.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
