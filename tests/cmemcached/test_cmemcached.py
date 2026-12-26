"""End-to-end tests for cmemcached — the memcached-compatible cache server in C+.

Every test starts the real release binary on an ephemeral localhost port and
talks the memcached text protocol over a TCP socket, so the tests cover the
parser, storage engine, expiry, LRU eviction and CLI end to end.

Run:  python3 -m pytest tests/cmemcached -q
"""
import os
import signal
import socket
import subprocess
import threading
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cmemcached"
BIN = PROJECT / "bin" / "cmemcached"

_built = {"done": False}


def binary():
    if not _built["done"]:
        if not BIN.exists():
            env = dict(os.environ)
            env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
            subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
        _built["done"] = True
    return BIN


class Server:
    """A running cmemcached process on an ephemeral port."""

    def __init__(self, *args):
        self.args = list(args)
        self.proc = subprocess.Popen(
            [str(binary()), "-p", "0", *self.args],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        self.port = None
        banner = ""
        deadline = time.time() + 10
        while time.time() < deadline:
            line = self.proc.stdout.readline()
            if not line:
                if self.proc.poll() is not None:
                    break
                continue
            banner += line
            if "listening on" in line:
                self.port = int(line.rsplit(":", 1)[1].split()[0])
                break
        if self.port is None:
            err = self.proc.stderr.read() if self.proc.poll() is not None else ""
            self.stop()
            raise RuntimeError(f"cmemcached did not start: {banner!r} {err!r}")

    def client(self):
        return Client(self.port)

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.stop()


class Client:
    """A tiny memcached text-protocol client over a raw socket."""

    def __init__(self, port):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.sock.settimeout(5)
        self.buf = b""

    # -- low level ---------------------------------------------------------
    def send(self, data):
        if isinstance(data, str):
            data = data.encode()
        self.sock.sendall(data)

    def _fill(self):
        chunk = self.sock.recv(65536)
        if not chunk:
            raise EOFError("connection closed by server")
        self.buf += chunk

    def line(self):
        while b"\r\n" not in self.buf:
            self._fill()
        line, self.buf = self.buf.split(b"\r\n", 1)
        return line

    def exact(self, n):
        while len(self.buf) < n:
            self._fill()
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def cmd(self, line):
        self.send(line + "\r\n")
        return self.line().decode()

    def silent(self, wait=0.15):
        """True when the server sends nothing within `wait` seconds."""
        self.sock.settimeout(wait)
        try:
            chunk = self.sock.recv(4096)
            self.buf += chunk
            return False
        except socket.timeout:
            return True
        finally:
            self.sock.settimeout(5)

    def closed(self, wait=1.0):
        self.sock.settimeout(wait)
        try:
            while True:
                chunk = self.sock.recv(4096)
                if not chunk:
                    return True
        except (socket.timeout, ConnectionResetError):
            return False
        finally:
            try:
                self.sock.settimeout(5)
            except OSError:
                pass

    # -- protocol helpers --------------------------------------------------
    def store(self, cmd, key, value, flags=0, exptime=0, extra=""):
        if isinstance(value, str):
            value = value.encode()
        head = f"{cmd} {key} {flags} {exptime} {len(value)}"
        if extra:
            head += " " + extra
        self.send(head.encode() + b"\r\n" + value + b"\r\n")
        return self.line().decode()

    def get(self, *keys):
        self.send(("get " + " ".join(keys) + "\r\n").encode())
        return self._read_values()

    def gets(self, *keys):
        self.send(("gets " + " ".join(keys) + "\r\n").encode())
        return self._read_values()

    def _read_values(self):
        out = {}
        while True:
            line = self.line()
            if line == b"END":
                return out
            parts = line.split()
            assert parts[0] == b"VALUE", line
            key = parts[1].decode()
            n = int(parts[3])
            data = self.exact(n)
            assert self.exact(2) == b"\r\n", "value not CRLF terminated"
            out[key] = (int(parts[2]), data, int(parts[4]) if len(parts) > 4 else None)

    def stats(self, sub=""):
        self.send((f"stats {sub}" if sub else "stats").encode() + b"\r\n")
        out = {}
        while True:
            line = self.line()
            if line == b"END":
                return out
            parts = line.decode().split(" ", 2)
            assert parts[0] == "STAT", line
            out[parts[1]] = parts[2] if len(parts) > 2 else ""

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


@pytest.fixture()
def server():
    srv = Server()
    yield srv
    srv.stop()


@pytest.fixture()
def client(server):
    c = server.client()
    yield c
    c.close()


# ====================================================================== #
# CLI, lifecycle and negative CLI options                                 #
# ====================================================================== #

def run_cli(*args):
    return subprocess.run([str(binary()), *args], capture_output=True, text=True, timeout=20)


def test_help_lists_protocol_and_options():
    r = run_cli("--help")
    assert r.returncode == 0
    assert "Usage: cmemcached" in r.stdout
    for flag in ("--port", "--listen", "--memory", "--conns", "--no-evict", "--selftest", "--version"):
        assert flag in r.stdout
    assert "get" in r.stdout and "stats" in r.stdout


def test_version():
    r = run_cli("--version")
    assert r.returncode == 0
    assert r.stdout.strip() == "cmemcached 0.1.0"
    r2 = run_cli("-V")
    assert r2.returncode == 0 and r2.stdout.strip() == "cmemcached 0.1.0"


def test_selftest_passes():
    r = run_cli("--selftest")
    assert r.returncode == 0, r.stdout + r.stderr
    assert "SELFTEST OK" in r.stdout
    assert " 0 failed" in r.stdout
    assert r.stdout.startswith("ok   version")


def test_unknown_option_is_rejected():
    r = run_cli("--bogus")
    assert r.returncode == 2
    assert "unknown option" in r.stderr


@pytest.mark.parametrize("args", [
    ["--port", "99999"],
    ["--port", "-1"],
    ["--port", "abc"],
    ["--memory", "0"],
    ["--memory", "huge"],
    ["--conns", "0"],
    ["--max-item-size", "8"],
    ["--max-item-size", "2m"],
    ["--factor", "1.0"],
    ["--factor", "nope"],
    ["--min-chunk", "4"],
    ["--threads", "0"],
    ["--port"],
])
def test_invalid_options_exit_2(args):
    r = run_cli(*args)
    assert r.returncode == 2, (args, r.stdout, r.stderr)


def test_listen_address_validated():
    r = run_cli("--listen", "not-an-address")
    assert r.returncode == 2
    assert "invalid listen address" in r.stderr


def test_port_in_use_fails_cleanly(server):
    r = run_cli("--port", str(server.port))
    assert r.returncode == 1
    assert "cannot bind" in r.stderr


def test_banner_and_graceful_shutdown():
    proc = subprocess.Popen([str(binary()), "-p", "0", "-m", "8"], stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    try:
        line = proc.stdout.readline()
        assert "listening on 127.0.0.1:" in line
        assert "8 MB memory" in line
        proc.send_signal(signal.SIGTERM)
        out, err = proc.communicate(timeout=5)
        assert proc.returncode == 0
        assert "cmemcached stopped" in out
    finally:
        if proc.poll() is None:
            proc.kill()


def test_connection_limit_with_connection_slots():
    with Server("-c", "2") as srv:
        c1 = srv.client()
        c2 = srv.client()
        assert c1.cmd("version").startswith("VERSION ")
        assert c2.cmd("version").startswith("VERSION ")
        c3 = srv.client()
        assert c3.line() == b"ERROR Too many open connections"
        assert c3.closed()
        c1.close()
        c2.close()
        c3.close()


def test_compat_flags_accepted():
    # -t and -U are accepted so memcached command lines run unchanged
    with Server("-t", "4", "-U", "0") as srv:
        c = srv.client()
        assert c.cmd("version") == "VERSION 0.1.0"
        settings = c.stats("settings")
        assert settings["num_threads"] == "1"
        c.close()


# ====================================================================== #
# Basic protocol                                                          #
# ====================================================================== #

def test_set_and_get_roundtrip(client):
    assert client.store("set", "k1", "hello") == "STORED"
    got = client.get("k1")
    assert got == {"k1": (0, b"hello", None)}


def test_flags_and_binary_safe_values(client):
    value = bytes(range(256)) + b"\r\n\r\nEND\r\n" + b"\x00\xff"
    assert client.store("set", "bin", value, flags=0xDEADBEEF) == "STORED"
    flags, data, _ = client.get("bin")["bin"]
    assert flags == 0xDEADBEEF
    assert data == value


def test_empty_value(client):
    assert client.store("set", "empty", b"") == "STORED"
    assert client.get("empty")["empty"][1] == b""


def test_get_multiple_keys_and_miss(client):
    client.store("set", "a", "1")
    client.store("set", "b", "2")
    got = client.get("a", "missing", "b", "a")
    assert set(got) == {"a", "b"}
    assert got["a"][1] == b"1" and got["b"][1] == b"2"
    assert client.get("missing") == {}


def test_get_without_keys_is_error(client):
    assert client.cmd("get") == "ERROR"


def test_gets_returns_cas_and_cas_semantics(client):
    assert client.store("set", "k", "v1") == "STORED"
    _, _, cas1 = client.gets("k")["k"]
    assert cas1 is not None and cas1 > 0
    # wrong cas -> EXISTS
    assert client.store("cas", "k", "v2", extra=str(cas1 + 1)) == "EXISTS"
    assert client.get("k")["k"][1] == b"v1"
    # missing key -> NOT_FOUND
    assert client.store("cas", "nope", "v", extra="99") == "NOT_FOUND"
    # correct cas -> STORED with a new cas id
    assert client.store("cas", "k", "v2", extra=str(cas1)) == "STORED"
    _, _, cas2 = client.gets("k")["k"]
    assert cas2 > cas1
    assert client.get("k")["k"][1] == b"v2"


def test_add_and_replace(client):
    assert client.store("add", "k", "first") == "STORED"
    assert client.store("add", "k", "second") == "NOT_STORED"
    assert client.get("k")["k"][1] == b"first"
    assert client.store("replace", "k", "replaced") == "STORED"
    assert client.get("k")["k"][1] == b"replaced"
    assert client.store("replace", "absent", "x") == "NOT_STORED"
    assert client.get("absent") == {}


def test_append_and_prepend(client):
    assert client.store("append", "missing", "x") == "NOT_STORED"
    assert client.store("prepend", "missing", "x") == "NOT_STORED"
    client.store("set", "k", "mid", flags=7)
    assert client.store("append", "k", "end") == "STORED"
    assert client.store("prepend", "k", "be") == "STORED"
    flags, data, _ = client.get("k")["k"]
    assert flags == 7
    assert data == b"bemidend"


def test_delete(client):
    client.store("set", "k", "v")
    assert client.cmd("delete k") == "DELETED"
    assert client.cmd("delete k") == "NOT_FOUND"
    assert client.get("k") == {}
    # legacy "delete <key> <hold>" form is accepted
    client.store("set", "k2", "v")
    assert client.cmd("delete k2 0") == "DELETED"


def test_incr_decr(client):
    client.store("set", "n", "10")
    assert client.cmd("incr n 5") == "15"
    assert client.get("n")["n"][1] == b"15"
    assert client.cmd("decr n 20") == "0"
    assert client.get("n")["n"][1] == b"0 "
    assert client.cmd("incr n 1000") == "1000"
    assert client.get("n")["n"][1] == b"1000"
    assert client.cmd("decr n 1") == "999"
    # memcached pads shortened values with spaces to keep the item length
    assert client.get("n")["n"][1] == b"999 "
    assert client.cmd("incr n 1") == "1000"
    # uint64 wrap-around
    client.store("set", "big", str(2 ** 64 - 1))
    assert client.cmd("incr big 1") == "0"
    # missing key, non-numeric value, bad delta
    assert client.cmd("incr nope 1") == "NOT_FOUND"
    assert client.cmd("decr nope 1") == "NOT_FOUND"
    client.store("set", "txt", "abc")
    assert client.cmd("incr txt 1") == "CLIENT_ERROR cannot increment or decrement non-numeric value"
    assert client.cmd("incr n abc") == "CLIENT_ERROR invalid numeric delta argument"


def test_touch_gat_gats(client):
    client.store("set", "k", "abc", flags=3)
    assert client.cmd("touch k 100") == "TOUCHED"
    assert client.cmd("touch nope 100") == "NOT_FOUND"
    client.send("gat 100 k\r\n")
    assert client.line() == b"VALUE k 3 3"
    assert client.exact(3) == b"abc" and client.exact(2) == b"\r\n"
    assert client.line() == b"END"
    # gats carries the cas id
    client.send("gats 100 k\r\n")
    parts = client.line().split()
    assert parts[:4] == [b"VALUE", b"k", b"3", b"3"]
    assert int(parts[4]) > 0
    assert client.exact(3) == b"abc" and client.exact(2) == b"\r\n"
    assert client.line() == b"END"
    # gat on a missing key is a miss
    client.send("gat 100 nope\r\n")
    assert client.line() == b"END"


def test_noreply_commands(client):
    client.send("set k 0 0 1 noreply\r\nv\r\n")
    assert client.silent()
    assert client.get("k")["k"][1] == b"v"
    client.store("set", "n", "1")
    client.send("set k 0 0 1 noreply\r\nw\r\n")
    client.send("delete k noreply\r\n")
    client.send("incr n 1 noreply\r\n")
    client.send("touch k 100 noreply\r\n")
    client.send("flush_all noreply\r\n")
    assert client.silent(0.25)
    assert client.get("k") == {}
    assert client.get("n") == {}


def test_pipelining(client):
    payload = b"".join(f"set p{i} 0 0 3\r\nv{i:02d}\r\n".encode() for i in range(50))
    client.send(payload)
    for i in range(50):
        assert client.line() == b"STORED"
    client.send(b"".join(f"get p{i}\r\n".encode() for i in range(50)))
    for i in range(50):
        assert client.line() == f"VALUE p{i} 0 3".encode()
        assert client.exact(3) == f"v{i:02d}".encode() and client.exact(2) == b"\r\n"
        assert client.line() == b"END"


def test_commands_split_across_packets(client):
    client.send("set split 0 0 5\r\nhe")
    time.sleep(0.05)
    client.send("llo\r\n")
    assert client.line() == b"STORED"
    client.send("get sp")
    time.sleep(0.05)
    client.send("lit\r\n")
    assert client.line() == b"VALUE split 0 5"
    assert client.exact(5) == b"hello"
    assert client.exact(2) == b"\r\n"
    assert client.line() == b"END"


def test_large_value_roundtrip(client):
    value = os.urandom(500 * 1024)
    assert client.store("set", "large", value) == "STORED"
    flags, data, _ = client.get("large")["large"]
    assert len(data) == len(value)
    assert data == value


def test_key_length_limits(client):
    key250 = "k" * 250
    assert client.store("set", key250, "ok") == "STORED"
    assert client.get(key250)[key250][1] == b"ok"
    key251 = "k" * 251
    assert client.store("set", key251, "no") == "CLIENT_ERROR bad command line format"
    # the trailing data line is parsed as a command and errors too
    assert client.line() == b"ERROR"
    assert client.cmd("get " + key251) == "CLIENT_ERROR bad command line format"


def test_bare_lf_line_endings(client):
    client.send(b"set lf 0 0 2\r\nhi\r\nget lf\n")
    assert client.line() == b"STORED"
    assert client.line() == b"VALUE lf 0 2"
    assert client.exact(2) == b"hi" and client.exact(2) == b"\r\n"
    assert client.line() == b"END"


def test_version_verbosity_quit(client):
    assert client.cmd("version") == "VERSION 0.1.0"
    assert client.cmd("verbosity 0") == "OK"
    client.send("verbosity 0 noreply\r\n")
    assert client.silent()
    assert client.cmd("verbosity 0") == "OK"
    client.send("quit\r\n")
    assert client.closed()


# ====================================================================== #
# Negative protocol tests                                                 #
# ====================================================================== #

def test_unknown_and_empty_commands(client):
    assert client.cmd("bogus") == "ERROR"
    assert client.cmd("") == "ERROR"
    assert client.cmd("getx foo") == "ERROR"
    assert client.cmd("SET a 0 0 1") == "ERROR"


@pytest.mark.parametrize("line", [
    "set", "set k", "set k 0", "set k 0 0", "set k 0 0 x", "set k 0 0 -1",
    "set k 0 0 1 extra", "set k x 0 1", "set k 0 x 1", "cas k 0 0 1",
    "cas k 0 0 1 x", "set k k 0 0 1",
])
def test_malformed_storage_lines(client, line):
    assert client.cmd(line) == "CLIENT_ERROR bad command line format"


def test_bad_data_chunk_keeps_server_alive(client):
    client.send("set bd 0 0 3\r\nabcXX")
    assert client.line() == b"CLIENT_ERROR bad data chunk"
    assert client.store("set", "ok", "1") == "STORED"
    assert client.get("ok")["ok"][1] == b"1"


def test_oversized_line_closes_connection(client):
    client.send("get " + "k" * 9000 + "\r\n")
    assert client.line() == b"CLIENT_ERROR line too long"
    assert client.closed()


def test_oversize_declared_value_is_swallowed(client):
    # default item limit is 1 MiB; declare 2 MiB and stream it
    big = b"x" * (2 * 1024 * 1024)
    client.send(f"set toobig 0 0 {len(big)}\r\n".encode())
    assert client.line() == b"SERVER_ERROR object too large for cache"
    client.send(big + b"\r\n")
    assert client.store("set", "after", "ok") == "STORED"
    assert client.get("toobig") == {}
    assert client.get("after")["after"][1] == b"ok"


def test_oversized_item_with_max_item_cli_option():
    with Server("-I", "4k") as srv:
        c = srv.client()
        assert c.store("set", "small", b"a" * 3000) == "STORED"
        assert c.store("set", "big", b"a" * 5000) == "SERVER_ERROR object too large for cache"
        assert c.store("append", "small", b"b" * 2000) == "SERVER_ERROR object too large for cache"
        assert len(c.get("small")["small"][1]) == 3000
        c.close()


def test_invalid_keys_and_arguments(client):
    assert client.cmd("delete") == "CLIENT_ERROR bad command line format"
    assert client.cmd("delete a b") == "CLIENT_ERROR bad command line format"
    assert client.cmd("touch") == "CLIENT_ERROR bad command line format"
    assert client.cmd("touch k") == "CLIENT_ERROR bad command line format"
    assert client.cmd("touch k 1 extra") == "CLIENT_ERROR bad command line format"
    assert client.cmd("incr k") == "CLIENT_ERROR bad command line format"
    assert client.cmd("flush_all x") == "CLIENT_ERROR bad command line format"
    assert client.cmd("flush_all -5") == "CLIENT_ERROR bad command line format"
    assert client.cmd("stats bogus") == "ERROR"
    assert client.cmd("verbosity") == "CLIENT_ERROR bad command line format"
    # a key containing a control character is rejected
    assert client.cmd("get a\x01b") == "CLIENT_ERROR bad command line format"
    # server still healthy
    assert client.cmd("version") == "VERSION 0.1.0"


# ====================================================================== #
# Expiry, flush and LRU                                                   #
# ====================================================================== #

def test_relative_expiry(client):
    assert client.store("set", "e", "v", exptime=2) == "STORED"
    assert client.store("set", "unfetched", "v", exptime=2) == "STORED"
    assert "e" in client.get("e")
    time.sleep(2.3)
    assert client.get("e") == {}
    st = client.stats()
    assert int(st["get_expired"]) >= 1
    # "unfetched" was never read before it expired
    assert client.get("unfetched") == {}
    assert int(client.stats()["expired_unfetched"]) >= 1


def test_absolute_expiry(client):
    now = int(time.time())
    assert client.store("set", "past", "v", exptime=now - 10) == "STORED"
    assert client.get("past") == {}
    assert client.store("set", "future", "v", exptime=now + 2) == "STORED"
    assert client.get("future")["future"][1] == b"v"
    time.sleep(2.3)
    assert client.get("future") == {}


def test_negative_expiry(client):
    assert client.store("set", "neg", "v", exptime=-1) == "STORED"
    assert client.get("neg") == {}


def test_touch_and_gat_change_expiry(client):
    client.store("set", "k", "v", exptime=2)
    assert client.cmd("touch k 60") == "TOUCHED"
    time.sleep(2.3)
    assert "k" in client.get("k")
    assert client.cmd("touch k -1") == "TOUCHED"
    assert client.get("k") == {}
    client.store("set", "g", "v", exptime=2)
    client.send("gat 60 g\r\n")
    assert client.line() == b"VALUE g 0 1"
    assert client.exact(1) == b"v" and client.exact(2) == b"\r\n" and client.line() == b"END"
    time.sleep(2.3)
    assert "g" in client.get("g")


def test_flush_all_immediate(client):
    client.store("set", "a", "1")
    client.store("set", "b", "2")
    assert client.cmd("flush_all") == "OK"
    assert client.get("a", "b") == {}
    # storing after the flush works and the new item survives
    client.store("set", "c", "3")
    assert client.get("c")["c"][1] == b"3"
    assert int(client.stats()["cmd_flush"]) == 1


def test_flush_all_delayed(client):
    client.store("set", "a", "1")
    assert client.cmd("flush_all 1") == "OK"
    # still valid right after the command
    assert "a" in client.get("a")
    # an item stored after the command is not affected by the pending flush
    client.store("set", "new", "2")
    time.sleep(1.3)
    assert client.get("a") == {}
    assert client.get("new")["new"][1] == b"2"


def test_expired_item_is_replaced_by_add_and_set(client):
    client.store("set", "a", "old", exptime=-1)
    assert client.store("add", "a", "new") == "STORED"
    assert client.get("a")["a"][1] == b"new"


def test_lru_eviction_under_memory_budget():
    with Server("-m", "2") as srv:
        c = srv.client()
        value = b"x" * 4096
        for i in range(600):
            assert c.store("set", f"ev{i}", value) == "STORED"
        st = c.stats()
        assert int(st["evictions"]) > 0
        assert int(st["limit_maxbytes"]) == 2 * 1024 * 1024
        assert int(st["curr_items"]) < 600
        assert int(st["total_items"]) == 600
        # the oldest keys were evicted, the newest are still there
        assert c.get("ev0") == {}
        assert int(c.get("ev599")["ev599"][0]) == 0
        assert len(c.get("ev599")["ev599"][1]) == 4096
        items = c.stats("items")
        evicted = [int(v) for k, v in items.items() if k.endswith(":evicted")]
        assert sum(evicted) > 0
        slabs = c.stats("slabs")
        assert int(slabs["total_malloced"]) <= 2 * 1024 * 1024
        assert int(slabs["active_slabs"]) >= 1
        c.close()


def test_no_eviction_mode_returns_server_error():
    with Server("-m", "1", "-M") as srv:
        c = srv.client()
        value = b"y" * 4096
        errors = 0
        stored = 0
        for i in range(400):
            resp = c.store("set", f"ne{i}", value)
            if resp == "STORED":
                stored += 1
            elif resp == "SERVER_ERROR out of memory storing object":
                errors += 1
            else:
                raise AssertionError(resp)
        assert errors > 0 and stored > 0
        st = c.stats()
        assert int(st["evictions"]) == 0
        assert int(st["curr_items"]) == stored
        # the stored items are still readable
        assert len(c.get("ne0")["ne0"][1]) == 4096
        c.close()


def test_replacing_an_item_reuses_memory():
    with Server("-m", "1", "-M") as srv:
        c = srv.client()
        value = b"z" * 4096
        for i in range(200):
            assert c.store("set", f"r{i}", value) == "STORED"
        # overwriting the same keys must not need new memory
        for i in range(200):
            assert c.store("set", f"r{i}", value) == "STORED"
        assert int(c.stats()["curr_items"]) == 200
        c.close()


def test_hash_table_growth_with_many_keys():
    with Server("-m", "64") as srv:
        c = srv.client()
        n = 20000
        batch = []
        for i in range(n):
            batch.append(f"set hg{i} 0 0 5\r\nval{i % 10:02d}\r\n".encode())
            if len(batch) == 500:
                c.send(b"".join(batch))
                batch.clear()
                for _ in range(500):
                    assert c.line() == b"STORED"
        if batch:
            c.send(b"".join(batch))
            for _ in range(len(batch)):
                assert c.line() == b"STORED"
        assert int(c.stats()["curr_items"]) == n
        for i in range(0, n, 97):
            got = c.get(f"hg{i}")
            assert got[f"hg{i}"][1] == f"val{i % 10:02d}".encode()
        # delete half, verify misses
        for i in range(0, 1000):
            assert c.cmd(f"delete hg{i}") == "DELETED"
        assert c.get("hg0") == {}
        assert int(c.stats()["curr_items"]) == n - 1000
        c.close()


# ====================================================================== #
# Stats                                                                   #
# ====================================================================== #

def test_stats_general_counters(client):
    client.store("set", "a", "1")
    client.store("set", "b", "2")
    client.get("a")
    client.get("a", "missing")
    client.cmd("delete b")
    client.cmd("delete b")
    client.store("set", "n", "1")
    client.cmd("incr n 1")
    client.cmd("touch a 100")
    st = client.stats()
    required = [
        "pid", "uptime", "time", "version", "pointer_size", "curr_connections",
        "total_connections", "cmd_get", "cmd_set", "cmd_flush", "cmd_touch",
        "get_hits", "get_misses", "get_expired", "get_flushed", "delete_hits",
        "delete_misses", "incr_hits", "incr_misses", "decr_hits", "decr_misses",
        "cas_hits", "cas_misses", "cas_badval", "touch_hits", "touch_misses",
        "bytes_read", "bytes_written", "limit_maxbytes", "curr_items",
        "total_items", "evictions", "reclaimed", "expired_unfetched",
        "evicted_unfetched", "threads",
    ]
    for key in required:
        assert key in st, key
    assert st["version"] == "0.1.0"
    assert st["threads"] == "1"
    assert int(st["limit_maxbytes"]) == 64 * 1024 * 1024
    assert int(st["cmd_get"]) == 2
    assert int(st["get_hits"]) == 2          # "a" + second "a"
    assert int(st["get_misses"]) == 1
    assert int(st["cmd_set"]) == 3
    assert int(st["total_items"]) == 3
    assert int(st["curr_items"]) == 2        # a + n
    assert int(st["delete_hits"]) == 1
    assert int(st["delete_misses"]) == 1
    assert int(st["incr_hits"]) == 1
    assert int(st["touch_hits"]) == 1
    assert int(st["cmd_touch"]) == 1
    assert int(st["cas_misses"]) == 0
    assert int(st["bytes_read"]) > 0 and int(st["bytes_written"]) > 0


def test_stats_sections(server):
    client = server.client()
    client.store("set", "x", "hello", flags=5)
    client.get("x")
    items = client.stats("items")
    assert any(k.endswith(":number") for k in items)
    slabs = client.stats("slabs")
    assert "active_slabs" in slabs and "total_malloced" in slabs
    chunk_sizes = sorted(int(v) for k, v in slabs.items() if k.endswith(":chunk_size"))
    assert chunk_sizes == sorted(chunk_sizes) and min(chunk_sizes) == 96
    assert any(k.endswith(":chunks_per_page") for k in slabs)
    assert any(k.endswith(":used_chunks") for k in slabs)
    sizes = client.stats("sizes")
    assert sum(int(v) for v in sizes.values()) == 1
    settings = client.stats("settings")
    assert settings["maxbytes"] == str(64 * 1024 * 1024)
    assert settings["evictions"] == "on"
    assert settings["max_item_size"] == "1048576"
    assert int(settings["tcpport"]) == server.port
    client.close()


def test_stats_reset(client):
    client.store("set", "k", "v")
    client.get("k")
    assert client.cmd("stats reset") == "RESET"
    st = client.stats()
    assert int(st["cmd_get"]) == 0
    assert int(st["get_hits"]) == 0
    assert int(st["cmd_set"]) == 0
    assert int(st["curr_items"]) == 1  # gauges survive a reset
    assert int(st["total_items"]) == 1


def test_stats_connection_counter():
    with Server() as srv:
        c1 = srv.client()
        c2 = srv.client()
        assert int(c1.stats()["curr_connections"]) == 3  # listener + 2 clients
        assert int(c1.stats()["total_connections"]) == 3
        c2.close()
        time.sleep(0.1)
        assert int(c1.stats()["curr_connections"]) == 2
        c1.close()


# ====================================================================== #
# Concurrency                                                             #
# ====================================================================== #

def test_many_concurrent_clients(server):
    errors = []

    def worker(n):
        try:
            c = Client(server.port)
            for i in range(150):
                key = f"t{n}_{i}"
                assert c.store("set", key, f"value-{n}-{i}") == "STORED"
                got = c.get(key)
                assert got[key][1] == f"value-{n}-{i}".encode()
            c.close()
        except Exception as exc:  # pragma: no cover - shown on failure
            errors.append((n, exc))

    threads = [threading.Thread(target=worker, args=(n,)) for n in range(8)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert errors == []
    c = server.client()
    assert int(c.stats()["curr_items"]) == 8 * 150
    assert int(c.stats()["get_misses"]) == 0
    c.close()


def test_ephemeral_port_is_reported_on_stdout():
    with Server() as srv:
        assert srv.port > 0
        c = srv.client()
        assert c.cmd("version") == "VERSION 0.1.0"
        c.close()


# ====================================================================== #
# End-to-end scenario                                                     #
# ====================================================================== #

def test_end_to_end_session(server):
    """A realistic session: cache items with TTLs, counters, a flush and stats."""
    c = server.client()
    c.store("set", "session:user:42", '{"name":"ada","plan":"pro"}', flags=11, exptime=60)
    c.store("set", "session:user:43", '{"name":"grace"}', flags=11, exptime=60)
    c.store("set", "rate:42", "0")
    for _ in range(3):
        assert c.cmd("incr rate:42 1") == str(_ + 1)
    assert set(c.get("session:user:42", "session:user:43")) == {"session:user:42", "session:user:43"}
    assert c.cmd("delete session:user:43") == "DELETED"
    assert c.get("session:user:43") == {}
    _, _, cas = c.gets("session:user:42")["session:user:42"]
    assert c.store("cas", "session:user:42", '{"name":"ada","plan":"team"}', flags=11,
                   exptime=60, extra=str(cas)) == "STORED"
    assert b"team" in c.get("session:user:42")["session:user:42"][1]
    st = c.stats()
    assert int(st["curr_items"]) == 2
    assert int(st["incr_hits"]) == 3
    assert int(st["get_hits"]) >= 4
    assert int(st["cas_hits"]) == 1
    assert c.cmd("flush_all") == "OK"
    assert c.get("session:user:42") == {}
    assert c.get("rate:42") == {}          # flushed items are reclaimed lazily on access
    assert int(c.stats()["curr_items"]) == 0
    c.close()


def test_300_commands_on_one_connection(server):
    c = server.client()
    payload = b"".join(f"set s{i} 0 0 1\r\n{i % 10}\r\n".encode() for i in range(300))
    c.send(payload)
    for i in range(300):
        assert c.line() == b"STORED"
    c.send(b"".join(f"get s{i}\r\n".encode() for i in range(300)))
    for i in range(300):
        assert c.line() == f"VALUE s{i} 0 1".encode()
        assert c.exact(1) == str(i % 10).encode()
        assert c.exact(2) == b"\r\n" and c.line() == b"END"
    c.close()
