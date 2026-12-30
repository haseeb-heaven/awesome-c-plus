#!/usr/bin/env python3
"""End-to-end tests for the Modern C+ devbox port of Goose devbox.

Builds apps/devbox/bin/devbox if missing and drives the CLI, asserting
stdout bytes, exit codes and behaviour against the Goose original.
"""
import base64
import os
import re
import subprocess
import time

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "devbox")
BIN = os.path.join(APP, "bin", "devbox")
GOOSE = os.path.expanduser("~/.capy/work/goose-bins/devbox-macos-arm64")

UUID4_RE = re.compile(r"^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$")
UUID7_RE = re.compile(r"^[0-9a-f]{8}-[0-9a-f]{4}-7[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$")


@pytest.fixture(scope="session")
def binary():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)
    return BIN


def run(*args):
    return subprocess.run([BIN, *args], capture_output=True)


def test_help(binary):
    p = run("--help")
    assert p.returncode == 0
    out = p.stdout.decode()
    for needle in ["devbox - Developer Swiss-Army CLI in Goose", "uuid", "pass", "b64", "hash",
                   "stats", "demo", "--test"]:
        assert needle in out
    assert run("-h").stdout == p.stdout
    assert run().stdout == p.stdout


def test_self_test(binary):
    p = run("--test")
    assert p.returncode == 0
    assert p.stdout.decode() == "PASS devbox (UUIDv4, UUIDv7, Base64, Password, Hash, Stats)\n\n"


def test_hash_known_vectors(binary):
    vectors = {
        "": "0x0000000000000000",
        "Heaven Goose": "0x01481c67903d64a2",
        "heaven_goose": "0x18645a66f9913347",
        "Heaven Goose Toolkit": "0xecb11dba754abfde",
        "The quick brown fox jumps over the lazy dog": "0x436203f437186d02",
        "Goose systems language 2026!": "0xbd3cd5e59228a837",
    }
    for text, expected in vectors.items():
        p = run("--no-color", "hash", text)
        assert p.returncode == 0
        assert p.stdout.decode() == expected + "\n\n"


def test_hash_usage_error(binary):
    p = run("--no-color", "hash")
    assert p.returncode == 2
    assert b"usage: devbox hash <text>" in p.stderr


@pytest.mark.parametrize("text", ["", "a", "ab", "abc", "abcd", "Hello, World!",
                                  "Heaven Goose Toolkit", "héllo wörld", "x" * 100])
def test_base64_roundtrip(binary, text):
    enc = run("--no-color", "b64", "encode", text)
    assert enc.returncode == 0
    expected = base64.b64encode(text.encode()).decode() + "\n\n"
    assert enc.stdout.decode() == expected
    dec = run("--no-color", "b64", "decode", expected.strip())
    assert dec.returncode == 0
    assert dec.stdout == text.encode() + b"\n\n"


def test_base64_errors(binary):
    bad = run("--no-color", "b64", "decode", "!!!!")
    assert bad.returncode == 1
    assert b"error: invalid base64 input" in bad.stderr
    no_pad = run("--no-color", "b64", "decode", "abc")
    assert no_pad.returncode == 1
    usage = run("--no-color", "b64", "encode")
    assert usage.returncode == 2
    assert b"usage: devbox b64 <encode|decode> <text>" in usage.stderr
    mode = run("--no-color", "b64", "frobnicate", "abc")
    assert mode.returncode == 2
    assert b"error: expected encode or decode" in mode.stderr


def test_uuid_v4(binary):
    p = run("--no-color", "uuid", "-n", "5")
    assert p.returncode == 0
    lines = [l for l in p.stdout.decode().split("\n") if l]
    assert len(lines) == 5
    assert all(UUID4_RE.match(l) for l in lines)
    assert len(set(lines)) == 5
    default = run("--no-color", "uuid")
    assert UUID4_RE.match(default.stdout.decode().strip())


def test_uuid_v7_is_monotonic(binary):
    p = run("--no-color", "uuid", "--v7", "-n", "8")
    assert p.returncode == 0
    lines = [l for l in p.stdout.decode().split("\n") if l]
    assert len(lines) == 8
    assert all(UUID7_RE.match(l) for l in lines)
    assert lines == sorted(lines)
    first = lines[0].replace("-", "")
    ts_ms = int(first[:12], 16)
    now_ms = int(time.time() * 1000)
    assert abs(now_ms - ts_ms) < 5000


def test_uuid_color_and_count_limits(binary):
    colored = run("uuid", "--v4", "-n", "1").stdout.decode()
    assert colored.startswith("\x1b[1;38;2;120;230;160m")
    assert "\x1b[0m" in colored
    p = run("--no-color", "uuid", "-n", "0")
    assert len([l for l in p.stdout.decode().split("\n") if l]) == 1
    p = run("--no-color", "uuid", "-n", "500")
    assert len([l for l in p.stdout.decode().split("\n") if l]) == 1


def test_pass_generation(binary):
    p = run("--no-color", "pass", "-l", "24", "-n", "3")
    assert p.returncode == 0
    lines = [l for l in p.stdout.decode().split("\n") if l]
    assert len(lines) == 3
    for line in lines:
        pw, bits = line.rsplit("  (", 1)
        assert len(pw) == 24
        assert bits == "149 bits)"
        assert all(33 <= ord(c) <= 126 for c in pw)
    alpha = run("--no-color", "pass", "-l", "32", "--no-symbols")
    pw = alpha.stdout.decode().split("  (")[0]
    assert re.match(r"^[A-Za-z0-9]{32}$", pw)
    assert "(190 bits)" in alpha.stdout.decode()
    default_len = run("--no-color", "pass").stdout.decode().split("  (")[0]
    assert len(default_len) == 20
    # Out-of-range -l is ignored and keeps the 20-char default.
    ignored = run("--no-color", "pass", "-l", "2").stdout.decode().split("  (")[0]
    assert len(ignored) == 20
    colored = run("pass", "-l", "8").stdout.decode()
    assert colored.startswith("\x1b[1;38;2;120;230;160m")


def test_stats(binary, tmp_path):
    f = tmp_path / "sample.txt"
    f.write_bytes(b"alpha beta\ngamma\n")
    p = run("--no-color", "stats", str(f))
    assert p.returncode == 0
    out = p.stdout.decode()
    assert out == (
        f"file: {f}\n\n"
        "bytes: 17  lines: 2  words: 3  max_line: 10  non_ascii: 0\n\n"
    )
    empty = tmp_path / "empty.bin"
    empty.write_bytes(b"")
    p = run("--no-color", "stats", str(empty))
    assert "bytes: 0  lines: 0  words: 0  max_line: 0  non_ascii: 0" in p.stdout.decode()
    utf = tmp_path / "utf.txt"
    utf.write_bytes("héllo\n".encode())
    p = run("--no-color", "stats", str(utf))
    out = p.stdout.decode()
    assert "bytes: 7  lines: 1  words: 1" in out
    assert "max_line: 6  non_ascii: 2" in out
    missing = run("--no-color", "stats", str(tmp_path / "nope"))
    assert missing.returncode == 1
    assert b"error: cannot read" in missing.stderr


def test_demo_and_unknown(binary):
    p = run("--no-color", "demo")
    assert p.returncode == 0
    out = p.stdout.decode()
    for needle in ["=== devbox — Goose Developer Toolkit ===", "$ devbox uuid --v4", "$ devbox uuid --v7",
                   "$ devbox pass -l 24", "$ devbox b64 encode", "$ devbox hash", "$ devbox stats",
                   "3 lines, 7 words, 46 bytes (max width 31)"]:
        assert needle in out
    colored = run("demo").stdout.decode()
    assert "\x1b[1;38;2;120;210;255m" in colored
    unknown = run("--no-color", "frobnicate")
    assert unknown.returncode == 2
    assert b"unknown command: frobnicate" in unknown.stderr


@pytest.mark.skipif(not os.path.isfile(GOOSE), reason="Goose original binary not present")
def test_differential_against_goose(binary):
    cases = [
        ["--help"], ["--test"], ["--no-color", "hash", "Heaven Goose"],
        ["--no-color", "hash", "The quick brown fox jumps over the lazy dog"],
        ["--no-color", "b64", "encode", "Hello, World!!"],
        ["--no-color", "b64", "decode", "SGVsbG8sIFdvcmxkISE="],
        ["--no-color", "b64", "decode", "!!!!"], ["--no-color", "b64"],
        ["--no-color", "nope"],
        ["--no-color", "stats", os.path.join(ROOT, "README.md")],
    ]
    for args in cases:
        a = subprocess.run([BIN, *args], capture_output=True)
        b = subprocess.run([GOOSE, *args], capture_output=True)
        assert (a.returncode, a.stdout, a.stderr) == (b.returncode, b.stdout, b.stderr), args
