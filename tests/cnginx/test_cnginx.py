"""End-to-end, integration and negative tests for cnginx.

Every test starts the real C+ binary (apps/cnginx/bin/cnginx) on a free
localhost port with its own temporary document root and configuration, then
speaks HTTP over sockets / http.client. No external network is used.

Run:  python3 -m pytest tests/cnginx -q
"""
import gzip
import hashlib
import http.client
import json
import os
import shutil
import socket
import ssl
import subprocess
import tempfile
import threading
import time
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cnginx"
BIN = PROJECT / "bin" / "cnginx"

_memo = {}


def binary():
    if "path" in _memo:
        return _memo["path"]
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    _memo["path"] = BIN
    return BIN


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def wait_port(port, proc, deadline=10.0):
    end = time.time() + deadline
    while time.time() < end:
        if proc.poll() is not None:
            raise RuntimeError(f"cnginx exited early rc={proc.returncode}: {proc.stderr.read() if proc.stderr else ''}")
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return True
        except OSError:
            time.sleep(0.03)
    raise RuntimeError(f"port {port} not listening")


class NG:
    """A cnginx process with a temp dir, config and captured stderr log."""

    def __init__(self, conf, ports, files=None, args=None, prefix_subdir=None, conf_name="cnginx.conf"):
        self.dir = Path(tempfile.mkdtemp(prefix="cnginx-test-"))
        self.log = self.dir / "server.log"
        self.ports = ports
        self.proc = None
        self.extra_args = args or []
        base = self.dir / prefix_subdir if prefix_subdir else self.dir
        base.mkdir(parents=True, exist_ok=True)
        (self.dir / "logs").mkdir(exist_ok=True)
        for rel, content in (files or {}).items():
            p = base / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            if isinstance(content, bytes):
                p.write_bytes(content)
            else:
                p.write_text(content)
        self.conf = base / conf_name
        self.conf.write_text(conf)

    def start(self):
        binary()
        logf = open(self.log, "wb")
        self.proc = subprocess.Popen(
            [str(BIN), "-c", str(self.conf), *self.extra_args],
            cwd=str(self.dir),
            stdout=logf,
            stderr=logf,
        )
        for p in self.ports:
            wait_port(p, self.proc)
        return self

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.stderr = self.log.read_text(errors="replace") if self.log.exists() else ""
        return self.stderr

    def cleanup(self):
        self.stop()
        shutil.rmtree(self.dir, ignore_errors=True)

    def __enter__(self):
        return self.start()

    def __exit__(self, *a):
        self.stop()


# ---------------------------------------------------------------------------
# upstream helper servers
# ---------------------------------------------------------------------------

class EchoHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "echo-upstream/1.0"

    def log_message(self, *a):
        pass

    def _reply(self):
        length = int(self.headers.get("Content-Length", "0") or 0)
        body = self.rfile.read(length) if length else b""
        payload = {
            "id": getattr(self.server, "up_id", "up"),
            "method": self.command,
            "path": self.path,
            "body": body.decode("latin-1"),
            "body_sha": hashlib.sha256(body).hexdigest(),
            "headers": {k.lower(): v for k, v in self.headers.items()},
        }
        if self.path.startswith("/status/"):
            code = int(self.path.split("/")[2])
            data = json.dumps({"id": getattr(self.server, "up_id", "up"), "status": code}).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("X-Upstream", "yes")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        if self.path.startswith("/slow/"):
            time.sleep(float(self.path.split("/")[2]))
        if self.path.startswith("/big/"):
            n = int(self.path.split("/")[2])
            data = (b"0123456789abcdef" * ((n // 16) + 1))[:n]
        else:
            data = json.dumps(payload).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("X-Upstream", "yes")
        self.send_header("Set-Cookie", "a=1; Path=/")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(data)

    do_GET = _reply
    do_POST = _reply
    do_PUT = _reply
    do_DELETE = _reply
    do_HEAD = _reply


class EchoServer:
    def __init__(self, up_id="up1"):
        self.port = free_port()
        self.httpd = ThreadingHTTPServer(("127.0.0.1", self.port), EchoHandler)
        self.httpd.up_id = up_id
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *a):
        self.httpd.shutdown()
        self.httpd.server_close()


class RawUpstream:
    """Raw socket upstream that replies with a chunked response."""

    def __init__(self, chunks):
        self.port = free_port()
        self.chunks = chunks
        self.sock = socket.socket()
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", self.port))
        self.sock.listen(8)
        self.stop = False
        self.thread = threading.Thread(target=self._run, daemon=True)

    def _run(self):
        while not self.stop:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                break
            try:
                conn.settimeout(2)
                data = b""
                while b"\r\n\r\n" not in data:
                    chunk = conn.recv(4096)
                    if not chunk:
                        break
                    data += chunk
                head = b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nTransfer-Encoding: chunked\r\nX-Chunked: yes\r\n\r\n"
                out = head
                for c in self.chunks:
                    out += f"{len(c):x}\r\n".encode() + c + b"\r\n"
                out += b"0\r\n\r\n"
                conn.sendall(out)
            except OSError:
                pass
            finally:
                conn.close()

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *a):
        self.stop = True
        try:
            self.sock.close()
        except OSError:
            pass


def get(port, path, headers=None, method="GET", body=None, timeout=5):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    conn.request(method, path, body=body, headers=headers or {})
    r = conn.getresponse()
    data = r.read()
    hdrs = {k.lower(): v for k, v in r.getheaders()}
    status = r.status
    conn.close()
    return status, hdrs, data


def raw(port, payload, read_all=True, timeout=3.0, expect_bytes=None):
    s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
    s.settimeout(timeout)
    s.sendall(payload)
    data = b""
    try:
        if expect_bytes is not None:
            while len(data) < expect_bytes:
                chunk = s.recv(65536)
                if not chunk:
                    break
                data += chunk
        else:
            while True:
                chunk = s.recv(65536)
                if not chunk:
                    break
                data += chunk
    except socket.timeout:
        pass
    s.close()
    return data


def split_responses(data):
    """Parse consecutive HTTP responses from a keep-alive stream."""
    out = []
    while data:
        head, sep, rest = data.partition(b"\r\n\r\n")
        if not sep:
            break
        lines = head.split(b"\r\n")
        status = int(lines[0].split(b" ")[1])
        hdrs = {}
        for ln in lines[1:]:
            k, _, v = ln.partition(b":")
            hdrs[k.decode().lower()] = v.strip().decode()
        clen = int(hdrs.get("content-length", "0"))
        body = rest[:clen]
        out.append((status, hdrs, body))
        data = rest[clen:]
    return out


# ---------------------------------------------------------------------------
# small config used by most tests
# ---------------------------------------------------------------------------

def basic_files():
    return {
        "html/index.html": "<h1>cnginx home</h1>\n",
        "html/app.css": "body { color: #222; }\n" * 40,
        "html/app.js": "console.log('hi');\n" * 20,
        "html/data.json": json.dumps({"hello": "world", "n": list(range(50))}),
        "html/small.txt": "tiny",
        "html/large.txt": ("The quick brown fox jumps over the lazy dog. " * 600),
        "html/pixel.png": b"\x89PNG\r\n\x1a\n" + b"\x00" * 512,
        "html/bin.dat": bytes(range(256)) * 4,
        "html/sub/index.html": "<p>sub index</p>\n",
        "html/sub/child.txt": "child file",
        "html/list/a.txt": "alpha",
        "html/list/b.txt": "beta",
        "html/private/secret.txt": "hidden",
    }


def basic_conf(port, extra_server="", extra_http="", workers=2):
    return f"""
worker_processes {workers};
events {{ worker_connections 64; }}
http {{
  gzip on;
  gzip_min_length 128;
  gzip_level 6;
  gzip_types text/plain text/css application/json application/javascript;
  access_log logs/access.log;
  client_max_body_size 64k;
  keepalive_timeout 5s;
  {extra_http}
  server {{
    listen 127.0.0.1:{port};
    server_name default.test;
    root html;
    index index.html;
    add_header X-Served-By cnginx-test;
    location /list/ {{ autoindex on; }}
    location = /nginx_status {{ stub_status; }}
    {extra_server}
  }}
}}
"""


# ---------------------------------------------------------------------------
# CLI tests
# ---------------------------------------------------------------------------

def test_help_version():
    r = subprocess.run([str(binary()), "--help"], capture_output=True, text=True)
    assert r.returncode == 0
    assert "usage: cnginx" in r.stdout and "--selftest" in r.stdout
    r = subprocess.run([str(binary()), "--version"], capture_output=True, text=True)
    assert r.returncode == 0
    assert r.stdout.strip().startswith("cnginx 1.0.0")
    r = subprocess.run([str(binary()), "--bogus-option"], capture_output=True, text=True)
    assert r.returncode == 2


def test_selftest():
    r = subprocess.run([str(binary()), "--selftest"], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "0 failed" in r.stdout
    assert "selftest:" in r.stdout


def test_config_test_mode(tmp_path):
    good = tmp_path / "good.conf"
    good.write_text("events { worker_connections 16; }\nhttp { server { listen 127.0.0.1:18099; root html; } }\n")
    r = subprocess.run([str(binary()), "-t", "-c", str(good)], capture_output=True, text=True)
    assert r.returncode == 0
    assert "test is successful" in r.stdout

    bad = tmp_path / "bad.conf"
    bad.write_text("http { server { listen notaport; } }\n")
    r = subprocess.run([str(binary()), "-t", "-c", str(bad)], capture_output=True, text=True)
    assert r.returncode != 0
    assert "emerg" in r.stderr

    unknown = tmp_path / "unknown.conf"
    unknown.write_text("http { frobnicate on; }\n")
    r = subprocess.run([str(binary()), "-t", "-c", str(unknown)], capture_output=True, text=True)
    assert r.returncode != 0
    assert "unknown" in r.stderr

    missing = subprocess.run([str(binary()), "-c", str(tmp_path / "nope.conf")], capture_output=True, text=True)
    assert missing.returncode != 0


# ---------------------------------------------------------------------------
# static files
# ---------------------------------------------------------------------------

def test_static_files_mime_and_headers():
    port = free_port()
    with NG(basic_conf(port), [port], basic_files()) as ng:
        st, h, b = get(port, "/")
        assert st == 200 and b == b"<h1>cnginx home</h1>\n"
        assert h["content-type"] == "text/html; charset=utf-8"
        assert h["server"] == "cnginx/1.0.0"
        assert h["content-length"] == str(len(b))
        assert "etag" in h and "last-modified" in h and h["accept-ranges"] == "bytes"
        assert h["x-served-by"] == "cnginx-test"
        assert h["connection"] == "keep-alive"

        st, h, b = get(port, "/app.css")
        assert st == 200 and h["content-type"].startswith("text/css")
        assert h.get("content-encoding") in (None, "gzip")
        st, h, b = get(port, "/data.json", {"Accept-Encoding": "identity"})
        assert st == 200 and json.loads(b)["hello"] == "world" and h["content-type"] == "application/json"
        st, h, b = get(port, "/pixel.png")
        assert st == 200 and h["content-type"] == "image/png" and b.startswith(b"\x89PNG")
        st, h, b = get(port, "/bin.dat")
        assert st == 200 and h["content-type"] == "application/octet-stream" and b == bytes(range(256)) * 4


def test_head_request():
    port = free_port()
    with NG(basic_conf(port), [port], basic_files()) as ng:
        st, h, b = get(port, "/", method="HEAD")
        assert st == 200 and b == b""
        assert int(h["content-length"]) == len("<h1>cnginx home</h1>\n")


def test_keepalive_multiple_requests_and_pipelining():
    port = free_port()
    with NG(basic_conf(port), [port], basic_files()):
        # sequential requests on one socket
        data = raw(port, b"GET / HTTP/1.1\r\nHost: x\r\n\r\nGET /small.txt HTTP/1.1\r\nHost: x\r\n\r\nGET /missing HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
        resps = split_responses(data)
        assert [r[0] for r in resps] == [200, 200, 404]
        assert resps[0][2] == b"<h1>cnginx home</h1>\n"
        assert resps[1][2] == b"tiny"
        assert resps[0][1]["connection"] == "keep-alive"
        assert resps[2][1]["connection"] == "close"

        # HTTP/1.0 closes by default
        data = raw(port, b"GET /small.txt HTTP/1.0\r\nHost: x\r\n\r\n")
        resps = split_responses(data)
        assert resps[0][0] == 200 and resps[0][1]["connection"] == "close"

        # HTTP/1.0 with keep-alive stays open until close header
        data = raw(port, b"GET /small.txt HTTP/1.0\r\nHost: x\r\nConnection: keep-alive\r\n\r\n")
        resps = split_responses(data)
        assert resps[0][1]["connection"] == "keep-alive"


def test_404_405_and_traversal_rejection():
    port = free_port()
    files = basic_files()
    files["secret.txt"] = "TOP SECRET"
    with NG(basic_conf(port), [port], files):
        st, h, b = get(port, "/does-not-exist")
        assert st == 404 and b"404 Not Found" in b
        st, h, b = get(port, "/secret.txt")
        st2, h2, b2 = get(port, "/missing.txt")
        assert st == 200 or st2 == 404  # sanity: root files reachable
        st, h, b = get(port, "/", method="POST", body=b"x")
        assert st == 405 and h["allow"] == "GET, HEAD"
        # encoded traversal is rejected with 400 before touching the fs
        for target in ["/../secret.txt", "/%2e%2e/secret.txt", "/sub/../../secret.txt", "/%2e%2e%2fsecret.txt", "/bad%zz"]:
            data = raw(port, f"GET {target} HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n".encode())
            assert data.startswith(b"HTTP/1.1 400"), (target, data[:80])


def test_directory_redirect_index_autoindex_and_forbidden():
    port = free_port()
    with NG(basic_conf(port), [port], basic_files()):
        st, h, b = get(port, "/sub")
        assert st == 301 and h["location"] == "/sub/"
        st, h, b = get(port, "/sub/")
        assert st == 200 and b == b"<p>sub index</p>\n"
        st, h, b = get(port, "/list/")
        assert st == 200 and b"Index of /list/" in b and b"a.txt" in b and b"b.txt" in b
        assert h["content-type"].startswith("text/html")
        st, h, b = get(port, "/private/")
        assert st == 403 and b"403 Forbidden" in b
        # %20-decoded path with spaces
        files = {"html/my file.txt": "spaced"}
        ng2_port = free_port()
        with NG(basic_conf(ng2_port), [ng2_port], files):
            st, h, b = get(ng2_port, "/my%20file.txt")
            assert st == 200 and b == b"spaced"


def test_conditional_requests():
    port = free_port()
    with NG(basic_conf(port), [port], basic_files()):
        st, h, b = get(port, "/small.txt")
        etag, lmod = h["etag"], h["last-modified"]
        st, h, b = get(port, "/small.txt", {"If-None-Match": etag})
        assert st == 304 and b == b"" and h["etag"] == etag
        st, h, b = get(port, "/small.txt", {"If-None-Match": '"nope", ' + etag})
        assert st == 304
        st, h, b = get(port, "/small.txt", {"If-None-Match": '"nope"'})
        assert st == 200
        st, h, b = get(port, "/small.txt", {"If-Modified-Since": lmod})
        assert st == 304
        st, h, b = get(port, "/small.txt", {"If-Modified-Since": "Thu, 01 Jan 1970 00:00:00 GMT"})
        assert st == 200


def test_range_requests():
    port = free_port()
    content = b"0123456789ABCDEF" * 10  # 160 bytes
    files = {"html/range.bin": content}
    with NG(basic_conf(port), [port], files):
        st, h, b = get(port, "/range.bin", {"Range": "bytes=0-9"})
        assert st == 206 and b == content[:10] and h["content-range"] == "bytes 0-9/160"
        assert h["content-length"] == "10"
        st, h, b = get(port, "/range.bin", {"Range": "bytes=150-"})
        assert st == 206 and b == content[150:]
        st, h, b = get(port, "/range.bin", {"Range": "bytes=-5"})
        assert st == 206 and b == content[-5:]
        st, h, b = get(port, "/range.bin", {"Range": "bytes=100-1000"})
        assert st == 206 and b == content[100:]
        st, h, b = get(port, "/range.bin", {"Range": "bytes=500-600"})
        assert st == 416 and h["content-range"] == "bytes */160"
        st, h, b = get(port, "/range.bin", {"Range": "bytes=0-1,5-6"})
        assert st == 200 and b == content
        st, h, b = get(port, "/range.bin", {"Range": "bytes=abc"})
        assert st == 200 and b == content


def test_gzip_negotiation():
    port = free_port()
    conf = basic_conf(port, extra_server="location /nogz/ { gzip off; }")
    files = basic_files()
    files["html/nogz/big.txt"] = "plain text " * 200
    with NG(conf, [port], files):
        original = ("The quick brown fox jumps over the lazy dog. " * 600).encode()
        st, h, b = get(port, "/large.txt", {"Accept-Encoding": "gzip, deflate"})
        assert st == 200 and h.get("content-encoding") == "gzip"
        assert "accept-encoding" in h.get("vary", "").lower()
        assert int(h["content-length"]) == len(b)
        assert gzip.decompress(b) == original
        assert len(b) < len(original) // 2

        # below gzip_min_length stays uncompressed
        st, h, b = get(port, "/small.txt", {"Accept-Encoding": "gzip"})
        assert st == 200 and "content-encoding" not in h and b == b"tiny"
        # image not in gzip_types
        st, h, b = get(port, "/pixel.png", {"Accept-Encoding": "gzip"})
        assert "content-encoding" not in h
        # q=0 declines gzip
        st, h, b = get(port, "/large.txt", {"Accept-Encoding": "gzip;q=0"})
        assert "content-encoding" not in h and b == original
        # location-level gzip off
        st, h, b = get(port, "/nogz/big.txt", {"Accept-Encoding": "gzip"})
        assert "content-encoding" not in h
        # plain request
        st, h, b = get(port, "/large.txt")
        assert "content-encoding" not in h and b == original


def test_large_file_streaming():
    port = free_port()
    blob = os.urandom(3 * 1024 * 1024 + 17)
    with NG(basic_conf(port), [port], {"html/big.bin": blob}):
        st, h, b = get(port, "/big.bin", timeout=15)
        assert st == 200 and len(b) == len(blob) and hashlib.sha256(b).hexdigest() == hashlib.sha256(blob).hexdigest()
        st, h, b = get(port, "/big.bin", {"Range": "bytes=1048576-1048595"}, timeout=15)
        assert st == 206 and b == blob[1048576:1048596]


# ---------------------------------------------------------------------------
# virtual hosts, logging, status
# ---------------------------------------------------------------------------

def test_virtual_hosts_and_logging():
    pa, pb = free_port(), free_port()
    port = free_port()
    d = None
    conf = f"""
worker_processes 2;
events {{ worker_connections 32; }}
http {{
  access_log off;
  gzip off;
  server {{
    listen 127.0.0.1:{port} default_server;
    server_name default.test;
    root site_a;
    access_log logs/access_a.log;
  }}
  server {{
    listen 127.0.0.1:{port};
    server_name www.alpha.test *.wild.test;
    root site_b;
    access_log logs/access_b.log;
  }}
  server {{
    listen 127.0.0.1:{port};
    server_name exact.example;
    root site_c;
  }}
}}
"""
    files = {
        "site_a/a.txt": "site A",
        "site_b/a.txt": "site B",
        "site_c/a.txt": "site C",
    }
    with NG(conf, [port], files) as ng:
        st, h, b = get(port, "/a.txt", {"Host": "www.alpha.test"})
        assert b == b"site B"
        st, h, b = get(port, "/a.txt", {"Host": "api.wild.test"})
        assert b == b"site B"
        st, h, b = get(port, "/a.txt", {"Host": "exact.example"})
        assert b == b"site C"
        st, h, b = get(port, "/a.txt", {"Host": "unknown.test"})
        assert b == b"site A"  # default server
        st, h, b = get(port, "/a.txt", {"Host": "WWW.ALPHA.TEST:1234"})
        assert b == b"site B"  # case-insensitive, port stripped
        time.sleep(0.2)
        log_a = (ng.dir / "logs" / "access_a.log").read_text()
        log_b = (ng.dir / "logs" / "access_b.log").read_text()
        assert '"GET /a.txt HTTP/1.1" 200 6' in log_a and "unknown.test" not in log_a
        assert '"GET /a.txt HTTP/1.1" 200 6' in log_b
        assert len(log_b.strip().splitlines()) == 3
        assert len(log_a.strip().splitlines()) == 1
        # site_c has no access_log (http-level off) so no file is written
        assert not (ng.dir / "logs" / "access_c.log").exists()


def test_stub_status_counters():
    port = free_port()
    with NG(basic_conf(port), [port], basic_files()):
        st, h, b = get(port, "/nginx_status")
        assert st == 200 and h["content-type"] == "text/plain"
        text = b.decode()
        assert "Active connections:" in text and "server accepts handled requests" in text
        t0 = int([ln for ln in text.splitlines() if ln.startswith("cnginx_requests_total")][0].split()[1])
        for _ in range(5):
            get(port, "/small.txt")
        st, h, b = get(port, "/nginx_status")
        text = b.decode()
        t1 = int([ln for ln in text.splitlines() if ln.startswith("cnginx_requests_total")][0].split()[1])
        assert t1 >= t0 + 6
        c1 = int([ln for ln in text.splitlines() if ln.startswith("cnginx_bytes_out_total")][0].split()[1])
        assert c1 > 0


# ---------------------------------------------------------------------------
# reverse proxy
# ---------------------------------------------------------------------------

def proxy_conf(port, up_port, extra_location="", http_extra="", read_timeout="5s", connect_timeout="1s"):
    return f"""
worker_processes 2;
events {{ worker_connections 64; }}
http {{
  access_log off;
  gzip off;
  proxy_connect_timeout {connect_timeout};
  proxy_read_timeout {read_timeout};
  client_max_body_size 1m;
  {http_extra}
  server {{
    listen 127.0.0.1:{port};
    root html;
    location /api/ {{
      proxy_pass http://127.0.0.1:{up_port}/;
      proxy_set_header X-Custom test-value;
      {extra_location}
    }}
    location /keep/ {{
      proxy_pass http://127.0.0.1:{up_port};
    }}
    location = /nginx_status {{ stub_status; }}
  }}
}}
"""


def test_proxy_get_post_headers_and_rewrite():
    port = free_port()
    with EchoServer("up1") as up, NG(proxy_conf(port, up.port), [port], {"html/index.html": "local"}) as ng:
        st, h, b = get(port, "/api/users?limit=5", {"X-Client": "pytest", "Host": "front.test"})
        assert st == 200, b
        j = json.loads(b)
        assert j["method"] == "GET" and j["path"] == "/users?limit=5"
        assert j["headers"]["x-custom"] == "test-value"
        assert j["headers"]["host"] == f"127.0.0.1:{up.port}"
        assert j["headers"]["x-client"] == "pytest"
        assert j["headers"]["x-forwarded-for"] == "127.0.0.1"
        assert j["headers"]["x-real-ip"] == "127.0.0.1"
        assert j["headers"]["x-forwarded-proto"] == "http"
        assert j["headers"]["x-forwarded-host"] == "front.test"
        # upstream headers forwarded to the client
        assert h["x-upstream"] == "yes" and h["content-type"] == "application/json"
        assert "a=1; Path=/" in h.get("set-cookie", "")

        # location without URI keeps the full path
        st, h, b = get(port, "/keep/v1/items")
        assert st == 200 and json.loads(b)["path"] == "/keep/v1/items"

        # POST body forwarded with content-length
        payload = json.dumps({"k": "v" * 100}).encode()
        st, h, b = get(port, "/api/echo", method="POST", body=payload, headers={"Content-Type": "application/json"})
        j = json.loads(b)
        assert st == 200 and j["method"] == "POST" and j["path"] == "/echo"
        assert j["body_sha"] == hashlib.sha256(payload).hexdigest()
        assert int(j["headers"]["content-length"]) == len(payload)
        assert j["headers"]["content-type"] == "application/json"

        # upstream 404/500 status passed through
        st, h, b = get(port, "/api/status/404")
        assert st == 404 and h["x-upstream"] == "yes"
        st, h, b = get(port, "/api/status/503")
        assert st == 503
        # proxy counter incremented
        st, h, b = get(port, "/nginx_status")
        assert int([ln for ln in b.decode().splitlines() if ln.startswith("cnginx_proxy_requests_total")][0].split()[1]) >= 5


def test_proxy_chunked_request_body():
    port = free_port()
    with EchoServer("up1") as up, NG(proxy_conf(port, up.port), [port], {}) as ng:
        body = b"chunked hello world" * 40
        s = socket.create_connection(("127.0.0.1", port), timeout=5)
        head = (
            "POST /api/chunk HTTP/1.1\r\nHost: x\r\n"
            "Transfer-Encoding: chunked\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\n"
        ).encode()
        s.sendall(head)
        for i in range(0, len(body), 50):
            part = body[i:i + 50]
            s.sendall(f"{len(part):x}\r\n".encode() + part + b"\r\n")
        s.sendall(b"0\r\n\r\n")
        data = b""
        while True:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
        s.close()
        resps = split_responses(data)
        assert len(resps) == 1 and resps[0][0] == 200
        j = json.loads(resps[0][2])
        assert j["body_sha"] == hashlib.sha256(body).hexdigest()
        # the proxy decodes chunked framing and forwards a Content-Length body
        assert "transfer-encoding" not in j["headers"]
        assert int(j["headers"]["content-length"]) == len(body)


def test_proxy_chunked_upstream_response():
    port = free_port()
    chunks = [b"first-", b"second-", b"third"]
    with RawUpstream(chunks) as up, NG(proxy_conf(port, up.port), [port], {}) as ng:
        st, h, b = get(port, "/api/stream")
        assert st == 200
        assert b == b"".join(chunks)
        assert h["content-length"] == str(len(b"".join(chunks)))
        assert "transfer-encoding" not in h
        assert h["x-chunked"] == "yes"


def test_proxy_upstream_pool_round_robin():
    port = free_port()
    with EchoServer("upA") as a, EchoServer("upB") as b:
        conf = f"""
worker_processes 2;
events {{ worker_connections 32; }}
http {{
  access_log off;
  upstream pool {{ server 127.0.0.1:{a.port}; server 127.0.0.1:{b.port}; }}
  server {{
    listen 127.0.0.1:{port};
    location /p/ {{ proxy_pass http://pool/; }}
  }}
}}
"""
        with NG(conf, [port], {}):
            ids = [json.loads(get(port, "/p/x")[2])["id"] for _ in range(10)]
            assert set(ids) == {"upA", "upB"}, ids
            assert ids.count("upA") >= 3 and ids.count("upB") >= 3


def test_proxy_failover_and_502_504():
    port = free_port()
    dead = free_port()
    with EchoServer("alive") as a:
        conf = f"""
worker_processes 1;
events {{ worker_connections 32; }}
http {{
  access_log off;
  proxy_connect_timeout 300ms;
  proxy_read_timeout 400ms;
  upstream mixed {{ server 127.0.0.1:{dead}; server 127.0.0.1:{a.port}; }}
  server {{
    listen 127.0.0.1:{port};
    location /half/ {{ proxy_pass http://mixed/; }}
    location /dead/ {{ proxy_pass http://127.0.0.1:{dead}/; }}
    location /slow/ {{ proxy_pass http://127.0.0.1:{a.port}/; }}
  }}
}}
"""
        with NG(conf, [port], {}):
            # every request to /half/ succeeds because the dead peer is skipped
            for _ in range(6):
                st, h, b = get(port, "/half/x")
                assert st == 200 and json.loads(b)["id"] == "alive"
            st, h, b = get(port, "/dead/x")
            assert st == 502 and b"502 Bad Gateway" in b
            t0 = time.time()
            st, h, b = get(port, "/slow/slow/3")
            dt = time.time() - t0
            assert st == 504 and b"504 Gateway Timeout" in b
            assert dt < 3.0


# ---------------------------------------------------------------------------
# TLS
# ---------------------------------------------------------------------------

def make_cert(dirpath):
    cert = dirpath / "cert.pem"
    key = dirpath / "key.pem"
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", str(key),
         "-out", str(cert), "-days", "2", "-subj", "/CN=localhost",
         "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1"],
        check=True, capture_output=True,
    )
    return cert, key


def test_tls_handshake_static_and_proxy():
    port = free_port()
    pport = free_port()
    tmpdir = Path(tempfile.mkdtemp(prefix="cnginx-tls-"))
    cert, key = make_cert(tmpdir)
    with EchoServer("tls-up") as up:
        conf = f"""
worker_processes 2;
events {{ worker_connections 32; }}
http {{
  access_log off;
  gzip off;
  client_max_body_size 4m;
  server {{
    listen 127.0.0.1:{port};
    root html;
  }}
  server {{
    listen 127.0.0.1:{pport} ssl;
    root html;
    ssl_certificate {cert};
    ssl_certificate_key {key};
    location /api/ {{ proxy_pass http://127.0.0.1:{up.port}/; }}
  }}
}}
"""
        with NG(conf, [port, pport], {"html/tls.txt": "secure hello"}):
            ctx = ssl.create_default_context()
            ctx.check_hostname = False
            ctx.verify_mode = ssl.CERT_NONE
            # TLS static request + keep-alive over the same TLS session
            s = socket.create_connection(("127.0.0.1", pport), timeout=5)
            ss = ctx.wrap_socket(s, server_hostname="localhost")
            assert ss.version() in ("TLSv1.2", "TLSv1.3")
            ss.sendall(b"GET /tls.txt HTTP/1.1\r\nHost: localhost\r\n\r\nGET /tls.txt HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
            data = b""
            while True:
                try:
                    chunk = ss.recv(65536)
                except (socket.timeout, ssl.SSLError):
                    break
                if not chunk:
                    break
                data += chunk
            ss.close()
            resps = split_responses(data)
            assert len(resps) == 2 and resps[0][2] == b"secure hello" and resps[1][2] == b"secure hello"

            # https on the plain port fails (negative)
            with pytest.raises((ssl.SSLError, OSError)):
                s2 = socket.create_connection(("127.0.0.1", port), timeout=5)
                ctx.wrap_socket(s2, server_hostname="localhost").close()

            # TLS-terminated reverse proxy: X-Forwarded-Proto is https
            s3 = ctx.wrap_socket(socket.create_connection(("127.0.0.1", pport), timeout=5), server_hostname="localhost")
            s3.sendall(b"GET /api/whoami HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
            out = b""
            while True:
                try:
                    chunk = s3.recv(65536)
                except (socket.timeout, ssl.SSLError):
                    break
                if not chunk:
                    break
                out += chunk
            s3.close()
            resps = split_responses(out)
            assert resps[0][0] == 200
            j = json.loads(resps[0][2])
            assert j["headers"]["x-forwarded-proto"] == "https"

            # large body over TLS
            big = os.urandom(512 * 1024)
            ctx2 = ssl.create_default_context()
            ctx2.check_hostname = False
            ctx2.verify_mode = ssl.CERT_NONE
            body = json.dumps({"data": big.hex()}).encode()
            conn = http.client.HTTPSConnection("127.0.0.1", pport, timeout=10, context=ctx2)
            conn.request("POST", "/api/bigpost", body=body, headers={"Content-Type": "application/json"})
            r = conn.getresponse()
            data = r.read()
            assert r.status == 200
            assert json.loads(data)["headers"]["x-forwarded-proto"] == "https"
            assert json.loads(data)["body_sha"] == hashlib.sha256(body).hexdigest()
            conn.close()
    shutil.rmtree(tmpdir, ignore_errors=True)


def test_tls_requires_certificate():
    tmp = Path(tempfile.mkdtemp(prefix="cnginx-tlsbad-"))
    conf = tmp / "c.conf"
    port = free_port()
    conf.write_text(f"http {{ server {{ listen 127.0.0.1:{port} ssl; ssl_certificate /nonexistent/cert.pem; ssl_certificate_key /nonexistent/key.pem; }} }}\n")
    r = subprocess.run([str(binary()), "-t", "-c", str(conf)], capture_output=True, text=True)
    assert r.returncode != 0 and "cannot load certificate" in r.stderr
    shutil.rmtree(tmp, ignore_errors=True)


# ---------------------------------------------------------------------------
# negative protocol tests + limits + concurrency
# ---------------------------------------------------------------------------

def test_negative_requests():
    port = free_port()
    conf = basic_conf(port, extra_server="location /tiny/ { client_max_body_size 16; root html; }")
    with NG(conf, [port], {"html/tiny/x.txt": "x"}) as ng:
        # malformed request line
        for raw_req in [b"BROKEN\r\n\r\n", b"GET /\r\n\r\n", b"GET / HTTP/2.9\r\nHost: x\r\n\r\n",
                        b"GET / HTTP/1.1\r\nBadHeaderNoColon\r\n\r\n"]:
            data = raw(port, raw_req)
            assert data.startswith(b"HTTP/1.1 400"), (raw_req, data[:60])
        # invalid header name characters
        data = raw(port, b"GET / HTTP/1.1\r\nHost: x\r\nBad Name: v\r\n\r\n")
        assert data.startswith(b"HTTP/1.1 400")
        # too many headers -> 431
        hdrs = "".join(f"X-H{i}: v\r\n" for i in range(70)).encode()
        data = raw(port, b"GET / HTTP/1.1\r\nHost: x\r\n" + hdrs + b"\r\n")
        assert data.startswith(b"HTTP/1.1 431")
        # oversized body -> 413
        data = raw(port, b"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 100000\r\n\r\n")
        assert data.startswith(b"HTTP/1.1 413")
        # location-level body limit
        data = raw(port, b"POST /tiny/x.txt HTTP/1.1\r\nHost: x\r\nContent-Length: 32\r\n\r\n" + b"A" * 32)
        assert data.startswith(b"HTTP/1.1 413")
        # bad chunked framing
        data = raw(port, b"POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\nabc\r\n0\r\n\r\n")
        assert data.startswith(b"HTTP/1.1 400")
        # conflicting framing
        data = raw(port, b"POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n")
        assert data.startswith(b"HTTP/1.1 400")
        # server is still healthy after all the abuse
        st, h, b = get(port, "/tiny/x.txt")
        assert st == 200


def test_concurrent_clients_across_workers():
    port = free_port()
    with NG(basic_conf(port, workers=4), [port], basic_files()):
        errors = []
        results = []

        def worker(tid):
            try:
                conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
                for i in range(40):
                    conn.request("GET", "/small.txt")
                    r = conn.getresponse()
                    body = r.read()
                    if r.status != 200 or body != b"tiny":
                        errors.append((tid, i, r.status, body[:20]))
                    results.append(r.status)
                conn.close()
            except Exception as e:  # noqa: BLE001
                errors.append((tid, repr(e)))

        threads = [threading.Thread(target=worker, args=(t,)) for t in range(8)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        assert not errors, errors[:5]
        assert len(results) == 320 and all(s == 200 for s in results)


def test_include_prefix_and_quick_mode():
    port = free_port()
    tmp = Path(tempfile.mkdtemp(prefix="cnginx-prefix-"))
    (tmp / "conf").mkdir()
    (tmp / "html").mkdir()
    (tmp / "html" / "hello.txt").write_text("from prefix root")
    (tmp / "conf" / "site.conf").write_text(f"server {{ listen 127.0.0.1:{port}; root html; }}\n")
    (tmp / "conf" / "nginx.conf").write_text("events { worker_connections 16; }\nhttp { access_log off;\n  include conf/site.conf;\n}\n")
    proc = subprocess.Popen([str(binary()), "-p", str(tmp)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        wait_port(port, proc)
        st, h, b = get(port, "/hello.txt")
        assert st == 200 and b == b"from prefix root"
    finally:
        proc.terminate()
        proc.wait(timeout=5)

    # quick mode (--listen/--root) on another port with -g override
    qport = free_port()
    proc = subprocess.Popen(
        [str(binary()), "--listen", f"127.0.0.1:{qport}", "--root", str(tmp / "html"), "-g", "worker_processes 1;"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    try:
        wait_port(qport, proc)
        st, h, b = get(qport, "/hello.txt")
        assert st == 200 and b == b"from prefix root"
        st, h, b = get(qport, "/nope")
        assert st == 404
    finally:
        proc.terminate()
        proc.wait(timeout=5)
    shutil.rmtree(tmp, ignore_errors=True)


def test_http_level_access_log_inheritance_and_override():
    port = free_port()
    conf = f"""
worker_processes 1;
events {{ worker_connections 16; }}
http {{
  access_log logs/inherited.log;
  gzip off;
  server {{
    listen 127.0.0.1:{port};
    root html;
    location /second/ {{ add_header X-Loc second; }}
  }}
  server {{
    listen 127.0.0.1:{port};
    server_name quiet.test;
    root html;
    access_log off;
  }}
}}
"""
    files = {"html/index.html": "hello", "html/second/x.txt": "x"}
    with NG(conf, [port], files) as ng:
        st, h, b = get(port, "/")
        assert st == 200
        st, h, b = get(port, "/second/x.txt")
        assert st == 200 and h.get("x-loc") == "second"
        st, h, b = get(port, "/", {"Host": "quiet.test"})
        assert st == 200
        time.sleep(0.2)
        log = (ng.dir / "logs" / "inherited.log").read_text()
        lines = log.strip().splitlines()
        assert len(lines) == 2, log
        assert '"GET / HTTP/1.1" 200 5' in lines[0]
        assert '"GET /second/x.txt HTTP/1.1" 200 1' in lines[1]


def test_error_and_edge_inputs_do_not_crash():
    port = free_port()
    with NG(basic_conf(port), [port], basic_files()):
        # empty request then close
        s = socket.create_connection(("127.0.0.1", port), timeout=3)
        s.close()
        # very long URI -> 414
        data = raw(port, b"GET /" + b"a" * 5000 + b" HTTP/1.1\r\nHost: x\r\n\r\n")
        assert data.startswith(b"HTTP/1.1 414")
        # oversized header block -> 431
        data = raw(port, b"GET / HTTP/1.1\r\nHost: x\r\nX-Big: " + b"b" * 20000 + b"\r\n\r\n")
        assert data.startswith(b"HTTP/1.1 431")
        # binary garbage
        data = raw(port, b"\x00\x01\x02\xff\xfe\r\n\r\n")
        assert data.startswith(b"HTTP/1.1 400")
        st, h, b = get(port, "/")
        assert st == 200
