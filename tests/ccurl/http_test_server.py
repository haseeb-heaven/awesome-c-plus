#!/usr/bin/env python3
"""Local HTTP/1.1 + HTTPS test server for ccurl tests and benchmarks.

Zero external dependencies (stdlib only), binds 127.0.0.1, everything is
deterministic. Used by tests/ccurl/test_ccurl.py and benchmarks/ccurl/bench.py.

Routes (all also accept HEAD where meaningful):
  /hello                 200 "hello from ccurl test server\\n"
  /echo                  any method; echoes method, path, headers and body summary
  /echo-body             returns the raw request body bytes
  /chunked               chunked response (3 chunks + trailer X-Trailer: done)
  /redirect/<n>          302 chain of n hops ending at /hello (relative Location)
  /redirect-abs          302 with an absolute Location
  /redirect-loop         302 to itself
  /redirect-307          307 to /echo (method + body preserved)
  /redirect-303          303 to /echo (becomes GET)
  /redirect-302-post     302 to /echo (POST becomes GET)
  /redirect-cross        302 to http://localhost:<port>/echo (credential drop test)
  /cookies/set           200 with two Set-Cookie headers
  /cookies/secure        200 with Set-Cookie: tok=xyz; Secure; Path=/
  /cookies/echo          returns the received Cookie header as the body
  /gzip, /deflate, /deflate-raw   compressed variants of the /data payload
  /bad-gzip              Content-Encoding: gzip with a non-gzip body
  /slow?ms=<n>           sleeps n ms then returns /hello
  /status/<code>         returns that HTTP status with a short body
  /large?kb=<n>          n KiB of deterministic bytes
  /head                  Content-Length: 11, body "head-body!\\n"
  /conn-id               returns the server connection id (X-Conn-Id)
  /close                 Connection: close response
  /no-length             close-delimited body (no Content-Length)
  /auth                  requires Basic user:pass (401 otherwise)
  /interim               100 Continue interim response followed by 200
  /chunked-request       reads a chunked request body and returns its sha256
"""
import gzip
import hashlib
import os
import ssl
import subprocess
import sys
import threading
import time
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

GREETING = b"hello from ccurl test server\n"
DATA_PAYLOAD = (b"ccurl test payload line %03d: the quick brown fox jumps over the lazy dog\n" * 20)
# fix up the line numbers so the payload is not all identical
DATA_PAYLOAD = b"".join(
    (b"ccurl test payload line %03d: the quick brown fox jumps over the lazy dog\n" % i)
    for i in range(120)
)
AUTH_USER = "user"
AUTH_PASS = "pass"


def large_payload(kb):
    unit = bytes((i * 7 + 13) & 0xFF for i in range(1024))
    return unit * kb


class CcurlTestHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "ccurl-test/1.0"
    sys_version = ""

    def log_message(self, fmt, *args):  # keep test output quiet
        pass

    def setup(self):
        super().setup()
        with self.server.conn_lock:
            self.server.conn_seq += 1
            self.conn_id = self.server.conn_seq

    # ---- body helpers -------------------------------------------------

    def read_request_body(self):
        te = (self.headers.get("Transfer-Encoding") or "").lower()
        if "chunked" in te:
            data = bytearray()
            while True:
                line = self.rfile.readline()
                if not line:
                    break
                size_field = line.strip().split(b";")[0]
                try:
                    size = int(size_field, 16)
                except ValueError:
                    break
                if size == 0:
                    while True:
                        t = self.rfile.readline()
                        if t in (b"\r\n", b"\n", b""):
                            break
                    break
                data += self.rfile.read(size)
                self.rfile.read(2)
            return bytes(data)
        try:
            n = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            n = 0
        return self.rfile.read(n) if n > 0 else b""

    def send_bytes(self, status, body, content_type="text/plain; charset=utf-8",
                   extra_headers=None, head_only=False):
        self.send_response(status)
        if content_type:
            self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra_headers or []):
            self.send_header(k, v)
        self.end_headers()
        if not head_only:
            self.wfile.write(body)

    # ---- dispatch -----------------------------------------------------

    def do_GET(self):
        self.handle_any("GET")

    def do_HEAD(self):
        self.handle_any("HEAD")

    def do_POST(self):
        self.handle_any("POST")

    def do_PUT(self):
        self.handle_any("PUT")

    def do_PATCH(self):
        self.handle_any("PATCH")

    def do_DELETE(self):
        self.handle_any("DELETE")

    def do_OPTIONS(self):
        self.handle_any("OPTIONS")

    def handle_any(self, method):
        path, _, query = self.path.partition("?")
        qs = {}
        for part in query.split("&"):
            if "=" in part:
                k, v = part.split("=", 1)
                qs[k] = v
        head_only = method == "HEAD"

        if path == "/hello":
            self.read_request_body() if method not in ("GET", "HEAD") else None
            self.send_bytes(200, GREETING, head_only=head_only)
            return

        if path == "/echo":
            body = self.read_request_body() if method not in ("GET", "HEAD") else b""
            lines = [f"method: {method}", f"path: {self.path}"]
            for k, v in self.headers.items():
                lines.append(f"header: {k}: {v}")
            lines.append(f"body_len: {len(body)}")
            lines.append(f"body_sha256: {hashlib.sha256(body).hexdigest()}")
            try:
                text = body.decode("utf-8")
                if "\x00" not in text:
                    lines.append("body: " + text.replace("\r", "\\r"))
            except UnicodeDecodeError:
                pass
            payload = ("\n".join(lines) + "\n").encode()
            self.send_bytes(200, payload, extra_headers=[
                ("X-Method", method), ("X-Conn-Id", str(self.conn_id))], head_only=head_only)
            return

        if path == "/echo-body":
            body = self.read_request_body() if method not in ("GET", "HEAD") else b""
            self.send_bytes(200, body, content_type="application/octet-stream",
                            head_only=head_only)
            return

        if path == "/chunked":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Trailer", "X-Trailer")
            self.send_header("X-Conn-Id", str(self.conn_id))
            self.end_headers()
            if not head_only:
                for part in (b"first-chunk ", b"second-chunk ", b"third-chunk\n"):
                    self.wfile.write(("%x\r\n" % len(part)).encode() + part + b"\r\n")
                    self.wfile.flush()
                self.wfile.write(b"0\r\nX-Trailer: done\r\n\r\n")
                self.wfile.flush()
            return

        if path == "/chunked-request":
            body = self.read_request_body()
            payload = ("len=%d sha256=%s\n" % (len(body), hashlib.sha256(body).hexdigest())).encode()
            self.send_bytes(200, payload, head_only=head_only)
            return

        if path.startswith("/redirect/"):
            try:
                n = int(path.rsplit("/", 1)[1])
            except ValueError:
                self.send_bytes(400, b"bad redirect count\n")
                return
            if n > 0:
                self.send_response(302)
                self.send_header("Location", f"/redirect/{n - 1}")
                self.send_header("Content-Length", "0")
                self.end_headers()
            else:
                self.send_response(302)
                self.send_header("Location", "/hello")
                self.send_header("Content-Length", "0")
                self.end_headers()
            return

        if path == "/redirect-abs":
            host = self.headers.get("Host") or "127.0.0.1"
            self.send_response(302)
            self.send_header("Location", f"http://{host}/hello")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return

        if path == "/redirect-loop":
            self.send_response(302)
            self.send_header("Location", "/redirect-loop")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return

        if path == "/redirect-307":
            body = self.read_request_body() if method not in ("GET", "HEAD") else b""
            self.send_response(307)
            self.send_header("Location", "/echo")
            self.send_header("Content-Length", "0")
            if body:
                pass
            self.end_headers()
            return

        if path == "/redirect-303":
            if method not in ("GET", "HEAD"):
                self.read_request_body()
            self.send_response(303)
            self.send_header("Location", "/echo")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return

        if path == "/redirect-302-post":
            if method not in ("GET", "HEAD"):
                self.read_request_body()
            self.send_response(302)
            self.send_header("Location", "/echo")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return

        if path == "/redirect-cross":
            port = self.server.server_address[1]
            self.send_response(302)
            self.send_header("Location", f"http://localhost:{port}/echo")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return

        if path == "/cookies/set":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Set-Cookie", "session=abc123; Path=/; HttpOnly")
            self.send_header("Set-Cookie", "theme=dark; Max-Age=3600; Path=/")
            self.send_header("Content-Length", str(len(b"cookies set\n")))
            self.end_headers()
            if not head_only:
                self.wfile.write(b"cookies set\n")
            return

        if path == "/cookies/secure":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Set-Cookie", "tok=xyz; Secure; Path=/")
            self.send_header("Content-Length", str(len(b"secure cookie set\n")))
            self.end_headers()
            if not head_only:
                self.wfile.write(b"secure cookie set\n")
            return

        if path == "/cookies/echo":
            cookie = self.headers.get("Cookie") or ""
            self.send_bytes(200, (cookie + "\n").encode(), head_only=head_only)
            return

        if path in ("/gzip", "/deflate", "/deflate-raw"):
            if path == "/gzip":
                body = gzip.compress(DATA_PAYLOAD, compresslevel=6, mtime=0)
                enc = "gzip"
            elif path == "/deflate":
                body = zlib.compress(DATA_PAYLOAD, 6)
                enc = "deflate"
            else:
                co = zlib.compressobj(6, zlib.DEFLATED, -15)
                body = co.compress(DATA_PAYLOAD) + co.flush()
                enc = "deflate"
            self.send_bytes(200, body, content_type="text/plain; charset=utf-8",
                            extra_headers=[("Content-Encoding", enc)], head_only=head_only)
            return

        if path == "/gzip-large":
            try:
                kb = int(qs.get("kb", "1024"))
            except ValueError:
                kb = 1024
            body = gzip.compress(large_payload(kb), compresslevel=6, mtime=0)
            self.send_bytes(200, body, content_type="application/octet-stream",
                            extra_headers=[("Content-Encoding", "gzip")], head_only=head_only)
            return

        if path == "/bad-gzip":
            self.send_bytes(200, b"this is definitely not gzip data",
                            extra_headers=[("Content-Encoding", "gzip")], head_only=head_only)
            return

        if path == "/slow":
            try:
                ms = int(qs.get("ms", "1000"))
            except ValueError:
                ms = 1000
            time.sleep(ms / 1000.0)
            self.send_bytes(200, GREETING, head_only=head_only)
            return

        if path.startswith("/status/"):
            try:
                code = int(path.rsplit("/", 1)[1])
            except ValueError:
                code = 400
            payload = ("status %d\n" % code).encode()
            self.send_bytes(code, payload, head_only=head_only)
            return

        if path == "/large":
            try:
                kb = int(qs.get("kb", "64"))
            except ValueError:
                kb = 64
            self.send_bytes(200, large_payload(kb), content_type="application/octet-stream",
                            head_only=head_only)
            return

        if path == "/head":
            self.send_bytes(200, b"head-body!\n", head_only=head_only)
            return

        if path == "/conn-id":
            self.send_bytes(200, ("conn=%d\n" % self.conn_id).encode(),
                            extra_headers=[("X-Conn-Id", str(self.conn_id))], head_only=head_only)
            return

        if path == "/close":
            body = b"closing after this response\n"
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Connection", "close")
            self.end_headers()
            if not head_only:
                self.wfile.write(body)
            self.close_connection = True
            return

        if path == "/no-length":
            body = b"close-delimited body without content-length\n"
            self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\n")
            if not head_only:
                self.wfile.write(body)
            self.wfile.flush()
            self.close_connection = True
            return

        if path == "/auth":
            import base64
            expected = "Basic " + base64.b64encode(f"{AUTH_USER}:{AUTH_PASS}".encode()).decode()
            auth = self.headers.get("Authorization") or ""
            if auth == expected:
                self.send_bytes(200, ("authorized: %s\n" % AUTH_USER).encode(), head_only=head_only)
            else:
                self.send_bytes(401, b"unauthorized\n", extra_headers=[
                    ("WWW-Authenticate", 'Basic realm="ccurl-test"')], head_only=head_only)
            return

        if path == "/interim":
            self.wfile.write(b"HTTP/1.1 100 Continue\r\n\r\n")
            self.wfile.flush()
            self.send_bytes(200, b"after interim\n", head_only=head_only)
            return

        self.send_bytes(404, b"not found\n", head_only=head_only)


class CcurlTestServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, handler, ssl_ctx=None):
        self.conn_seq = 0
        self.conn_lock = threading.Lock()
        super().__init__(addr, handler)
        self.ssl_ctx = ssl_ctx
        if ssl_ctx is not None:
            self.socket = ssl_ctx.wrap_socket(self.socket, server_side=True)

    def handle_error(self, request, client_address):
        exc = sys.exc_info()[1]
        if isinstance(exc, (ConnectionResetError, BrokenPipeError, ssl.SSLError, TimeoutError)):
            return
        super().handle_error(request, client_address)


def _start(server):
    t = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
    t.start()
    return server


def start_http_server(port=0):
    srv = CcurlTestServer(("127.0.0.1", port), CcurlTestHandler)
    return _start(srv)


def make_self_signed_cert(directory, common_name="localhost"):
    cert = os.path.join(directory, "cert.pem")
    key = os.path.join(directory, "key.pem")
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
         "-keyout", key, "-out", cert, "-days", "2",
         "-subj", f"/CN={common_name}",
         "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1"],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return cert, key


def start_https_server(cert, key, port=0):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    srv = CcurlTestServer(("127.0.0.1", port), CcurlTestHandler, ssl_ctx=ctx)
    return _start(srv)


def main():
    cert_dir = None
    if "--https" in sys.argv:
        import tempfile
        cert_dir = tempfile.mkdtemp(prefix="ccurl-test-cert-")
        cert, key = make_self_signed_cert(cert_dir)
        srv = start_https_server(cert, key, port=0)
        print(f"https://127.0.0.1:{srv.server_address[1]}  (cert {cert})", flush=True)
    else:
        srv = start_http_server(port=int(os.environ.get("PORT", "0")))
        print(f"http://127.0.0.1:{srv.server_address[1]}", flush=True)
    try:
        while True:
            time.sleep(3600)
    except KeyboardInterrupt:
        srv.shutdown()


if __name__ == "__main__":
    main()
