"""Hardening tests for cnginx: slow clients, abrupt disconnects and seeded
request fuzzing against a real server process."""
import os
import random
import socket
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_cnginx as T  # noqa: E402


def raw(port, payload, timeout=2.0):
    s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
    try:
        s.settimeout(timeout)
        s.sendall(payload)
        out = b""
        try:
            while True:
                chunk = s.recv(4096)
                if not chunk:
                    break
                out += chunk
                if b"\r\n\r\n" in out and len(out) > 16:
                    break
        except socket.timeout:
            pass
        return out
    finally:
        s.close()


def make_conf(port):
    return T.basic_conf(port).replace("keepalive_timeout 5s;", "keepalive_timeout 1s;")


def test_partial_request_is_closed_after_keepalive_timeout():
    port = T.free_port()
    with T.NG(make_conf(port), [port], T.basic_files()):
        s = socket.create_connection(("127.0.0.1", port), timeout=5)
        s.sendall(b"GET / HTTP/1.1\r\nHost: x\r\n")
        t0 = time.time()
        s.settimeout(4)
        data = s.recv(64)
        elapsed = time.time() - t0
        s.close()
        assert data == b"", data
        assert elapsed < 3.0, elapsed
        st, _, _ = T.get(port, "/index.html")
        assert st == 200


def test_client_disconnect_mid_body_does_not_break_server():
    port = T.free_port()
    with T.NG(make_conf(port), [port], T.basic_files()):
        for _ in range(5):
            s = socket.create_connection(("127.0.0.1", port), timeout=3)
            s.sendall(b"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 100000\r\n\r\n" + b"A" * 10)
            s.close()
        st, _, body = T.get(port, "/index.html")
        assert st == 200


def test_seeded_fuzz_requests_never_kill_server():
    rng = random.Random(20261227)
    port = T.free_port()
    with T.NG(make_conf(port), [port], T.basic_files()):
        for _ in range(80):
            payload = bytes(rng.randrange(256) for _ in range(rng.randint(1, 64))) + b"\r\n\r\n"
            try:
                raw(port, payload, timeout=1.0)
            except OSError:
                pass
        st, hdrs, body = T.get(port, "/index.html")
        assert st == 200


def test_truncated_method_and_version_lines_get_400():
    port = T.free_port()
    with T.NG(make_conf(port), [port], T.basic_files()):
        cases = [
            b"G\r\n\r\n",
            b"GET\r\n\r\n",
            b"GET /\r\n\r\n",
            b"GET / HTTP/9.9\r\nHost: x\r\n\r\n",
            b"GET / HTTP/1.1\r\nHost: x\r\nContent-Length: abc\r\n\r\n",
            b"GET / HTTP/1.1\r\nHost: x\r\nContent-Length: -5\r\n\r\n",
        ]
        for req in cases:
            data = raw(port, req)
            assert data.startswith(b"HTTP/1.1 400"), (req, data[:60])
        st, _, _ = T.get(port, "/index.html")
        assert st == 200


def test_many_idle_connections_do_not_block_new_requests():
    port = T.free_port()
    with T.NG(make_conf(port), [port], T.basic_files()):
        idle = []
        try:
            for _ in range(10):
                s = socket.create_connection(("127.0.0.1", port), timeout=3)
                idle.append(s)
            st, _, _ = T.get(port, "/index.html")
            assert st == 200
        finally:
            for s in idle:
                s.close()
