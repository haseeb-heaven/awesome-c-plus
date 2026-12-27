"""Robustness tests for cmemcached: abrupt disconnects, seeded fuzzing and
signal shutdown."""
import os
import random
import signal
import socket
import subprocess
import time

from test_cmemcached import Server, binary


def _send_raw(port, payload, read=True, timeout=1.0):
    s = socket.create_connection(("127.0.0.1", port), timeout=2)
    try:
        s.sendall(payload)
        if not read:
            return b""
        s.settimeout(timeout)
        try:
            return s.recv(4096)
        except socket.timeout:
            return b""
    finally:
        s.close()


def test_partial_storage_command_then_disconnect_does_not_poison_server():
    with Server() as srv:
        # declare a 10-byte value, send 3 bytes, then vanish
        _send_raw(srv.port, b"set k 0 0 10\r\nabc", read=False)
        time.sleep(0.05)
        c = srv.client()
        try:
            self_assert_none(c)
            self_assert_ok(c, "set k 0 0 1\r\nv\r\n")
            c.send("get k\r\n")
            assert c.line() == b"VALUE k 0 1"
            assert c.exact(3) == b"v\r\n"
            assert c.line() == b"END"
        finally:
            c.close()


def self_assert_none(c):
    c.send("get k\r\n")
    assert c.line() == b"END"


def self_assert_ok(c, payload):
    c.send(payload)
    assert c.line() == b"STORED"


def test_many_abrupt_half_connections_leave_server_healthy():
    with Server() as srv:
        for payload in [b"", b"g", b"ge", b"get", b"get ", b"set k 0 0 5\r\n12", b"delete\r\n", b"\r\n"]:
            for _ in range(5):
                _send_raw(srv.port, payload, read=False)
        c = srv.client()
        try:
            self_assert_ok(c, "set healthy 0 0 2\r\nok\r\n")
            c.send("get healthy\r\n")
            hdr = c.line()
            assert hdr == b"VALUE healthy 0 2", hdr
            assert c.exact(4) == b"ok\r\n"
            assert c.line() == b"END"
        finally:
            c.close()


def test_seeded_random_fuzz_never_kills_server():
    rng = random.Random(20261227)
    with Server() as srv:
        for _ in range(40):
            n = rng.randint(1, 120)
            payload = bytes(rng.randrange(256) for _ in range(n))
            try:
                _send_raw(srv.port, payload, timeout=0.05)
            except OSError:
                pass
        c = srv.client()
        try:
            self_assert_ok(c, "set after 0 0 3\r\nend\r\n")
            c.send("get after\r\n")
            c.line()
            assert c.exact(5) == b"end\r\n"
            assert c.line() == b"END"
        finally:
            c.close()


def _spawn(port=0):
    proc = subprocess.Popen([str(binary()), "-p", "0", "-c", "64"],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    line = proc.stdout.readline()
    assert "listening on" in line, line
    real_port = int(line.rsplit(":", 1)[1].split()[0])
    return proc, real_port


def test_sigterm_shutdown_with_idle_client_exits_cleanly():
    proc, port = _spawn()
    idle = socket.create_connection(("127.0.0.1", port), timeout=2)
    idle.sendall(b"get ")  # half a command, then never finishes
    start = time.time()
    proc.send_signal(signal.SIGTERM)
    try:
        rc = proc.wait(timeout=5)
    finally:
        idle.close()
        if proc.poll() is None:
            proc.kill()
    assert rc == 0, rc
    assert time.time() - start < 5


def test_sigint_shutdown_exits_cleanly():
    proc, port = _spawn()
    proc.send_signal(signal.SIGINT)
    try:
        rc = proc.wait(timeout=5)
    finally:
        if proc.poll() is None:
            proc.kill()
    assert rc in (0, -signal.SIGINT, 130), rc
