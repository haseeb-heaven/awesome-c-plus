"""Protocol robustness tests for cpg: malformed/truncated packets and fuzz.

These exercise the wire server with hostile bytes (truncated startup, bad
length prefixes, random junk) and assert the server survives and keeps
serving real clients.
"""
import random
import socket
import struct

import pytest

import harness as H


@pytest.fixture(scope="module")
def server():
    srv = H.CpgServer().start()
    yield srv
    srv.cleanup()


def raw_connect(port):
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    s.settimeout(2)
    return s


def assert_healthy(srv, expected="42"):
    c = srv.connect()
    try:
        assert c.scalar("SELECT " + expected) == expected
    finally:
        c.close()


def test_truncated_startup_packets_are_dropped(server):
    for payload in [b"", b"\x00", b"\x00\x00\x00\x08", b"\x00\x00\x00\x20\x00\x03\x00\x00user",
                    b"\x00\x00\x00\x0c\x00\x03\x00\x00user\x00", b"\x00\x00\x00\x08\x04\xd2\x16\x2f"]:
        s = raw_connect(server.port)
        if payload:
            s.sendall(payload)
        s.close()
    assert_healthy(server)


def test_bad_protocol_version_and_garbage_startup_are_rejected(server):
    # unsupported protocol version
    s = raw_connect(server.port)
    s.sendall(struct.pack("!II", 8, 1) + b"\x00\x00")
    s.close()
    # startup packet length smaller than the minimum
    s = raw_connect(server.port)
    s.sendall(struct.pack("!II", 4, 196608))
    s.close()
    # random bytes that look like a too-short length
    s = raw_connect(server.port)
    s.sendall(struct.pack("!I", 2) + b"zz")
    s.close()
    assert_healthy(server)


def test_oversized_message_length_closes_only_that_connection(server):
    c = server.connect()
    c.sock.sendall(b"Q" + struct.pack("!I", 0x7FFFFFFF) + b"SELECT 1")
    # the server should close the socket rather than trying to allocate 2 GiB
    c.sock.settimeout(2)
    try:
        data = c.sock.recv(64)
    except (socket.timeout, ConnectionError):
        data = b""
    assert data == b"", data
    c.sock.close()
    # zero-length frame (length=3 has no room for a body) also closes cleanly
    c2 = server.connect()
    c2.sock.sendall(b"Q" + struct.pack("!I", 3))
    try:
        c2.sock.recv(64)
    except (socket.timeout, ConnectionError):
        pass
    c2.sock.close()
    assert_healthy(server, "7")


def test_seeded_random_fuzz_never_kills_server(server):
    rng = random.Random(20261227)
    for _ in range(20):
        s = raw_connect(server.port)
        s.sendall(bytes(rng.randrange(256) for _ in range(rng.randint(1, 48))))
        try:
            s.recv(64)
        except (socket.timeout, ConnectionError):
            pass
        s.close()
    assert_healthy(server, "99")


def test_valid_session_breaks_mid_query_and_server_recovers(server):
    c = server.connect()
    c.simple("CREATE TABLE IF NOT EXISTS fuzz_t (a int)")
    c.simple("INSERT INTO fuzz_t VALUES (1)")
    # start an extended query and disconnect before Sync
    c.parse("s1", "SELECT a FROM fuzz_t")
    c.sock.close()
    c2 = server.connect()
    try:
        assert c2.scalar("SELECT count(*) FROM fuzz_t") == "1"
        # table is still writable
        c2.simple("INSERT INTO fuzz_t VALUES (2)")
        assert c2.scalar("SELECT count(*) FROM fuzz_t") == "2"
    finally:
        c2.close()
