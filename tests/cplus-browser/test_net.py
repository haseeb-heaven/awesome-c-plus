#!/usr/bin/env python3
"""Loopback network tests for the fc_net module (cplus-browser Wave 1 W1-9).

Exercises the frozen fc_net.hp contract end to end by compiling a small
C+ driver (apps/cplus-browser/src/net/fc_net_tool.cp) together with
src/net/fc_net.cp and running it against in-process loopback HTTP/TLS
servers.  Zero external network: every socket binds 127.0.0.1.

Covered: URL parse/resolve, HTTP/1.1 GET, headers, redirects, chunked,
Content-Length, close-delimited bodies, gzip/deflate/brotli decoding,
cookies (Set-Cookie, jar, RFC 6265 subset), https (OpenSSL TLS, verify and
insecure), timeouts, 404/500, large bodies, 1xx interim responses, cache,
file:// and data: URLs, local file reader, inflate entry points.

Run: python3 -m pytest tests/cplus-browser/test_net.py
"""
import atexit
import gzip
import hashlib
import http.server
import json
import os
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import zlib

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
SRC = os.path.join(APP, "src")
NET_DIR = os.path.join(SRC, "net")
TOOLS = os.path.join(HERE, "tools")

sys.path.insert(0, TOOLS)
import capture_goldens  # noqa: E402

# brotli -c of b"brotli response body!" (generated with the brotli CLI)
BROTLI_BODY_COMPRESSED = bytes.fromhex(
    "0f0a8062726f746c6920726573706f6e736520626f64792103")
BROTLI_BODY = b"brotli response body!"

COUNTERS = {"hits": 0}
COUNTER_LOCK = threading.Lock()


# --------------------------------------------------------------- build ----

def _cplus():
    env = os.environ.get("CPLUS")
    if env and os.path.isfile(env):
        return env
    cand = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin/c+")
    if os.path.isfile(cand):
        return cand
    found = shutil.which("c+")
    assert found, "c+ 0.4.0-alpha compiler not found"
    return found


def _ssl_flags():
    for prefix in ("/opt/homebrew/opt/openssl@3", "/opt/homebrew/opt/openssl",
                   "/usr/local/opt/openssl@3", "/usr/local/opt/openssl"):
        if os.path.isfile(os.path.join(prefix, "include", "openssl", "ssl.h")):
            return ["-I" + os.path.join(prefix, "include"),
                    "-L" + os.path.join(prefix, "lib"), "-lssl", "-lcrypto"]
    if os.path.isfile("/usr/include/openssl/ssl.h"):
        return ["-lssl", "-lcrypto"]
    if shutil.which("pkg-config"):
        p = subprocess.run(["pkg-config", "--cflags", "--libs", "openssl"],
                           capture_output=True, text=True)
        if p.returncode == 0:
            return p.stdout.split()
    return ["-lssl", "-lcrypto"]


def _brotli_flags():
    inc = None
    for cand in ("/opt/homebrew/include", "/opt/homebrew/opt/brotli/include",
                 "/usr/local/include", "/usr/include"):
        if os.path.isfile(os.path.join(cand, "brotli", "decode.h")):
            inc = cand
            break
    lib = None
    for cand in ("/opt/homebrew/lib", "/opt/homebrew/opt/brotli/lib",
                 "/usr/local/lib", "/usr/lib"):
        if os.path.isdir(cand) and any(f.startswith("libbrotlidec")
                                       for f in os.listdir(cand)):
            lib = cand
            break
    flags = []
    if inc:
        flags.append("-I" + inc)
    if lib:
        flags.append("-L" + lib)
    flags.append("-lbrotlidec")
    return flags


_TOOL_BIN = None


def tool():
    global _TOOL_BIN
    if _TOOL_BIN and os.path.isfile(_TOOL_BIN):
        return _TOOL_BIN
    env_bin = os.environ.get("FC_NET_TOOL_BIN")
    if env_bin and os.path.isfile(env_bin):
        _TOOL_BIN = env_bin
        return _TOOL_BIN
    out_dir = tempfile.mkdtemp(prefix="fc_net_test_")
    atexit.register(shutil.rmtree, out_dir, True)
    exe = os.path.join(out_dir, "fc_net_tool")
    cmd = [
        _cplus(), "--default", "--no-werror", "--sanitize=none",
        "-I", os.path.join(SRC, "include"),
        *_ssl_flags(), *_brotli_flags(),
        os.path.join(NET_DIR, "fc_net_tool.cp"),
        os.path.join(NET_DIR, "fc_net.cp"),
        "-lz", "-lm", "-o", exe,
    ]
    p = subprocess.run(cmd, capture_output=True, text=True, cwd=APP)
    if p.returncode != 0 or not os.path.isfile(exe):
        raise AssertionError("fc_net_tool build failed:\n" + p.stderr[-4000:])
    _TOOL_BIN = exe
    return exe


def run_tool(*args, timeout=30):
    return subprocess.run([tool(), *args], capture_output=True, timeout=timeout)


def get(url, tmp_path, *args, name="body.bin", timeout=30):
    """GET url through the driver; returns (CompletedProcess, meta, body)."""
    out = tmp_path / name
    p = subprocess.run([tool(), "get", url, "-o", str(out), *args],
                       capture_output=True, timeout=timeout)
    meta = None
    if p.returncode == 0 and p.stdout.strip():
        meta = json.loads(p.stdout.decode())
    body = out.read_bytes() if out.exists() else None
    return p, meta, body


# -------------------------------------------------------------- servers ----

class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "FcNetTest/1.0"

    def log_message(self, fmt, *args):
        pass

    def _send(self, status=200, body=b"", ctype="text/plain", headers=()):
        self.send_response(status)
        if ctype is not None:
            self.send_header("Content-Type", ctype)
        for k, v in headers:
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if body:
            self.wfile.write(body)

    def _raw(self, data):
        self.close_connection = True
        self.wfile.write(data)

    def do_GET(self):
        parsed = urllib.parse.urlsplit(self.path)
        path = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)

        def q(name, default=None):
            return qs.get(name, [default])[0]

        if path == "/echo":
            payload = {
                "path": self.path,
                "headers": [[k.lower(), v] for k, v in self.headers.items()],
            }
            self._send(body=json.dumps(payload).encode(), ctype="application/json")
        elif path == "/target":
            self._send(body=b"target-body")
        elif path == "/redirect":
            code = int(q("code", "302"))
            body = q("body", "redirect-body").encode()
            self._send(status=code, body=body,
                       headers=[("Location", q("to", "/target"))])
        elif path == "/hop1":
            self._send(status=302, body=b"hop1",
                       headers=[("Location", "/hop2")])
        elif path == "/hop2":
            self._send(status=301, body=b"hop2",
                       headers=[("Location", "target")])
        elif path == "/redirect-loop":
            self._send(status=302, body=b"loop",
                       headers=[("Location", "/redirect-loop")])
        elif path == "/redirect-cookie":
            self._send(status=302, body=b"moved",
                       headers=[("Location", "/cookies"),
                                ("Set-Cookie", "sid=abc123; Path=/"),
                                ("Set-Cookie", "sec=1; Secure; Path=/")])
        elif path == "/cookies":
            self._send(body=(self.headers.get("Cookie") or "").encode())
        elif path == "/set-cookie":
            self._send(body=b"ok", headers=[
                ("Set-Cookie", "a=1; Path=/"),
                ("Set-Cookie", "b=2; Path=/; HttpOnly"),
                ("X-Multi", "one"),
                ("X-Multi", "two"),
            ])
        elif path == "/chunked":
            self._raw(
                b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                b"Transfer-Encoding: chunked\r\n\r\n")
            for chunk in (b"hello ", b"chunked ", b"world"):
                self.wfile.write(b"%x\r\n%s\r\n" % (len(chunk), chunk))
            self.wfile.write(b"0\r\nX-Trailer: yes\r\n\r\n")
        elif path == "/close-delimited":
            self._raw(
                b"HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n"
                b"close-delimited-body")
        elif path == "/interim":
            self._raw(
                b"HTTP/1.1 100 Continue\r\n\r\n"
                b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                b"Content-Length: 7\r\n\r\ninterim")
        elif path == "/bad-status":
            self._raw(b"NOT-HTTP 200 OK\r\n\r\nnope")
        elif path == "/gzip":
            body = gzip.compress(b"gzip-decoded-content", mtime=0)
            self._send(body=body, headers=[("Content-Encoding", "gzip")])
        elif path == "/deflate":
            body = zlib.compress(b"deflate-decoded-content")
            self._send(body=body, headers=[("Content-Encoding", "deflate")])
        elif path == "/deflate-raw":
            co = zlib.compressobj(wbits=-15)
            body = co.compress(b"raw-deflate-content") + co.flush()
            self._send(body=body, headers=[("Content-Encoding", "deflate")])
        elif path == "/brotli":
            self._send(body=BROTLI_BODY_COMPRESSED,
                       headers=[("Content-Encoding", "br")])
        elif path == "/invalid-gzip":
            self._send(body=b"not-actually-gzip",
                       headers=[("Content-Encoding", "gzip")])
        elif path == "/svgz":
            body = gzip.compress(b"<svg></svg>", mtime=0)
            self._send(body=body, ctype="image/svg+xml")
        elif path == "/img":
            self._send(body=b"\x89PNG\r\n\x1a\nrest", ctype=None)
        elif path == "/large":
            n = int(q("n", "65536"))
            body = bytes((i * 31 + 7) % 256 for i in range(n))
            self._send(body=body, ctype="application/octet-stream")
        elif path == "/status/404":
            self._send(status=404, body=b"not-found")
        elif path == "/status/500":
            self._send(status=500, body=b"server-error")
        elif path == "/slow":
            time.sleep(int(q("ms", "1500")) / 1000.0)
            self._send(body=b"slow")
        elif path == "/slow-body":
            self._raw(
                b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                b"Content-Length: 50\r\n\r\npart")
            time.sleep(1.5)
        elif path == "/count":
            with COUNTER_LOCK:
                COUNTERS["hits"] += 1
                n = COUNTERS["hits"]
            headers = []
            if q("cc") == "nostore":
                headers.append(("Cache-Control", "no-store"))
            headers.append(("X-Hit", str(n)))
            self._send(body=("hit-%d" % n).encode(), headers=headers)
        elif path == "/hits":
            with COUNTER_LOCK:
                n = COUNTERS["hits"]
            self._send(body=str(n).encode())
        elif path == "/reset-count":
            with COUNTER_LOCK:
                COUNTERS["hits"] = 0
            self._send(body=b"ok")
        else:
            self._send(status=404, body=b"unknown-route")


class QuietServer(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        pass


def start_dynamic():
    srv = QuietServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1]


@pytest.fixture(scope="session")
def server():
    srv, port = start_dynamic()
    yield "http://127.0.0.1:%d" % port
    srv.shutdown()
    srv.server_close()


@pytest.fixture(scope="session")
def static_server():
    srv, port = capture_goldens.start_server(capture_goldens.DEFAULT_PAGES)
    yield "http://127.0.0.1:%d" % port
    srv.shutdown()
    srv.server_close()


# ------------------------------------------------------- driver selftest ----

def test_module_selftest_passes():
    p = run_tool("selftest")
    assert p.returncode == 0, p.stderr.decode()
    out = p.stderr.decode()
    assert "fc_net: PASS" in out
    assert "0 failures" in out


def test_driver_rejects_unknown_command():
    p = run_tool("frobnicate")
    assert p.returncode == 2


# ------------------------------------------------------------ URL tests ----

def test_is_url_classification():
    cases = [
        ("http://example.com/", "1"),
        ("https://example.com/", "1"),
        ("HTTPS://EXAMPLE.COM/", "1"),
        ("ws://example.com/socket", "1"),
        ("wss://example.com/socket", "1"),
        ("file:///tmp/page.html", "1"),
        ("data:text/plain,hello", "1"),
        ("ftp://example.com/", "0"),
        ("page.html", "0"),
        ("/tmp/page.html", "0"),
        ("", "0"),
    ]
    for value, expected in cases:
        p = run_tool("is-url", value)
        assert p.returncode == 0 and p.stdout.decode().strip() == expected, value


@pytest.mark.parametrize("base,rel,expected", [
    ("https://example.com/old", "https://other.test/new", "https://other.test/new"),
    ("https://example.com/a/b.html", "https://example.com/c/../new", "https://example.com/new"),
    ("https://example.com/page.html", "/new", "https://example.com/new"),
    ("https://example.com/dir/page.html", "other.html", "https://example.com/dir/other.html"),
    ("https://example.com/dir/page.html", "../up.html", "https://example.com/up.html"),
    ("https://example.com/dir/page.html", "./peer.html", "https://example.com/dir/peer.html"),
    ("https://example.com/a/b/c", "d/", "https://example.com/a/b/d/"),
    ("http://example.com/a/b", "//cdn.example/x.js", "http://cdn.example/x.js"),
    ("https://example.com/a/b", "//cdn.example/x.js", "https://cdn.example/x.js"),
    ("http://example.com/p?q=1#frag", "#two", "http://example.com/p?q=1#two"),
    ("http://example.com/p?q=1#frag", "?r=2", "http://example.com/p?r=2"),
    ("http://example.com/p?q=1", "", "http://example.com/p?q=1"),
    ("http://example.com/a/b?x=1", "c?y=2#z", "http://example.com/a/c?y=2#z"),
    ("http://example.com", "page", "http://example.com/page"),
    ("http://example.com/a/b/", "../c", "http://example.com/a/c"),
    ("data:text/plain,hello", "ignored", "ignored"),
])
def test_resolve_url(base, rel, expected):
    p = run_tool("resolve", base, rel)
    assert p.returncode == 0, p.stderr.decode()
    assert p.stdout.decode().strip() == expected


def test_resolve_url_bad_arguments():
    p = run_tool("resolve", "http://only-base/")
    assert p.returncode == 2


# ------------------------------------------------------------ HTTP GET ----

def test_fetch_static_fixture_from_capture_server(static_server, tmp_path):
    hello = os.path.join(capture_goldens.DEFAULT_PAGES, "hello.html")
    expected = open(hello, "rb").read()
    p, meta, body = get(static_server + "/hello.html", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert meta["status"] == 200
    assert body == expected
    assert meta["body_len"] == len(expected)
    assert meta["content_type"].startswith("text/html")
    assert meta["final_url"] == meta["final_url"].rstrip()
    assert meta["final_url"].endswith("/hello.html")
    assert meta["elapsed_ms"] >= 0
    names = [h[0].lower() for h in meta["headers"]]
    assert "content-length" in names
    assert "content-type" in names


def test_fetch_body_to_stdout_when_no_outfile(server):
    p = run_tool("get", server + "/target")
    assert p.returncode == 0
    assert p.stdout == b"target-body"


def test_fetch_streams_correct_request_headers(server, tmp_path):
    p, meta, body = get(server + "/echo", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    info = json.loads(body.decode())
    headers = {}
    for k, v in info["headers"]:
        headers.setdefault(k, []).append(v)
    assert headers["host"] == [server.split("//", 1)[1]]
    assert "Mozilla/5.0" in headers["user-agent"][0]
    assert headers["accept-encoding"] == ["gzip, deflate, br"]
    assert headers["connection"] == ["close"]
    assert "accept" in headers and "accept-language" in headers


def test_fetch_custom_user_agent_and_extra_headers(server, tmp_path):
    p, meta, body = get(server + "/echo", tmp_path,
                        "--user-agent", "FcTest/1.0",
                        "-H", "X-Test: abc",
                        "-H", "Accept: text/plain",
                        "--cookie", "raw=1")
    assert p.returncode == 0, p.stderr.decode()
    headers = {}
    for k, v in json.loads(body.decode())["headers"]:
        headers.setdefault(k, []).append(v)
    assert headers["user-agent"] == ["FcTest/1.0"]
    assert headers["x-test"] == ["abc"]
    assert headers["accept"] == ["text/plain"]
    assert headers["cookie"] == ["raw=1"]
    assert len(headers.get("accept", [])) == 1


def test_fetch_no_decompress_omits_accept_encoding(server, tmp_path):
    p, meta, body = get(server + "/echo", tmp_path, "--no-decompress")
    assert p.returncode == 0
    headers = {}
    for k, v in json.loads(body.decode())["headers"]:
        headers.setdefault(k, []).append(v)
    assert "accept-encoding" not in headers


def test_response_headers_including_duplicates(server, tmp_path):
    p, meta, body = get(server + "/set-cookie", tmp_path)
    assert p.returncode == 0
    assert meta["header_count"] == len(meta["headers"])
    multi = [h[1] for h in meta["headers"] if h[0].lower() == "x-multi"]
    assert multi == ["one", "two"]
    set_cookies = [h[1] for h in meta["headers"] if h[0].lower() == "set-cookie"]
    assert len(set_cookies) == 2


def test_http_404_and_500_return_status_and_body(server, tmp_path):
    for code, text in ((404, b"not-found"), (500, b"server-error")):
        p, meta, body = get(server + "/status/%d" % code, tmp_path)
        assert p.returncode == 0
        assert meta["status"] == code
        assert body == text


def test_chunked_transfer_encoding(server, tmp_path):
    p, meta, body = get(server + "/chunked", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert body == b"hello chunked world"
    assert meta["body_len"] == len(body)


def test_close_delimited_body(server, tmp_path):
    p, meta, body = get(server + "/close-delimited", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert body == b"close-delimited-body"


def test_interim_1xx_response_is_skipped(server, tmp_path):
    p, meta, body = get(server + "/interim", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert meta["status"] == 200
    assert body == b"interim"


def test_large_body_with_content_length(server, tmp_path):
    n = 400_000
    expected = bytes((i * 31 + 7) % 256 for i in range(n))
    p, meta, body = get(server + "/large?n=%d" % n, tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert meta["body_len"] == n
    assert hashlib.sha256(body).hexdigest() == hashlib.sha256(expected).hexdigest()


def test_content_type_sniffed_when_header_missing(server, tmp_path):
    p, meta, body = get(server + "/img", tmp_path)
    assert p.returncode == 0
    assert meta["content_type"] == "image/png"
    assert body.startswith(b"\x89PNG")


# ------------------------------------------------------------ redirects ----

def test_redirect_followed_to_relative_location(server, tmp_path):
    p, meta, body = get(server + "/redirect?to=/target", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert meta["status"] == 200
    assert body == b"target-body"
    assert meta["final_url"].endswith("/target")


def test_redirect_chain_relative_location(server, tmp_path):
    p, meta, body = get(server + "/hop1", tmp_path)
    assert p.returncode == 0
    assert meta["status"] == 200
    assert body == b"target-body"
    assert meta["final_url"].endswith("/target")


def test_redirect_301_307_308_keep_method(server, tmp_path):
    for code in (301, 302, 303, 307, 308):
        p, meta, body = get(server + "/redirect?code=%d&to=/target" % code, tmp_path,
                            name="body_%d.bin" % code)
        assert p.returncode == 0, p.stderr.decode()
        assert meta["status"] == 200 and body == b"target-body"


def test_redirect_disabled_returns_3xx(server, tmp_path):
    p, meta, body = get(server + "/redirect?to=/target", tmp_path, "--no-redirect")
    assert p.returncode == 0
    assert meta["status"] == 302
    assert body == b"redirect-body"
    assert meta["final_url"].endswith("/redirect?to=/target")
    loc = [h[1] for h in meta["headers"] if h[0].lower() == "location"]
    assert loc == ["/target"]


def test_max_redirects_stops_following(server, tmp_path):
    p, meta, body = get(server + "/hop1", tmp_path, "--max-redirects", "1")
    assert p.returncode == 0
    assert meta["status"] == 301
    assert body == b"hop2"
    assert meta["final_url"].endswith("/hop2")


def test_redirect_loop_terminates_at_limit(server, tmp_path):
    p, meta, body = get(server + "/redirect-loop", tmp_path, "--max-redirects", "3")
    assert p.returncode == 0
    assert meta["status"] == 302
    assert body == b"loop"
    assert meta["final_url"].endswith("/redirect-loop")


# ---------------------------------------------------- content encodings ----

def test_gzip_content_encoding(server, tmp_path):
    p, meta, body = get(server + "/gzip", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert body == b"gzip-decoded-content"
    assert meta["body_len"] == len(body)


def test_gzip_without_decompress_flag_keeps_compressed_bytes(server, tmp_path):
    p, meta, body = get(server + "/gzip", tmp_path, "--no-decompress")
    assert p.returncode == 0
    assert body == gzip.compress(b"gzip-decoded-content", mtime=0)


def test_deflate_zlib_wrapped(server, tmp_path):
    p, meta, body = get(server + "/deflate", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert body == b"deflate-decoded-content"


def test_deflate_raw(server, tmp_path):
    p, meta, body = get(server + "/deflate-raw", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert body == b"raw-deflate-content"


def test_brotli_content_encoding(server, tmp_path):
    p, meta, body = get(server + "/brotli", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert body == BROTLI_BODY


def test_gzip_magic_without_header_is_detected(server, tmp_path):
    p, meta, body = get(server + "/svgz", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert body == b"<svg></svg>"
    assert meta["content_type"] == "image/svg+xml"


def test_invalid_gzip_body_is_preserved(server, tmp_path):
    p, meta, body = get(server + "/invalid-gzip", tmp_path)
    assert p.returncode == 0
    assert body == b"not-actually-gzip"


def test_inflate_subcommands(tmp_path):
    payload = b"hello inflate " * 100
    gz = tmp_path / "in.gz"
    df = tmp_path / "in.zlib"
    raw = tmp_path / "in.raw"
    gz.write_bytes(gzip.compress(payload, mtime=0))
    df.write_bytes(zlib.compress(payload))
    co = zlib.compressobj(wbits=-15)
    raw.write_bytes(co.compress(payload) + co.flush())
    for kind, src in (("gzip", gz), ("deflate", df), ("deflate", raw)):
        out = tmp_path / ("out_" + src.name)
        p = run_tool("inflate", kind, str(src), "-o", str(out))
        assert p.returncode == 0, p.stderr.decode()
        assert out.read_bytes() == payload, (kind, src.name)
    br = tmp_path / "in.br"
    br.write_bytes(BROTLI_BODY_COMPRESSED)
    out = tmp_path / "out.br"
    p = run_tool("inflate", "brotli", str(br), "-o", str(out))
    assert p.returncode == 0, p.stderr.decode()
    assert out.read_bytes() == BROTLI_BODY


def test_inflate_rejects_corrupt_stream(tmp_path):
    bad = tmp_path / "bad.bin"
    bad.write_bytes(b"this is not compressed")
    for kind in ("gzip", "deflate", "brotli"):
        p = run_tool("inflate", kind, str(bad))
        assert p.returncode != 0, kind


# -------------------------------------------------------------- cookies ----

def test_cookie_jar_store_and_header_order():
    p = run_tool(
        "cookie", "--url", "http://example.com/",
        "--store", "root=1; Path=/",
        "--store", "sub=2; Path=/sub",
        "--store", "secure=3; Path=/; Secure",
        "--for", "http://example.com/",
        "--for", "http://example.com/sub/page",
        "--for", "https://example.com/sub/page",
    )
    assert p.returncode == 0, p.stderr.decode()
    lines = p.stdout.decode().splitlines()
    assert lines == ["root=1", "sub=2; root=1", "sub=2; root=1; secure=3"]


def test_cookie_jar_domain_scoping_and_rejection():
    p = run_tool(
        "cookie", "--url", "http://www.example.com/",
        "--store", "a=1; Domain=.example.com; Path=/",
        "--for", "http://example.com/",
        "--for", "http://other.com/",
    )
    assert p.returncode == 0, p.stderr.decode()
    lines = p.stdout.decode().splitlines()
    assert lines[0] == "a=1"
    assert lines[1] == ""


def test_cookie_jar_rejects_foreign_domain():
    p = run_tool("cookie", "--url", "http://example.com/",
                 "--store", "a=1; Domain=evil.example; Path=/")
    assert p.returncode == 3


def test_cookie_jar_max_age_and_expires_deletion():
    p = run_tool(
        "cookie", "--url", "http://example.com/",
        "--store", "gone=1; Path=/",
        "--store", "gone=; Path=/; Max-Age=0",
        "--store", "old=1; Path=/; Expires=Wed, 21 Oct 2015 07:28:00 GMT",
        "--store", "alive=1; Path=/; Max-Age=3600",
        "--for", "http://example.com/",
    )
    assert p.returncode == 0
    assert p.stdout.decode().splitlines()[0] == "alive=1"


def test_cookie_jar_default_path_limits_scope():
    p = run_tool(
        "cookie", "--url", "http://example.com/dir/page.html",
        "--store", "p=1",
        "--for", "http://example.com/dir/other.html",
        "--for", "http://example.com/other.html",
    )
    assert p.returncode == 0
    lines = p.stdout.decode().splitlines()
    assert lines == ["p=1", ""]


def test_fetch_sends_and_stores_cookies_across_redirect(server, tmp_path):
    p, meta, body = get(server + "/redirect-cookie", tmp_path, "--jar")
    assert p.returncode == 0, p.stderr.decode()
    assert meta["status"] == 200
    assert meta["final_url"].endswith("/cookies")
    # sid stored and sent on the redirect; Secure sec=1 not sent over http
    assert body == b"sid=abc123"


# ---------------------------------------------- errors and edge cases ----

def test_timeout_on_slow_headers(server, tmp_path):
    tool()
    t0 = time.monotonic()
    p, meta, body = get(server + "/slow?ms=2500", tmp_path, "--timeout", "250")
    elapsed = time.monotonic() - t0
    assert p.returncode == 7, p.stderr.decode()
    assert elapsed < 1.5
    assert b"timed out" in p.stderr


def test_timeout_on_slow_body(server, tmp_path):
    p, meta, body = get(server + "/slow-body", tmp_path, "--timeout", "250")
    assert p.returncode == 7, p.stderr.decode()


def test_bad_status_line_is_protocol_error(server, tmp_path):
    p, meta, body = get(server + "/bad-status", tmp_path)
    assert p.returncode == 9, p.stderr.decode()


def test_connection_refused_returns_connect_error(tmp_path):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    p, meta, body = get("http://127.0.0.1:%d/" % port, tmp_path, "--timeout", "1000")
    assert p.returncode == 5, p.stderr.decode()


def test_unsupported_scheme_and_malformed_url(tmp_path):
    p, meta, body = get("ftp://example.com/file", tmp_path)
    assert p.returncode == 3, p.stderr.decode()
    p, meta, body = get("http://", tmp_path)
    assert p.returncode == 2, p.stderr.decode()


def test_cache_serves_second_get_without_server_hit(server):
    p = run_tool("get", server + "/reset-count")
    assert p.returncode == 0
    p = run_tool("cachetest", server + "/count")
    assert p.returncode == 0, p.stderr.decode()
    data = json.loads(p.stdout.decode())
    assert data["status1"] == 200 and data["status2"] == 200
    assert data["body1"] == "hit-1" and data["body2"] == "hit-1"
    hits = run_tool("get", server + "/hits").stdout
    assert hits == b"1"


def test_cache_respects_no_store(server):
    p = run_tool("get", server + "/reset-count")
    assert p.returncode == 0
    p = run_tool("cachetest", server + "/count?cc=nostore")
    assert p.returncode == 0, p.stderr.decode()
    data = json.loads(p.stdout.decode())
    assert data["body1"] == "hit-1" and data["body2"] == "hit-2"


def test_without_cache_hits_server_twice(server):
    p = run_tool("get", server + "/reset-count")
    assert p.returncode == 0
    p = run_tool("cachetest", server + "/count", "--no-cache")
    assert p.returncode == 0, p.stderr.decode()
    data = json.loads(p.stdout.decode())
    assert data["body1"] == "hit-1" and data["body2"] == "hit-2"


# ---------------------------------------------------- file:// and data: ----

def test_read_file_matches_bytes(tmp_path):
    src = tmp_path / "sample.bin"
    payload = bytes(range(256)) * 4
    src.write_bytes(payload)
    p = run_tool("file", str(src))
    assert p.returncode == 0
    assert p.stdout == payload
    p = run_tool("file", str(tmp_path / "missing.bin"))
    assert p.returncode == 10


def test_fetch_file_url(tmp_path):
    page = tmp_path / "hello.html"
    page.write_bytes(b"<html><body>file url</body></html>")
    p, meta, body = get("file://" + str(page), tmp_path, name="file_body.bin")
    assert p.returncode == 0, p.stderr.decode()
    assert meta["status"] == 200
    assert meta["content_type"] == "text/html"
    assert body == b"<html><body>file url</body></html>"


def test_fetch_file_url_percent_decoding(tmp_path):
    page = tmp_path / "with space.html"
    page.write_bytes(b"spaced")
    p, meta, body = get(page.as_uri(), tmp_path, name="space.bin")
    assert p.returncode == 0, p.stderr.decode()
    assert body == b"spaced"


def test_fetch_missing_file_url_errors(tmp_path):
    p, meta, body = get("file://" + str(tmp_path / "nope.html"), tmp_path)
    assert p.returncode == 10, p.stderr.decode()


def test_fetch_data_url_base64(tmp_path):
    p, meta, body = get("data:text/plain;base64,SGVsbG8gZGF0YQ==", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert meta["status"] == 200
    assert meta["content_type"] == "text/plain"
    assert body == b"Hello data"


def test_fetch_data_url_percent_encoded(tmp_path):
    p, meta, body = get("data:text/html,<h1>Hi%20there</h1>", tmp_path)
    assert p.returncode == 0, p.stderr.decode()
    assert meta["content_type"] == "text/html"
    assert body == b"<h1>Hi there</h1>"


def test_fetch_data_url_default_media_type(tmp_path):
    p, meta, body = get("data:,plain", tmp_path)
    assert p.returncode == 0
    assert body == b"plain"
    assert meta["content_type"] == "text/plain;charset=US-ASCII"


def test_fetch_data_url_malformed(tmp_path):
    p, meta, body = get("data:text/plain;base64", tmp_path)
    assert p.returncode == 2
    p, meta, body = get("data:text/plain;base64,!!!", tmp_path)
    assert p.returncode == 2


# ------------------------------------------------------------------ TLS ----

def _openssl_bin():
    for cand in ("/opt/homebrew/opt/openssl@3/bin/openssl",
                 "/opt/homebrew/bin/openssl", shutil.which("openssl")):
        if cand and os.path.isfile(cand):
            return cand
    return None


@pytest.fixture(scope="session")
def tls_server(tmp_path_factory):
    ossl = _openssl_bin()
    if not ossl:
        pytest.skip("openssl CLI not available to mint a test certificate")
    d = tmp_path_factory.mktemp("tls")
    key = d / "key.pem"
    cert = d / "cert.pem"
    cfg = d / "openssl.cnf"
    cfg.write_text(
        "[req]\ndistinguished_name=dn\nx509_extensions=v3\nprompt=no\n"
        "[dn]\nCN=127.0.0.1\n"
        "[v3]\nsubjectAltName=IP:127.0.0.1\nbasicConstraints=CA:TRUE\n"
    )
    proc = subprocess.run(
        [ossl, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
         "-keyout", str(key), "-out", str(cert), "-days", "2",
         "-config", str(cfg)],
        capture_output=True, text=True)
    if proc.returncode != 0:
        pytest.skip("cannot generate test certificate: " + proc.stderr[-500:])
    httpd = QuietServer(("127.0.0.1", 0), Handler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(str(cert), str(key))
    httpd.socket = ctx.wrap_socket(httpd.socket, server_side=True)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    yield "https://127.0.0.1:%d" % httpd.server_address[1]
    httpd.shutdown()
    httpd.server_close()


def test_https_with_insecure_flag(tls_server, tmp_path):
    p, meta, body = get(tls_server + "/target", tmp_path, "-k")
    assert p.returncode == 0, p.stderr.decode()
    assert meta["status"] == 200
    assert body == b"target-body"


def test_https_rejects_untrusted_certificate_by_default(tls_server, tmp_path):
    p, meta, body = get(tls_server + "/target", tmp_path)
    assert p.returncode == 6, p.stderr.decode()
    assert b"TLS" in p.stderr
