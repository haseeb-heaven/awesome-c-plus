"""End-to-end tests for stillroom — the minimal HTTP/1.1 JSON backend.

Each test starts the real binary on a free localhost port, speaks HTTP over a
socket (and http.client), then stops it.

Run:  python3 -m pytest tests/stillroom-backend -q
"""
import http.client
import json
import os
import socket
import subprocess
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "compilers-infra" / "stillroom-backend"
BIN = PROJECT / "bin" / "stillroom"
ROUTES = {
    "GET /": 200, "GET /health": 200, "GET /api/items": 200, "POST /api/items": 201,
    "GET /api/items/1": 200, "GET /api/items/999": 404, "DELETE /api/items/999": 404,
    "GET /api/bench": 200, "GET /api/stats": 200, "GET /nope": 404, "PUT /api/items": 405,
}

_memo = {}


def binary():
    if "path" in _memo:
        return _memo["path"]
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    _memo["path"] = BIN
    return BIN


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Server:
    def __init__(self):
        self.port = free_port()
        self.proc = subprocess.Popen([str(binary()), str(self.port)],
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        deadline = time.time() + 5
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise AssertionError(f"stillroom exited early: {self.proc.stdout.read()}")
            try:
                with socket.create_connection(("127.0.0.1", self.port), timeout=0.2):
                    return
            except OSError:
                time.sleep(0.02)
        raise AssertionError("stillroom did not start listening")

    def request(self, method, path, body=None, headers=None):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        hdrs = {"Accept": "application/json"}
        data = None
        if body is not None:
            data = json.dumps(body).encode()
            hdrs["Content-Type"] = "application/json"
        if headers:
            hdrs.update(headers)
        conn.request(method, path, body=data, headers=hdrs)
        resp = conn.getresponse()
        raw = resp.read()
        out = (resp.status, dict(resp.getheaders()), raw)
        conn.close()
        return out

    def json(self, method, path, body=None):
        status, headers, raw = self.request(method, path, body)
        assert headers.get("Content-Type") == "application/json"
        return status, json.loads(raw)

    def raw(self, text, read_all=False):
        with socket.create_connection(("127.0.0.1", self.port), timeout=5) as s:
            s.sendall(text.encode())
            s.settimeout(2)
            data = b""
            while True:
                try:
                    chunk = s.recv(65536)
                except socket.timeout:
                    break
                if not chunk:
                    break
                data += chunk
                if not read_all and b"\r\n\r\n" in data:
                    head, _, body = data.partition(b"\r\n\r\n")
                    cl = 0
                    for line in head.split(b"\r\n"):
                        if line.lower().startswith(b"content-length:"):
                            cl = int(line.split(b":")[1])
                    if len(body) >= cl:
                        break
            return data

    def stop(self):
        if self.proc is None:
            return
        self.proc.terminate()
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        self.proc = None


@pytest.fixture
def server():
    s = Server()
    yield s
    s.stop()


# --------------------------------------------------------------------------
# routing
# --------------------------------------------------------------------------

def test_health(server):
    status, body = server.json("GET", "/health")
    assert status == 200
    assert body["status"] == "ok" and body["uptime_ms"] >= 0


def test_index_lists_routes(server):
    status, body = server.json("GET", "/")
    assert status == 200
    assert body["service"] == "stillroom"
    assert "GET /api/items" in body["routes"] and "POST /api/items" in body["routes"]


def test_unknown_route_is_json_404(server):
    status, body = server.json("GET", "/nope")
    assert status == 404 and body["error"] == "not found" and body["status"] == 404


def test_method_not_allowed(server):
    status, body = server.json("PUT", "/api/items")
    assert status == 405 and "method not allowed" in body["error"]
    status, body = server.json("POST", "/health")
    assert status == 405


def test_content_type_and_length_headers(server):
    status, headers, raw = server.request("GET", "/health")
    assert status == 200
    assert headers["Content-Type"] == "application/json"
    assert int(headers["Content-Length"]) == len(raw)
    assert headers["Server"] == "stillroom"


# --------------------------------------------------------------------------
# items CRUD
# --------------------------------------------------------------------------

def test_items_crud(server):
    status, body = server.json("GET", "/api/items")
    assert status == 200 and body == {"items": [], "count": 0}

    status, body = server.json("POST", "/api/items", {"name": "widget", "value": 42})
    assert status == 201
    item = body["created"]
    assert item["id"] == 1 and item["name"] == "widget" and item["value"] == 42
    assert item["created_ms"] > 0

    status, body = server.json("POST", "/api/items", {"name": "gadget"})
    assert status == 201 and body["created"]["value"] == 0

    status, body = server.json("GET", "/api/items")
    assert body["count"] == 2 and [i["name"] for i in body["items"]] == ["widget", "gadget"]

    status, body = server.json("GET", "/api/items/1")
    assert status == 200 and body["item"]["name"] == "widget" and body["item"]["value"] == 42

    status, body = server.json("DELETE", "/api/items/1")
    assert status == 200 and body["deleted"] is True
    status, body = server.json("GET", "/api/items/1")
    assert status == 404 and "not found" in body["error"]
    status, body = server.json("DELETE", "/api/items/1")
    assert status == 404

    status, body = server.json("GET", "/api/items")
    assert body["count"] == 1 and body["items"][0]["name"] == "gadget"


def test_create_item_validation(server):
    status, body = server.json("POST", "/api/items", {"value": 1})
    assert status == 400 and "name" in body["error"]
    status, body = server.json("POST", "/api/items", {"name": "x", "value": -7})
    assert status == 201 and body["created"]["value"] == -7
    status, body = server.json("GET", "/api/items/abc")
    assert status == 404


def test_item_name_is_bounded(server):
    status, body = server.json("POST", "/api/items", {"name": "n" * 200, "value": 1})
    assert status == 201
    assert len(body["created"]["name"]) == 63


def test_bench_endpoint(server):
    status, body = server.json("GET", "/api/bench?n=20000")
    assert status == 200
    assert body["n"] == 20000
    assert body["elapsed_us"] >= 1
    assert body["ops_per_sec"] > 0
    assert isinstance(body["checksum"], int)
    status, body = server.json("GET", "/api/bench")
    assert status == 200 and body["n"] == 100000  # default
    status, body = server.json("GET", "/api/bench?n=5")
    assert body["n"] == 5


def test_stats_reports_arena_usage(server):
    server.json("GET", "/health")
    server.json("POST", "/api/items", {"name": "a", "value": 1})
    status, body = server.json("GET", "/api/stats")
    assert status == 200
    assert body["requests"] >= 3
    assert body["pid"] == server.proc.pid
    arena = body["arena"]
    assert arena["capacity"] == 65536
    assert arena["resets"] == body["requests"]
    assert 0 < arena["high_water"] <= arena["capacity"]
    assert arena["overflows"] == 0
    # the arena is reset per request: only the current request's bytes are live
    assert arena["used_now"] < 1024


def test_arena_is_reused_not_grown(server):
    for i in range(50):
        server.json("POST", "/api/items", {"name": f"item-{i}", "value": i})
    status, body = server.json("GET", "/api/stats")
    arena = body["arena"]
    assert arena["resets"] >= 50
    assert arena["high_water"] < 8192          # never grows with request count
    assert arena["overflows"] == 0


# --------------------------------------------------------------------------
# HTTP behaviour
# --------------------------------------------------------------------------

def test_keep_alive_reuses_one_connection(server):
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        f = s.makefile("rb")
        for i in range(10):
            s.sendall(b"GET /health HTTP/1.1\r\nHost: t\r\n\r\n")
            status = f.readline()
            assert status.startswith(b"HTTP/1.1 200")
            headers = {}
            while True:
                line = f.readline()
                if line == b"\r\n":
                    break
                k, v = line.decode().split(": ", 1)
                headers[k] = v.strip()
            assert headers["Connection"] == "keep-alive"
            body = json.loads(f.read(int(headers["Content-Length"])))
            assert body["status"] == "ok"


def test_connection_close_is_honoured(server):
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        s.sendall(b"GET /health HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
        data = b""
        while True:
            chunk = s.recv(4096)
            if not chunk:
                break
            data += chunk
    assert data.startswith(b"HTTP/1.1 200 OK")
    assert b"Connection: close" in data


def test_http_10_defaults_to_close(server):
    data = server.raw("GET /health HTTP/1.0\r\n\r\n", read_all=True)
    assert b"HTTP/1.1 200 OK" in data and b"Connection: close" in data


def test_pipelined_requests(server):
    req = b"GET /health HTTP/1.1\r\nHost: t\r\n\r\n"
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        s.sendall(req + req + req)
        s.settimeout(1.0)
        data = b""
        while data.count(b"HTTP/1.1 200 OK") < 3:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
    assert data.count(b"HTTP/1.1 200 OK") == 3


def test_post_body_split_across_packets(server):
    body = b'{"name":"split","value":7}'
    head = b"POST /api/items HTTP/1.1\r\nHost: t\r\nContent-Length: " + str(len(body)).encode() + b"\r\n\r\n"
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        s.sendall(head)
        time.sleep(0.05)
        s.sendall(body)
        s.settimeout(2.0)
        data = s.recv(65536)
    assert data.startswith(b"HTTP/1.1 201 Created")
    assert b'"name":"split"' in data


def test_many_concurrent_connections(server):
    conns = [socket.create_connection(("127.0.0.1", server.port), timeout=5) for _ in range(24)]
    try:
        for c in conns:
            c.sendall(b"GET /health HTTP/1.1\r\nHost: t\r\n\r\n")
        for c in conns:
            c.settimeout(2)
            data = b""
            while b"}" not in data:
                chunk = c.recv(4096)
                if not chunk:
                    break
                data += chunk
            assert data.startswith(b"HTTP/1.1 200 OK"), data[:60]
    finally:
        for c in conns:
            c.close()


def test_malformed_request_line(server):
    data = server.raw("BOGUS\r\n\r\n", read_all=True)
    assert data.startswith(b"HTTP/1.1 400")


def test_oversized_body_is_rejected(server):
    head = b"POST /api/items HTTP/1.1\r\nHost: t\r\nContent-Length: 100000\r\n\r\n"
    data = server.raw(head.decode(), read_all=True)
    assert data.startswith(b"HTTP/1.1 413")


def test_hundreds_of_requests_on_one_connection(server):
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        f = s.makefile("rb")
        for i in range(300):
            s.sendall(b"GET /api/health HTTP/1.1\r\nHost: t\r\n\r\n" if False else
                      b"GET /health HTTP/1.1\r\nHost: t\r\n\r\n")
            assert f.readline().startswith(b"HTTP/1.1 200")
            cl = 0
            while True:
                line = f.readline()
                if line == b"\r\n":
                    break
                if line.lower().startswith(b"content-length:"):
                    cl = int(line.split(b":")[1])
            f.read(cl)
    status, body = server.json("GET", "/api/stats")
    assert body["requests"] >= 300


# --------------------------------------------------------------------------
# process lifecycle
# --------------------------------------------------------------------------

def test_cli_validation():
    p = subprocess.run([str(binary())], capture_output=True, text=True)
    assert p.returncode == 2 and "usage: stillroom" in p.stdout
    p = subprocess.run([str(binary()), "notaport"], capture_output=True, text=True)
    assert p.returncode == 2
    p = subprocess.run([str(binary()), "--version"], capture_output=True, text=True)
    assert p.returncode == 0 and "stillroom" in p.stdout
    p = subprocess.run([str(binary()), str(free_port()), "--bogus"], capture_output=True, text=True)
    assert p.returncode == 2 and "unknown option" in p.stderr


def test_port_in_use_is_reported():
    first = Server()
    try:
        p = subprocess.run([str(binary()), str(first.port)], capture_output=True, text=True, timeout=10)
        assert p.returncode == 1
        assert "cannot bind" in p.stderr
    finally:
        first.stop()


def test_sigterm_stops_cleanly():
    s = Server()
    s.proc.terminate()
    out, _ = s.proc.communicate(timeout=5)
    assert s.proc.returncode == 0
    assert "stillroom stopped" in out
    s.proc = None


def test_arena_size_is_configurable():
    port = free_port()
    proc = subprocess.Popen([str(binary()), str(port), "--arena=16384"], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    try:
        deadline = time.time() + 5
        while time.time() < deadline:
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                    break
            except OSError:
                time.sleep(0.02)
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        conn.request("GET", "/api/stats")
        body = json.loads(conn.getresponse().read())
        assert body["arena"]["capacity"] == 16384
        conn.close()
    finally:
        proc.terminate()
        proc.wait(timeout=5)
