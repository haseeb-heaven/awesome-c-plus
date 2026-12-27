"""POSIX edge-case tests for ccoreutils: binary/NUL data, missing trailing
newlines, broken pipes, huge lines and error exit codes."""
import os
import signal
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "apps", "ccoreutils", "bin", "ccoreutils")


def run(util, *args, input=None, timeout=30):
    if isinstance(input, str):
        input = input.encode()
    return subprocess.run([BIN, util, *map(str, args)], input=input, capture_output=True, timeout=timeout)


def test_binary_and_nul_bytes_preserved():
    data = b"a\x00b\x00c\xff\xfe\nsecond\x00line"
    p = run("cat", input=data)
    assert p.returncode == 0
    assert p.stdout == data
    p = run("head", "-n", "1", input=data)
    assert p.stdout == b"a\x00b\x00c\xff\xfe\n"
    p = run("wc", "-c", input=data)
    assert p.stdout.split()[0] == str(len(data)).encode()
    p = run("tr", "a", "A", input=data)
    assert p.returncode == 0
    assert p.stdout == data.replace(b"a", b"A")


def test_missing_trailing_newline_is_handled_posix_like(tmp_path):
    f = tmp_path / "nonl.txt"
    f.write_bytes(b"b\na\nc")
    p = run("wc", "-l", str(f))
    assert p.stdout.split()[0] == b"2", p.stdout
    p = run("tail", "-n", "1", str(f))
    assert p.stdout == b"c"
    p = run("head", "-n", "2", str(f))
    assert p.stdout == b"b\na\n"
    p = run("sort", str(f))
    assert p.stdout == b"a\nb\nc\n"
    p = run("uniq", str(f))
    assert p.stdout == b"b\na\nc\n"
    p = run("cat", "-n", str(f))
    assert p.stdout.endswith(b"     3\tc")
    p = run("cat", "-n", str(f))
    assert b"     1\tb\n" in p.stdout and b"     3\tc" in p.stdout


def test_empty_input_is_success_for_text_tools():
    for args in (["wc", "-l"], ["sort"], ["uniq"], ["cut", "-f", "1"], ["tr", "a", "b"],
                 ["head", "-n", "5"], ["tail", "-n", "5"], ["cat", "-n"], ["base64"]):
        p = run(*args, input=b"")
        assert p.returncode == 0, (args, p.stderr)
        if args[0] == "wc":
            assert p.stdout.split()[0] == b"0", p.stdout
        else:
            assert p.stdout == b"", (args, p.stdout)


def test_large_single_line_integrity(tmp_path):
    line = b"a," * 500000 + b"zz\n"  # ~1 MB, one line
    f = tmp_path / "long.txt"
    f.write_bytes(line)
    p = run("cut", "-d", ",", "-f", "1", str(f))
    assert p.returncode == 0, p.stderr
    assert p.stdout == b"a\n", p.stdout[:40]
    p = run("cut", "-d", ",", "-f", "500001", str(f))
    assert p.stdout == b"zz\n"
    p = run("tr", ",", ";", input=line)
    assert p.stdout == line.replace(b",", b";")
    p = run("head", "-c", "2", str(f))
    assert p.stdout == b"a,"
    p = run("tail", "-c", "3", str(f))
    assert p.stdout == b"zz\n"
    p = run("wc", "-c", str(f))
    assert p.stdout.split()[0] == str(len(line)).encode()


def test_writer_receives_sigpipe_when_reader_closes():
    proc = subprocess.Popen([BIN, "seq", "1", "2000000"], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    first = proc.stdout.readline()
    second = proc.stdout.readline()
    proc.stdout.close()
    rc = proc.wait(timeout=15)
    err = proc.stderr.read()
    proc.stderr.close()
    assert first.strip() == b"1" and second.strip() == b"2"
    assert rc in (-signal.SIGPIPE, 141), (rc, err)


def test_missing_file_errors_are_nonzero_and_named(tmp_path):
    missing = str(tmp_path / "nope.txt")
    for util, args in (("cat", [missing]), ("head", [missing]), ("tail", [missing]),
                       ("wc", [missing]), ("sort", [missing]), ("uniq", [missing]),
                       ("cut", ["-f", "1", missing])):
        p = run(util, *args)
        assert p.returncode in (1, 2), (util, p.returncode, p.stderr)
        assert b"nope.txt" in p.stderr, (util, p.stderr)


def test_sort_handles_many_keys_and_duplicates(tmp_path):
    f = tmp_path / "keys.txt"
    f.write_text("".join("k %d\n" % i for i in reversed(range(2000))))
    p = run("sort", "-k", "2,2", "-n", str(f))
    assert p.returncode == 0, p.stderr
    lines = p.stdout.decode().splitlines()
    assert len(lines) == 2000
    assert lines[0] == "k 0" and lines[-1] == "k 1999"
    dup = tmp_path / "dup.txt"
    dup.write_text("x\n" * 1000)
    p2 = run("uniq", "-c", str(dup))
    assert p2.returncode == 0
    assert p2.stdout.decode().split() == ["1000", "x"]


def test_printf_and_seq_edge_values():
    p = run("printf", "%s:%d:%05.2f\\n", "x", "42", "3.14159")
    assert p.stdout == b"x:42:03.14\n"
    p = run("printf", "%s\\n")
    assert p.returncode == 0
    assert p.stdout == b"\n"
    p = run("seq", "3", "1")
    assert p.returncode == 0 and p.stdout == b""
    p = run("seq", "0", "0.5", "1")
    assert p.stdout.split() == [b"0.0", b"0.5", b"1.0"]


def test_nul_separated_find_and_xargs_roundtrip(tmp_path):
    names = ["a b.txt", "c\nd.txt", "plain.txt"]
    for n in names:
        (tmp_path / n).write_text("x")
    p = run("find", str(tmp_path), "-type", "f", "-print0")
    assert p.returncode == 0, p.stderr
    items = [x for x in p.stdout.split(b"\0") if x]
    assert len(items) == 3
    # xargs -0 passes each name as a single argument (wc -l -> one line per file)
    p2 = run("xargs", "-0", "wc", "-c", input=p.stdout)
    assert p2.returncode == 0, p2.stderr
    # GNU wc quotes filenames containing a newline (c'$'\n''d.txt); BSD wc
    # prints them raw, so accept either spelling for the newline case.
    plain_stdout = p2.stdout.replace(b"'\\n'", b"\n")
    assert b"a b.txt" in p2.stdout and b"plain.txt" in p2.stdout
    assert b"c\nd.txt" in plain_stdout or b"c'$'\\n''d.txt" in p2.stdout
    assert b"total" in p2.stdout
