"""Shared helpers for the chaproxy end-to-end tests.

Everything binds to 127.0.0.1 on ephemeral ports; no network access needed.
The helpers start throwaway Python HTTP/TCP upstreams, write a chaproxy
config, and manage the chaproxy process for each test.
"""
import http.client
import http.server
import json
import os
import shutil
import socket
import subprocess
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "chaproxy")
BIN = os.path.join(APP, "bin", "chaproxy")


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)


def free_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def wait_port(port, timeout=8.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return True
        except OSError:
            time.sleep(0.02)
    return False


def dead_port():
    """A port nothing listens on (bound then released)."""
    return free_port()


def pid_alive(proc):
    return proc.poll() is None


# ---------------------------------------------------------------------------
# HTTP upstream
# ---------------------------------------------------------------------------


class _HTTPServer(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def get_request(self):
        req = super().get_request()
        owner = getattr(self, "owner", None)
        if owner is not None:
            with owner.lock:
                owner.connections += 1
        return req


class _UpstreamHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def _send(self, status, body, content_type="application/json", extra=None, send_body=True):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if send_body:
            self.wfile.write(body)

    def _handle(self):
        owner = self.server.owner
        length_header = self.headers.get("Content-Length")
        length = int(length_header) if length_header else 0
        body = self.rfile.read(length) if length else b""
        record = {
            "method": self.command,
            "path": self.path,
            "headers": {k.lower(): v for k, v in self.headers.items()},
            "body": body.decode("latin-1"),
            "length": len(body),
            "time": time.time(),
        }
        with owner.lock:
            owner.log.append(record)
        path, _, query = self.path.partition("?")
        params = {}
        for part in query.split("&"):
            if "=" in part:
                k, v = part.split("=", 1)
                params[k] = v

        if path == owner.health_path:
            payload = ("health=%d" % owner.health_status).encode()
            self._send(owner.health_status, payload, "text/plain",
                       send_body=(self.command != "HEAD"))
            return
        if path == "/drop":
            self.close_connection = True
            try:
                self.connection.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self.connection.close()
            return
        if path == "/slow":
            ms = int(params.get("ms", "300"))
            time.sleep(ms / 1000.0)
        if path == "/chunked":
            chunks = [b"first-", b"second-", b"third"]
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for c in chunks:
                self.wfile.write(b"%x\r\n%s\r\n" % (len(c), c))
                self.wfile.flush()
            self.wfile.write(b"0\r\n\r\n")
            self.wfile.flush()
            return
        if path == "/nolength":
            payload = b"no-length-body"
            self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n")
            self.wfile.write(b"Connection: close\r\n\r\n" + payload)
            self.wfile.flush()
            self.close_connection = True
            return
        if path == "/large":
            n = int(params.get("n", "65536"))
            pattern = b"0123456789abcdef"
            payload = (pattern * (n // len(pattern) + 1))[:n]
            self._send(200, payload, "application/octet-stream",
                       send_body=(self.command != "HEAD"))
            return
        if path == "/closeme":
            payload = b"closing"
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            self.close_connection = True
            return
        if path.startswith("/status/"):
            code = int(path.split("/")[2])
            payload = ("status %d" % code).encode()
            self._send(code, payload, "text/plain", send_body=(self.command != "HEAD"))
            return
        payload = json.dumps({
            "server": owner.name,
            "method": self.command,
            "path": path,
            "query": query,
            "body": body.decode("latin-1"),
            "length": len(body),
            "headers": record["headers"],
        }).encode()
        self._send(200, payload, "application/json", send_body=(self.command != "HEAD"))

    do_GET = _handle
    do_POST = _handle
    do_PUT = _handle
    do_DELETE = _handle
    do_PATCH = _handle
    do_HEAD = _handle
    do_OPTIONS = _handle


class Upstream:
    """A throwaway HTTP upstream that echoes request details as JSON."""

    def __init__(self, name, health_status=200, health_path="/health"):
        self.name = name
        self.health_status = health_status
        self.health_path = health_path
        self.lock = threading.Lock()
        self.log = []
        self.connections = 0
        self.httpd = _HTTPServer(("127.0.0.1", 0), _UpstreamHandler)
        self.httpd.owner = self
        self.port = self.httpd.server_address[1]
        self.addr = "127.0.0.1:%d" % self.port
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    @property
    def requests(self):
        with self.lock:
            return list(self.log)

    def reset(self):
        with self.lock:
            self.log = []

    def close(self):
        try:
            self.httpd.shutdown()
            self.httpd.server_close()
        except Exception:
            pass


# ---------------------------------------------------------------------------
# raw TCP upstream
# ---------------------------------------------------------------------------


class TcpServer:
    """Raw TCP upstream.  mode 'echo' prefixes every chunk with "<name>:" and
    echoes it back; mode 'drop' accepts then closes; mode 'hold' accepts and
    stays silent until the client closes (used for least-connections)."""

    def __init__(self, name, mode="echo"):
        self.name = name
        self.mode = mode
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(32)
        self.port = self.sock.getsockname()[1]
        self.addr = "127.0.0.1:%d" % self.port
        self.connections = 0
        self.lock = threading.Lock()
        self._stop = False
        self.thread = threading.Thread(target=self._accept_loop, daemon=True)
        self.thread.start()

    def _accept_loop(self):
        self.sock.settimeout(0.2)
        while not self._stop:
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with self.lock:
                self.connections += 1
            threading.Thread(target=self._serve, args=(conn,), daemon=True).start()

    def _serve(self, conn):
        try:
            if self.mode == "drop":
                conn.close()
                return
            if self.mode == "truncate":
                conn.settimeout(2)
                try:
                    buf = b""
                    while b"\r\n\r\n" not in buf:
                        data = conn.recv(4096)
                        if not data:
                            break
                        buf += data
                    conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n"
                                 b"Connection: close\r\n\r\n0123456789")
                except OSError:
                    pass
                return
            if self.mode == "hold":
                conn.settimeout(0.2)
                deadline = time.time() + 10
                while time.time() < deadline and not self._stop:
                    try:
                        data = conn.recv(4096)
                        if not data:
                            break
                    except socket.timeout:
                        continue
                return
            prefix = (self.name + ":").encode()
            first = True
            while True:
                data = conn.recv(65536)
                if not data:
                    break
                if first:
                    conn.sendall(prefix + data)
                    first = False
                else:
                    conn.sendall(data)
        except OSError:
            pass
        finally:
            try:
                conn.close()
            except OSError:
                pass

    def close(self):
        self._stop = True
        try:
            self.sock.close()
        except OSError:
            pass


# ---------------------------------------------------------------------------
# proxy process management
# ---------------------------------------------------------------------------


def make_config(listen_port, upstreams, *, mode="http", routes=None, stats_port=None,
                algorithm=None, retries=None, extra_lines=None):
    lines = ["listen 127.0.0.1:%d" % listen_port, "mode %s" % mode]
    if algorithm:
        lines.append("algorithm %s" % algorithm)
    if retries is not None:
        lines.append("retries %d" % retries)
    if stats_port:
        lines.append("stats_listen 127.0.0.1:%d" % stats_port)
    for line in extra_lines or []:
        lines.append(line)
    for up in upstreams:
        header = "upstream %s" % up["name"]
        if up.get("algorithm"):
            header += " algorithm=%s" % up["algorithm"]
        lines.append(header)
        for entry in up["servers"]:
            if isinstance(entry, str):
                addr, weight = entry, 1
            else:
                addr, weight = entry
            suffix = " weight=%d" % weight if weight != 1 else ""
            lines.append("  server %s%s" % (addr, suffix))
    if routes is None:
        routes = [("/", upstreams[0]["name"])]
    for prefix, pool in routes:
        lines.append("route %s %s" % (prefix, pool))
    return "\n".join(lines) + "\n"


class ProxyProc:
    def __init__(self, config_text, args=None, port=None):
        ensure_built()
        self.dir = tempfile.mkdtemp(prefix="chaproxy-test-")
        self.config_path = os.path.join(self.dir, "chaproxy.conf")
        with open(self.config_path, "w") as f:
            f.write(config_text)
        self.err_path = os.path.join(self.dir, "stderr.log")
        self._err = open(self.err_path, "w")
        self.proc = subprocess.Popen(
            [BIN, "--config", self.config_path] + list(args or []),
            stdout=subprocess.DEVNULL, stderr=self._err, text=True)
        if port is not None:
            if not self._wait_listening(port, quiet="--quiet" in (args or [])):
                self.stop()
                raise RuntimeError("chaproxy did not listen on %d: %s" % (port, self.stderr()))

    def _wait_listening(self, port, timeout=8.0, quiet=False):
        """Wait until the proxy logs that it is listening, so readiness does
        not create a throwaway client connection that TCP-mode stats would
        count as a real request."""
        if quiet:
            return wait_port(port, timeout=timeout)
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.proc.poll() is not None:
                return False
            if "listening on" in self.stderr():
                return True
            time.sleep(0.01)
        return False

    def stderr(self):
        try:
            self._err.flush()
        except Exception:
            pass
        try:
            with open(self.err_path) as f:
                return f.read()
        except OSError:
            return ""

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        try:
            self._err.close()
        except Exception:
            pass
        shutil.rmtree(self.dir, ignore_errors=True)

    def stats(self, stats_port):
        status, _, body = http_request(stats_port, "GET", "/stats.json")
        assert status == 200, "stats.json returned %d" % status
        return json.loads(body.decode())


# ---------------------------------------------------------------------------
# HTTP client helpers
# ---------------------------------------------------------------------------


def http_request(port, method="GET", path="/", body=None, headers=None, timeout=6.0):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    try:
        conn.request(method, path, body=body, headers=headers or {})
        resp = conn.getresponse()
        data = resp.read()
        hdrs = {k.lower(): v for k, v in resp.getheaders()}
        return resp.status, hdrs, data
    finally:
        conn.close()


def raw_exchange(port, payload, timeout=5.0, read_until_close=False, max_bytes=1 << 20):
    """Send raw bytes to a chaproxy listener and return everything it sends
    until the connection closes or `timeout` expires."""
    s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
    try:
        s.settimeout(timeout)
        s.sendall(payload)
        chunks = []
        total = 0
        while total < max_bytes:
            try:
                data = s.recv(65536)
            except socket.timeout:
                break
            if not data:
                break
            chunks.append(data)
            total += len(data)
            if not read_until_close:
                # one read is enough when the server closes or we just want
                # whatever arrived in this round
                try:
                    s.settimeout(0.15)
                except OSError:
                    break
        return b"".join(chunks)
    finally:
        s.close()


def parse_raw_response(data):
    head, _, body = data.partition(b"\r\n\r\n")
    lines = head.split(b"\r\n")
    status_line = lines[0].decode("latin-1") if lines else ""
    headers = {}
    for line in lines[1:]:
        if b":" in line:
            k, v = line.split(b":", 1)
            headers[k.decode().strip().lower()] = v.decode().strip()
    return status_line, headers, body
