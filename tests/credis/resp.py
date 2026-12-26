"""Shared test helpers for credis: a small RESP client and a server fixture.

Every test talks to a real credis process over a TCP socket (no mocks).
"""
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "credis")
BIN = os.path.join(PROJ, "bin", "credis")


class Err(str):
    """A RESP error reply (so a test can compare it without catching exceptions)."""

    def __repr__(self):
        return "Err(%s)" % str.__repr__(self)


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def encode(*args):
    out = [b"*%d\r\n" % len(args)]
    for a in args:
        if isinstance(a, str):
            a = a.encode("utf-8")
        elif isinstance(a, int):
            a = str(a).encode()
        elif isinstance(a, float):
            a = repr(a).encode()
        out.append(b"$%d\r\n%s\r\n" % (len(a), a))
    return b"".join(out)


class ProtocolError(Exception):
    pass


class Client:
    """Minimal RESP2/RESP3 client with binary-safe bulk handling."""

    def __init__(self, host="127.0.0.1", port=6379, timeout=5.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.buf = b""
        self.closed = False

    # -- raw I/O ---------------------------------------------------------
    def send_raw(self, data):
        if isinstance(data, str):
            data = data.encode("utf-8")
        self.sock.sendall(data)

    def _fill(self):
        try:
            chunk = self.sock.recv(65536)
        except socket.timeout:
            raise ProtocolError("timed out waiting for reply")
        if not chunk:
            raise ProtocolError("connection closed by server")
        self.buf += chunk

    def _line(self):
        while b"\r\n" not in self.buf:
            self._fill()
        line, self.buf = self.buf.split(b"\r\n", 1)
        return line

    def _exact(self, n):
        while len(self.buf) < n:
            self._fill()
        data, self.buf = self.buf[:n], self.buf[n:]
        return data

    # -- reply parsing ---------------------------------------------------
    def read_reply(self):
        line = self._line()
        if not line:
            raise ProtocolError("empty reply line")
        prefix, rest = line[:1], line[1:]
        if prefix == b"+":
            return rest.decode("utf-8", "replace")
        if prefix == b"-":
            return Err(rest.decode("utf-8", "replace"))
        if prefix == b":":
            return int(rest)
        if prefix == b"$":
            n = int(rest)
            if n < 0:
                return None
            data = self._exact(n + 2)
            return data[:-2].decode("utf-8", "replace")
        if prefix == b"*":
            n = int(rest)
            if n < 0:
                return None
            return [self.read_reply() for _ in range(n)]
        if prefix == b"%":
            n = int(rest)
            d = {}
            for _ in range(n):
                k = self.read_reply()
                v = self.read_reply()
                d[k] = v
            return d
        if prefix == b"~":
            return [self.read_reply() for _ in range(int(rest))]
        if prefix == b">":
            return [self.read_reply() for _ in range(int(rest))]
        if prefix == b"_":
            return None
        if prefix == b",":
            return float(rest)
        if prefix == b"#":
            return rest == b"t"
        raise ProtocolError("unknown RESP prefix: %r" % line)

    def cmd(self, *args):
        self.send_raw(encode(*args))
        return self.read_reply()

    def cmd_bytes(self, *args):
        """Binary-safe variant: returns raw bytes for bulk strings."""
        self.send_raw(encode(*args))
        return self._read_raw()

    def _read_raw(self):
        line = self._line()
        prefix, rest = line[:1], line[1:]
        if prefix == b"$":
            n = int(rest)
            if n < 0:
                return None
            data = self._exact(n + 2)
            return data[:-2]
        if prefix == b"*":
            n = int(rest)
            if n < 0:
                return None
            return [self._read_raw() for _ in range(n)]
        if prefix == b"+":
            return rest
        if prefix == b"-":
            return Err(rest.decode("utf-8", "replace"))
        if prefix == b":":
            return int(rest)
        if prefix == b"_":
            return None
        raise ProtocolError("unexpected prefix %r" % line)

    def close(self):
        if not self.closed:
            self.closed = True
            try:
                self.sock.close()
            except OSError:
                pass


class Server:
    """Starts credis on an ephemeral port with a throwaway data directory."""

    def __init__(self, *extra, keep_dir=None):
        ensure_built()
        self.dir = keep_dir or tempfile.mkdtemp(prefix="credis-test-")
        self.extra = list(extra)
        self.proc = None
        self.port = None
        self.start()

    def start(self):
        args = [BIN, "--port", "0", "--dir", self.dir, "--appendfsync", "no"] + self.extra
        self.proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        line = self.proc.stdout.readline()
        if "listening on" not in line:
            err = self.proc.stderr.read() if self.proc.stderr else ""
            raise RuntimeError("credis failed to start: %r %s" % (line, err))
        self.port = int(line.rsplit(":", 1)[1].split()[0])
        deadline = time.time() + 5
        while time.time() < deadline:
            try:
                s = socket.create_connection(("127.0.0.1", self.port), timeout=0.5)
                s.close()
                return self
            except OSError:
                time.sleep(0.02)
        raise RuntimeError("credis did not accept connections")

    def client(self, **kw):
        return Client("127.0.0.1", self.port, **kw)

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=3)
        if self.proc:
            for stream in (self.proc.stdout, self.proc.stderr):
                try:
                    if stream:
                        stream.close()
                except OSError:
                    pass

    def restart(self):
        self.stop()
        return self.start()

    def cleanup(self):
        self.stop()
        if self.dir and os.path.isdir(self.dir) and not getattr(self, "keep_dir", None):
            shutil.rmtree(self.dir, ignore_errors=True)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.cleanup()
        return False


def redis_available():
    return shutil.which("redis-server") is not None and shutil.which("redis-cli") is not None


class RedisServer:
    """Real redis-server for differential conformance checks."""

    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="redis-ref-")
        port = free_port()
        args = ["redis-server", "--port", str(port), "--bind", "127.0.0.1", "--save", "",
                "--appendonly", "no", "--dir", self.dir, "--daemonize", "no", "--loglevel", "warning"]
        self.proc = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.port = port
        deadline = time.time() + 5
        while time.time() < deadline:
            try:
                s = socket.create_connection(("127.0.0.1", port), timeout=0.5)
                s.close()
                return
            except OSError:
                time.sleep(0.02)
        raise RuntimeError("redis-server did not start")

    def client(self, **kw):
        return Client("127.0.0.1", self.port, **kw)

    def cleanup(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        shutil.rmtree(self.dir, ignore_errors=True)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p
