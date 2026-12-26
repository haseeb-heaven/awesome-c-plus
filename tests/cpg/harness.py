"""Shared test harness for cpg.

Contains a from-scratch PostgreSQL v3 wire-protocol client (text format,
md5 + SCRAM-SHA-256 auth) and a server launcher used by the test modules.
"""
import base64
import hashlib
import hmac
import os
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
APP = os.path.join(ROOT, "apps", "cpg")
BIN = os.path.join(APP, "bin", "cpg")

_BUILT = False


def ensure_built():
    global _BUILT
    if _BUILT and os.path.exists(BIN):
        return BIN
    if os.path.exists(BIN) and os.environ.get("CPG_SKIP_BUILD") == "1":
        _BUILT = True
        return BIN
    env = dict(os.environ)
    env.setdefault("CPLUS", os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin/c+"))
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True, env=env,
                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    _BUILT = True
    return BIN


class PgError(Exception):
    def __init__(self, fields):
        self.fields = fields
        self.code = fields.get("C", "")
        self.message = fields.get("M", "")
        self.severity = fields.get("S", "")
        super().__init__("%s: %s (%s)" % (self.severity, self.message, self.code))


def _md5_hex(b):
    return hashlib.md5(b).hexdigest()


class PgClient:
    def __init__(self, host="127.0.0.1", port=5432, user="cpg", database="cpg", password=None, timeout=10):
        self.host = host
        self.port = port
        self.user = user
        self.database = database
        self.password = password
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.buf = b""
        self.params = {}
        self.ready_status = "I"

    # -- low-level framing -------------------------------------------------
    def _send(self, mtype, payload):
        self.sock.sendall(mtype + struct.pack("!I", len(payload) + 4) + payload)

    def _recv_exact(self, n):
        while len(self.buf) < n:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise ConnectionError("server closed the connection")
            self.buf += chunk
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def _read_msg(self):
        hdr = self._recv_exact(5)
        mtype = hdr[:1].decode()
        (length,) = struct.unpack("!I", hdr[1:])
        body = self._recv_exact(length - 4) if length > 4 else b""
        return mtype, body

    @staticmethod
    def _parse_error(body):
        fields = {}
        i = 0
        while i < len(body) and body[i] != 0:
            key = chr(body[i])
            j = body.index(0, i + 1)
            fields[key] = body[i + 1:j].decode("utf-8", "replace")
            i = j + 1
        return fields

    # -- connection startup / auth ----------------------------------------
    def startup(self, ssl_request=False):
        if ssl_request:
            self.sock.sendall(struct.pack("!II", 8, 80877103))
            resp = self._recv_exact(1)
            if resp != b"N":
                raise AssertionError("expected SSL refusal 'N', got %r" % resp)
        params = b"user\x00" + self.user.encode() + b"\x00database\x00" + self.database.encode() + b"\x00client_encoding\x00UTF8\x00\x00"
        self.sock.sendall(struct.pack("!II", len(params) + 8, 196608) + params)
        self._auth_loop()
        return self

    def _auth_loop(self):
        scram = {}
        while True:
            mtype, body = self._read_msg()
            if mtype == "R":
                (code,) = struct.unpack("!I", body[:4])
                if code == 0:
                    continue
                if code == 3:
                    pw = (self.password or "").encode() + b"\x00"
                    self._send(b"p", pw)
                elif code == 5:
                    salt = body[4:8]
                    inner = _md5_hex((self.password or "").encode() + self.user.encode()).encode()
                    outer = _md5_hex(inner + salt)
                    self._send(b"p", b"md5" + outer.encode() + b"\x00")
                elif code == 10:
                    mechs = [m for m in body[4:].split(b"\x00") if m]
                    if b"SCRAM-SHA-256" not in mechs:
                        raise AssertionError("server did not offer SCRAM-SHA-256: %r" % mechs)
                    nonce = base64.b64encode(os.urandom(18)).decode()
                    scram["nonce"] = nonce
                    scram["first_bare"] = "n=,r=%s" % nonce
                    first = ("n,," + scram["first_bare"]).encode()
                    payload = b"SCRAM-SHA-256\x00" + struct.pack("!I", len(first)) + first
                    self._send(b"p", payload)
                elif code == 11:
                    server_first = body[4:].decode()
                    parts = dict(p.split("=", 1) for p in server_first.split(","))
                    salt = base64.b64decode(parts["s"])
                    iters = int(parts["i"])
                    salted = hashlib.pbkdf2_hmac("sha256", (self.password or "").encode(), salt, iters)
                    client_key = hmac.new(salted, b"Client Key", hashlib.sha256).digest()
                    stored_key = hashlib.sha256(client_key).digest()
                    no_proof = "c=biws,r=%s" % parts["r"]
                    auth_msg = "%s,%s,%s" % (scram["first_bare"], server_first, no_proof)
                    client_sig = hmac.new(stored_key, auth_msg.encode(), hashlib.sha256).digest()
                    proof = bytes(a ^ b for a, b in zip(client_key, client_sig))
                    final = "%s,p=%s" % (no_proof, base64.b64encode(proof).decode())
                    self._send(b"p", final.encode())
                    scram["salted"] = salted
                    scram["auth_msg"] = auth_msg
                elif code == 12:
                    server_final = body[4:].decode()
                    v = base64.b64decode(server_final.split("v=", 1)[1])
                    server_key = hmac.new(scram["salted"], b"Server Key", hashlib.sha256).digest()
                    expect = hmac.new(server_key, scram["auth_msg"].encode(), hashlib.sha256).digest()
                    if v != expect:
                        raise AssertionError("SCRAM server signature mismatch")
                else:
                    raise AssertionError("unsupported auth code %d" % code)
            elif mtype == "S":
                k, v = body.split(b"\x00")[:2]
                self.params[k.decode()] = v.decode()
            elif mtype == "K":
                pass
            elif mtype == "E":
                raise PgError(self._parse_error(body))
            elif mtype == "Z":
                self.ready_status = body[:1].decode()
                return
            else:
                raise AssertionError("unexpected startup message %r" % mtype)

    # -- simple query ------------------------------------------------------
    def simple(self, sql):
        """Run a simple query string; return list of results (dicts)."""
        self._send(b"Q", sql.encode() + b"\x00")
        results = []
        current = None
        error = None
        while True:
            mtype, body = self._read_msg()
            if mtype == "T":
                ncols = struct.unpack("!H", body[:2])[0]
                off = 2
                cols = []
                for _ in range(ncols):
                    end = body.index(0, off)
                    cols.append(body[off:end].decode())
                    off = end + 1 + 18
                current = {"columns": cols, "rows": [], "tag": ""}
            elif mtype == "D":
                ncols = struct.unpack("!H", body[:2])[0]
                off = 2
                row = []
                for _ in range(ncols):
                    (ln,) = struct.unpack("!i", body[off:off + 4])
                    off += 4
                    if ln < 0:
                        row.append(None)
                    else:
                        row.append(body[off:off + ln].decode())
                        off += ln
                if current is None:
                    current = {"columns": [], "rows": [], "tag": ""}
                current["rows"].append(row)
            elif mtype == "C":
                tag = body[:-1].decode()
                if current is None:
                    current = {"columns": [], "rows": [], "tag": tag}
                current["tag"] = tag
                results.append(current)
                current = None
            elif mtype == "I":
                results.append({"columns": [], "rows": [], "tag": "", "empty": True})
            elif mtype == "E":
                error = PgError(self._parse_error(body))
            elif mtype == "N":
                pass
            elif mtype == "Z":
                self.ready_status = body[:1].decode()
                break
            else:
                raise AssertionError("unexpected message %r during simple query" % mtype)
        if error is not None:
            error.partial_results = results
            raise error
        return results

    def query(self, sql):
        """Run a single statement and return (columns, rows, tag)."""
        res = self.simple(sql)
        if not res:
            return [], [], ""
        r = res[-1]
        return r["columns"], r["rows"], r["tag"]

    def rows(self, sql):
        return self.query(sql)[1]

    def scalar(self, sql):
        rows = self.rows(sql)
        return rows[0][0] if rows else None

    # -- extended query protocol ------------------------------------------
    def _flush(self):
        pass

    def parse(self, name, sql, param_oids=()):
        payload = name.encode() + b"\x00" + sql.encode() + b"\x00" + struct.pack("!H", len(param_oids))
        for oid in param_oids:
            payload += struct.pack("!I", oid)
        self._send(b"P", payload)

    def bind(self, portal, name, params=(), param_formats=(), result_formats=()):
        payload = portal.encode() + b"\x00" + name.encode() + b"\x00"
        payload += struct.pack("!H", len(param_formats))
        for f in param_formats:
            payload += struct.pack("!H", f)
        payload += struct.pack("!H", len(params))
        for p in params:
            if p is None:
                payload += struct.pack("!i", -1)
            else:
                b = str(p).encode()
                payload += struct.pack("!i", len(b)) + b
        payload += struct.pack("!H", len(result_formats))
        for f in result_formats:
            payload += struct.pack("!H", f)
        self._send(b"B", payload)

    def describe(self, kind, name):
        self._send(b"D", kind.encode() + name.encode() + b"\x00")

    def execute(self, portal, max_rows=0):
        self._send(b"E", portal.encode() + b"\x00" + struct.pack("!I", max_rows))

    def close_stmt(self, kind, name):
        self._send(b"C", kind.encode() + name.encode() + b"\x00")

    def sync(self):
        self._send(b"S", b"")

    def extended(self, sql, params=(), stmt_name="", portal="", describe=True, close=True):
        """Full extended-protocol round trip returning rows/columns/errors."""
        self.parse(stmt_name, sql)
        self.bind(portal, stmt_name, params)
        if describe:
            self.describe("P", portal)
        self.execute(portal)
        if close:
            self.close_stmt("P", portal)
            self.close_stmt("S", stmt_name)
        self.sync()
        cols, rows, param_desc = [], [], []
        completed = []
        error = None
        no_data = False
        empty = False
        while True:
            mtype, body = self._read_msg()
            if mtype == "1":
                pass
            elif mtype == "2":
                pass
            elif mtype == "3":
                pass
            elif mtype == "t":
                n = struct.unpack("!H", body[:2])[0]
                param_desc = list(struct.unpack("!" + "I" * n, body[2:2 + 4 * n])) if n else []
            elif mtype == "T":
                ncols = struct.unpack("!H", body[:2])[0]
                off = 2
                cols = []
                for _ in range(ncols):
                    end = body.index(0, off)
                    cols.append(body[off:end].decode())
                    off = end + 1 + 18
            elif mtype == "D":
                ncols = struct.unpack("!H", body[:2])[0]
                off = 2
                row = []
                for _ in range(ncols):
                    (ln,) = struct.unpack("!i", body[off:off + 4])
                    off += 4
                    if ln < 0:
                        row.append(None)
                    else:
                        row.append(body[off:off + ln].decode())
                        off += ln
                rows.append(row)
            elif mtype == "C":
                completed.append(body[:-1].decode())
            elif mtype == "n":
                no_data = True
            elif mtype == "I":
                empty = True
            elif mtype == "E":
                error = PgError(self._parse_error(body))
            elif mtype == "Z":
                self.ready_status = body[:1].decode()
                break
            elif mtype in ("N", "S"):
                pass
            else:
                raise AssertionError("unexpected message %r in extended round trip" % mtype)
        if error is not None:
            error.completed = completed
            raise error
        return {"columns": cols, "rows": rows, "completed": completed, "param_desc": param_desc, "no_data": no_data, "empty": empty}

    def close(self):
        try:
            self._send(b"X", b"")
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass


class CpgServer:
    """Starts `cpg serve` on an ephemeral port with a temporary data dir."""

    def __init__(self, data_dir=None, auth="trust", users=(), wal_sync="off", extra=()):
        self.data_dir = data_dir or tempfile.mkdtemp(prefix="cpg-test-")
        self.auth = auth
        self.users = list(users)
        self.wal_sync = wal_sync
        self.extra = list(extra)
        self.proc = None
        self.port = None
        self.log_path = os.path.join(self.data_dir, "server.log")
        self.tmp_created = data_dir is None

    def start(self):
        binary = ensure_built()
        cmd = [binary, "serve", "--data", self.data_dir, "--host", "127.0.0.1", "--port", "0",
               "--auth", self.auth, "--wal-sync", self.wal_sync, "--log", self.log_path]
        for u in self.users:
            cmd += ["--user", u]
        cmd += self.extra
        self.proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        line = self.proc.stdout.readline()
        m = re.search(r"listening on 127\.0\.0\.1:(\d+)", line)
        if not m:
            err = self.proc.stderr.read() if self.proc.poll() is not None else ""
            raise RuntimeError("cpg server failed to start: %r %s" % (line, err))
        self.port = int(m.group(1))
        return self

    def connect(self, user="cpg", database="cpg", password=None, ssl_request=False, **kw):
        c = PgClient("127.0.0.1", self.port, user=user, database=database, password=password, **kw)
        c.startup(ssl_request=ssl_request)
        return c

    def kill(self, sig="TERM"):
        if self.proc and self.proc.poll() is None:
            self.proc.send_signal(getattr(__import__("signal"), "SIG" + sig))
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)

    def stop(self):
        self.kill("TERM")

    def cleanup(self):
        self.kill("TERM")
        if self.tmp_created and os.path.isdir(self.data_dir):
            shutil.rmtree(self.data_dir, ignore_errors=True)

    def __enter__(self):
        return self.start()

    def __exit__(self, *exc):
        self.cleanup()
        return False


def run_cli(args, input_text=None, env=None, timeout=30):
    binary = ensure_built()
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.run([binary] + args, input=input_text, capture_output=True, text=True, env=e, timeout=timeout)
