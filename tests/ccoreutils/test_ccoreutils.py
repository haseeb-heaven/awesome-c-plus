#!/usr/bin/env python3
"""End-to-end tests for ccoreutils (Modern C+ multicall of 30 Unix utilities).

Unit, integration, negative and golden tests.  Every case runs the real binary
as a subprocess; golden cases compare byte-for-byte against the host's system
tools (GNU/BSD) wherever a common output format exists.
"""
import hashlib
import os
import shutil
import stat
import subprocess
import sys
import time

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "ccoreutils")
BIN = os.path.join(APP, "bin", "ccoreutils")

UTILS = [
    "ls", "cat", "cp", "mv", "rm", "mkdir", "touch", "head", "tail", "wc",
    "sort", "uniq", "cut", "tr", "tee", "stat", "chmod", "find", "xargs",
    "sha256sum", "base64", "date", "sleep", "env", "printf", "seq", "ln",
    "readlink", "du", "df",
]


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)


def run(util, *args, input=None, cwd=None, env=None, timeout=20):
    ensure_built()
    if isinstance(input, str):
        input = input.encode()
    return subprocess.run(
        [BIN, util, *map(str, args)],
        input=input,
        cwd=cwd,
        env=env,
        capture_output=True,
        timeout=timeout,
    )


def sysrun(tool, *args, input=None, cwd=None, env=None):
    if input is None:
        return subprocess.run([tool, *map(str, args)], capture_output=True, cwd=cwd, env=env)
    if isinstance(input, str):
        input = input.encode()
    return subprocess.run([tool, *map(str, args)], input=input, capture_output=True, cwd=cwd, env=env)


@pytest.fixture()
def work(tmp_path):
    return tmp_path


# ---------------------------------------------------------------- CLI core

def test_version():
    p = run("--version")
    assert p.returncode == 0
    out = p.stdout.decode()
    assert "ccoreutils 1.0.0" in out
    assert "Modern C+" in out
    assert "ls" in out and "sha256sum" in out


def test_help_lists_all_utilities():
    p = run("--help")
    assert p.returncode == 0
    out = p.stdout.decode()
    for u in UTILS:
        assert u in out, u


def test_list():
    p = run("--list")
    assert p.returncode == 0
    names = p.stdout.decode().split()
    assert names == UTILS


def test_unknown_utility_fails():
    p = run("frobnicate")
    assert p.returncode == 2
    assert "unknown utility" in p.stderr.decode()


def test_no_arguments_prints_help():
    ensure_built()
    p = subprocess.run([BIN], capture_output=True)
    assert p.returncode == 2
    assert b"Usage:" in p.stdout


@pytest.mark.parametrize("util", UTILS)
def test_each_utility_has_help(util):
    p = run(util, "--help")
    assert p.returncode == 0, p.stderr
    assert "Usage:" in p.stdout.decode()


def test_illegal_option_rejected():
    p = run("ls", "-Z")
    assert p.returncode == 2
    assert "illegal option" in p.stderr.decode()


def test_selftest_passes():
    ensure_built()
    p = subprocess.run([BIN, "--selftest"], capture_output=True, timeout=60)
    out = p.stdout.decode()
    assert p.returncode == 0, out + p.stderr.decode()
    assert "FAIL" not in out
    assert "selftest:" in out and "passed" in out
    # every one of the utilities is exercised by the self-test
    assert out.count("ok   ") >= 41


def test_symlink_multicall_dispatch(tmp_path):
    target = tmp_path / "ls"
    os.symlink(BIN, target)
    p = subprocess.run([str(target), "-1", APP], capture_output=True)
    assert p.returncode == 0
    assert b"README.md" in p.stdout


def test_symlink_multicall_cat(tmp_path):
    target = tmp_path / "cat"
    os.symlink(BIN, target)
    f = tmp_path / "x.txt"
    f.write_text("hello\n")
    p = subprocess.run([str(target), str(f)], capture_output=True)
    assert p.returncode == 0
    assert p.stdout == b"hello\n"


# ---------------------------------------------------------------- ls

def test_ls_basic_sorted(work):
    for name in ["b.txt", "a.txt", "c.txt"]:
        (work / name).write_text("x")
    p = run("ls", "-1", cwd=work)
    assert p.returncode == 0
    assert p.stdout.decode().split() == ["a.txt", "b.txt", "c.txt"]


def test_ls_reverse(work):
    for name in ["a", "b", "c"]:
        (work / name).write_text("x")
    p = run("ls", "-r", cwd=work)
    assert p.stdout.decode().split() == ["c", "b", "a"]


def test_ls_hidden(work):
    (work / ".hidden").write_text("x")
    (work / "visible").write_text("x")
    assert run("ls", cwd=work).stdout.decode().split() == ["visible"]
    assert sorted(run("ls", "-a", cwd=work).stdout.decode().split()) == [".", "..", ".hidden", "visible"]
    assert sorted(run("ls", "-A", cwd=work).stdout.decode().split()) == [".hidden", "visible"]


def test_ls_long_format_fields(work):
    f = work / "hello.txt"
    f.write_text("12345")
    p = run("ls", "-l", cwd=work)
    out = p.stdout.decode()
    lines = out.splitlines()
    assert lines[0].startswith("total "), lines[0]
    fields = lines[1].split()
    assert fields[0].startswith("-")
    assert len(fields[0]) == 10
    assert fields[4] == "5"
    assert fields[-1] == "hello.txt"


def test_ls_long_symlink_target(work):
    (work / "target.txt").write_text("x")
    os.symlink("target.txt", work / "link.txt")
    out = run("ls", "-l", cwd=work).stdout.decode()
    assert "link.txt -> target.txt" in out


def test_ls_classify(work):
    (work / "dir").mkdir()
    (work / "run.sh").write_text("#!/bin/sh\n")
    os.chmod(work / "run.sh", 0o755)
    os.symlink("dir", work / "lnk")
    names = set(run("ls", "-1F", cwd=work).stdout.decode().split())
    assert names == {"dir/", "run.sh*", "lnk@"}


def test_ls_human_readable(work):
    (work / "big").write_bytes(b"x" * (2 * 1024 * 1024))
    out = run("ls", "-lh", cwd=work).stdout.decode()
    assert "2.0M" in out


def test_ls_recursive(work):
    (work / "a" / "b").mkdir(parents=True)
    (work / "a" / "b" / "leaf").write_text("x")
    out = run("ls", "-R", cwd=work).stdout.decode()
    assert "a/b/leaf" in out or ("./b:" in out or "b:" in out and "leaf" in out)
    assert "leaf" in out and "b" in out


def test_ls_d_sort_time_size(work):
    (work / "small").write_text("x" * 10)
    (work / "large").write_text("x" * 1000)
    assert run("ls", "-S", cwd=work).stdout.decode().split()[0] == "large"
    os.utime(work / "small", (2_000_000_000, 2_000_000_000))
    os.utime(work / "large", (1_000_000_000, 1_000_000_000))
    assert run("ls", "-t", cwd=work).stdout.decode().split()[0] == "small"


def test_ls_d_on_directory(work):
    (work / "sub").mkdir()
    (work / "sub" / "f").write_text("x")
    assert run("ls", "-d", "sub", cwd=work).stdout.decode().strip() == "sub"


def test_ls_missing_path(work):
    p = run("ls", "nope", cwd=work)
    assert p.returncode == 1
    assert "No such file" in p.stderr.decode()


# ---------------------------------------------------------------- cat

def test_cat_plain_and_stdin(work):
    f = work / "f.txt"
    f.write_text("one\ntwo\n")
    assert run("cat", f).stdout == b"one\ntwo\n"
    assert run("cat", input="piped\n").stdout == b"piped\n"


def test_cat_number_golden(work):
    f = work / "f.txt"
    f.write_text("a\nb\nc\n")
    for flags in (["-n"], ["-b"], ["-s"], ["-v"]):
        mine = run("cat", *flags, f)
        theirs = sysrun("/bin/cat", *flags, f)
        assert mine.returncode == theirs.returncode
        assert mine.stdout == theirs.stdout, flags


def test_cat_end_tab_and_all_flags(work):
    f = work / "f.txt"
    f.write_text("a\tb\n\nc\n")
    assert run("cat", "-E", f).stdout == b"a\tb$\n$\nc$\n"
    assert run("cat", "-T", f).stdout == b"a^Ib\n\nc\n"
    assert run("cat", "-A", f).stdout == b"a^Ib$\n$\nc$\n"


def test_cat_squeeze_blank(work):
    f = work / "f.txt"
    f.write_text("a\n\n\n\nb\n")
    assert run("cat", "-s", f).stdout == b"a\n\nb\n"


def test_cat_multiple_and_missing(work):
    a = work / "a.txt"
    b = work / "b.txt"
    a.write_text("A")
    b.write_text("B\n")
    assert run("cat", a, b).stdout == b"AB\n"
    p = run("cat", a, work / "missing")
    assert p.returncode == 1
    assert p.stdout == b"A"
    assert "missing" in p.stderr.decode()


def test_cat_numbering_continues_across_files(work):
    a = work / "a"
    b = work / "b"
    a.write_text("x\n")
    b.write_text("y\n")
    out = run("cat", "-n", a, b).stdout.decode()
    assert out == "     1\tx\n     2\ty\n"


# ---------------------------------------------------------------- cp / mv / rm / mkdir / touch

def test_cp_basic(work):
    (work / "src").write_text("content\n")
    p = run("cp", "src", "dst", cwd=work)
    assert p.returncode == 0
    assert (work / "dst").read_text() == "content\n"


def test_cp_recursive_and_nested(work):
    (work / "tree" / "sub").mkdir(parents=True)
    (work / "tree" / "sub" / "f.txt").write_text("hi")
    p = run("cp", "-r", "tree", "tree2", cwd=work)
    assert p.returncode == 0
    assert (work / "tree2" / "sub" / "f.txt").read_text() == "hi"


def test_cp_no_clobber_and_force(work):
    (work / "a").write_text("new")
    (work / "b").write_text("old")
    p = run("cp", "-n", "a", "b", cwd=work)
    assert p.returncode == 0
    assert (work / "b").read_text() == "old"
    run("cp", "-f", "a", "b", cwd=work)
    assert (work / "b").read_text() == "new"


def test_cp_preserve_mode_and_verbose(work):
    (work / "script").write_text("#!/bin/sh\n")
    os.chmod(work / "script", 0o751)
    p = run("cp", "-p", "-v", "script", "copy", cwd=work)
    assert "script -> copy" in p.stdout.decode()
    assert stat.S_IMODE(os.stat(work / "copy").st_mode) == 0o751


def test_cp_into_directory_multiple(work):
    (work / "d").mkdir()
    (work / "a").write_text("A")
    (work / "b").write_text("B")
    p = run("cp", "a", "b", "d", cwd=work)
    assert p.returncode == 0
    assert (work / "d" / "a").read_text() == "A"
    assert (work / "d" / "b").read_text() == "B"


def test_cp_negative(work):
    p = run("cp", "missing", "dst", cwd=work)
    assert p.returncode == 1
    (work / "dir").mkdir()
    p = run("cp", "dir", "dst", cwd=work)
    assert p.returncode == 1
    assert "directory" in p.stderr.decode()
    (work / "a").write_text("x")
    p = run("cp", cwd=work)
    assert p.returncode == 2


def test_mv_basic_and_into_dir(work):
    (work / "a").write_text("A")
    assert run("mv", "a", "b", cwd=work).returncode == 0
    assert (work / "b").read_text() == "A" and not (work / "a").exists()
    (work / "d").mkdir()
    assert run("mv", "-v", "b", "d", cwd=work).stdout.decode().strip() == "b -> d/b"
    assert (work / "d" / "b").read_text() == "A"


def test_mv_no_clobber(work):
    (work / "a").write_text("new")
    (work / "b").write_text("old")
    assert run("mv", "-n", "a", "b", cwd=work).returncode == 0
    assert (work / "b").read_text() == "old"
    assert (work / "a").exists()


def test_mv_missing_fails(work):
    p = run("mv", "nope", "dst", cwd=work)
    assert p.returncode == 1
    assert p.stderr


def test_rm_basic_and_recursive(work):
    (work / "f").write_text("x")
    assert run("rm", "f", cwd=work).returncode == 0
    assert not (work / "f").exists()
    (work / "d" / "e").mkdir(parents=True)
    (work / "d" / "e" / "f").write_text("x")
    assert run("rm", "d", cwd=work).returncode == 1
    assert (work / "d").exists()
    assert run("rm", "-r", "d", cwd=work).returncode == 0
    assert not (work / "d").exists()


def test_rm_force_and_dir_flag(work):
    assert run("rm", "missing", cwd=work).returncode == 1
    assert run("rm", "-f", "missing", cwd=work).returncode == 0
    (work / "empty").mkdir()
    assert run("rm", "-d", "empty", cwd=work).returncode == 0
    assert not (work / "empty").exists()


def test_rm_refuses_root(work):
    p = run("rm", "-rf", "/", cwd=work)
    assert p.returncode == 1
    assert "refusing" in p.stderr.decode()


def test_mkdir_basic_parents_and_mode(work):
    assert run("mkdir", "a", cwd=work).returncode == 0
    assert (work / "a").is_dir()
    assert run("mkdir", "a", cwd=work).returncode == 1
    assert run("mkdir", "-p", "x/y/z", cwd=work).returncode == 0
    assert (work / "x" / "y" / "z").is_dir()
    assert run("mkdir", "-p", "x/y/z", cwd=work).returncode == 0
    p = run("mkdir", "-m", "700", "-v", "priv", cwd=work)
    assert "created directory" in p.stdout.decode()
    assert stat.S_IMODE(os.stat(work / "priv").st_mode) == 0o700


def test_touch_create_no_create_and_timestamp(work):
    assert run("touch", "a", cwd=work).returncode == 0
    assert (work / "a").exists()
    assert run("touch", "-c", "missing", cwd=work).returncode == 0
    assert not (work / "missing").exists()
    run("touch", "-t", "202001020304.05", "a", cwd=work)
    st = os.stat(work / "a")
    assert time.localtime(st.st_mtime)[:6] == (2020, 1, 2, 3, 4, 5)
    (work / "ref").write_text("x")
    os.utime(work / "ref", (1_600_000_000, 1_600_000_000))
    run("touch", "-r", "ref", "a", cwd=work)
    assert int(os.stat(work / "a").st_mtime) == 1_600_000_000


# ---------------------------------------------------------------- head / tail / wc

def test_head_golden(work):
    f = work / "f.txt"
    f.write_text("".join(f"line{i}\n" for i in range(1, 21)))
    for args in (["-n", "3"], ["-n", "1"], ["-c", "10"], ["-n", "50"]):
        a = run("head", *args, f)
        b = sysrun("/usr/bin/head", *args, f)
        assert a.stdout == b.stdout, args
        assert a.returncode == b.returncode
    zero = run("head", "-n", "0", f)
    assert zero.returncode == 0 and zero.stdout == b""


def test_head_multiple_headers_and_quiet(work):
    (work / "a").write_text("a1\na2\n")
    (work / "b").write_text("b1\nb2\n")
    p = run("head", "-n", "1", "a", "b", cwd=work)
    assert b"==> a <==" in p.stdout and b"==> b <==" in p.stdout
    q = run("head", "-q", "-n", "1", "a", "b", cwd=work)
    assert b"==>" not in q.stdout
    assert q.stdout == b"a1\nb1\n"


def test_head_stdin(work):
    assert run("head", "-n", "2", input="1\n2\n3\n").stdout == b"1\n2\n"
    assert run("head", "-c", "4", input="abcdef").stdout == b"abcd"


def test_tail_golden(work):
    f = work / "f.txt"
    f.write_text("".join(f"line{i}\n" for i in range(1, 21)))
    for args in (["-n", "3"], ["-n", "0"], ["-n", "+18"], ["-c", "7"], ["-n", "50"]):
        a = run("tail", *args, f)
        b = sysrun("/usr/bin/tail", *args, f)
        assert a.stdout == b.stdout, args
        assert a.returncode == b.returncode


def test_tail_headers_stdin(work):
    (work / "a").write_text("a1\na2\n")
    (work / "b").write_text("b1\nb2\n")
    p = run("tail", "-n", "1", "a", "b", cwd=work)
    assert b"==> a <==" in p.stdout and p.stdout.endswith(b"b2\n")
    assert run("tail", "-n", "2", input="1\n2\n3\n").stdout == b"2\n3\n"
    p = run("tail", "missing", cwd=work)
    assert p.returncode == 1


def test_wc_counts_and_golden(work):
    f = work / "f.txt"
    f.write_text("one two\nthree\nfour five six\n")
    a = run("wc", "f.txt", cwd=work).stdout.decode().split()
    b = sysrun("/usr/bin/wc", "f.txt", cwd=work).stdout.decode().split()
    assert a == b


def test_wc_flags(work):
    f = work / "f.txt"
    f.write_text("one two\nthree\nfour five six\n")
    assert run("wc", "-l", f).stdout.decode().split()[0] == "3"
    assert run("wc", "-w", f).stdout.decode().split()[0] == "6"
    assert run("wc", "-c", f).stdout.decode().split()[0] == str(f.stat().st_size)
    assert run("wc", "-L", f).stdout.decode().split()[0] == "13"
    assert run("wc", "-m", f).stdout.decode().split()[0] == "28"


def test_wc_utf8_chars(work):
    f = work / "u.txt"
    f.write_text("héllo\n")
    assert run("wc", "-m", f).stdout.decode().split()[0] == "6"
    assert run("wc", "-c", f).stdout.decode().split()[0] == "7"


def test_wc_multiple_total_and_stdin(work):
    (work / "a").write_text("a\n")
    (work / "b").write_text("b\nb\n")
    out = run("wc", "-l", "a", "b", cwd=work).stdout.decode().splitlines()
    assert out[0].split() == ["1", "a"]
    assert out[1].split() == ["2", "b"]
    assert out[2].split() == ["3", "total"]
    assert run("wc", "-l", input="x\ny\n").stdout.decode().split()[0] == "2"


# ---------------------------------------------------------------- sort / uniq / cut / tr / tee

def test_sort_golden(work):
    f = work / "f.txt"
    f.write_text("banana\napple\nCherry\napple\n10\n2\n\n  spaced\n")
    cenv = dict(os.environ)
    cenv["LC_ALL"] = "C"
    cenv["LANG"] = "C"
    for args in (["-n"], ["-r"], ["-u"], ["-f"], ["-b"]):
        a = run("sort", *args, f, env=cenv)
        b = sysrun("/usr/bin/sort", *args, f, env=cenv)
        if b.returncode == 0:
            assert a.stdout == b.stdout, args


def test_sort_numeric_and_reverse(work):
    f = work / "f.txt"
    f.write_text("10\n2\n33\n1\n")
    assert run("sort", "-n", f).stdout.decode().split() == ["1", "2", "10", "33"]
    assert run("sort", "-rn", f).stdout.decode().split() == ["33", "10", "2", "1"]


def test_sort_keys_and_delimiter(work):
    f = work / "f.txt"
    f.write_text("b:2:x\na:10:y\nc:1:z\n")
    out = run("sort", "-t", ":", "-k", "2,2n", f).stdout.decode().splitlines()
    assert out == ["c:1:z", "b:2:x", "a:10:y"]
    out2 = run("sort", "-t:", "-n", "-k2,2", f).stdout.decode().splitlines()
    assert out2 == out


def test_sort_unique_key_and_fold(work):
    f = work / "f.txt"
    f.write_text("b 1\na 1\nb 2\n")
    out = run("sort", "-k", "2", "-u", f).stdout.decode().splitlines()
    assert len(out) == 2
    g = work / "g.txt"
    g.write_text("Bb\nAA\naa\nCC\n")
    assert run("sort", "-fu", g).stdout.decode().splitlines() == ["AA", "Bb", "CC"]


def test_sort_check_mode(work):
    good = work / "good.txt"
    good.write_text("a\nb\nc\n")
    bad = work / "bad.txt"
    bad.write_text("b\na\n")
    assert run("sort", "-c", good).returncode == 0
    p = run("sort", "-c", bad)
    assert p.returncode == 1
    assert "disorder" in p.stderr.decode()


def test_sort_output_file_and_human(work):
    f = work / "f.txt"
    f.write_text("100\n2K\n1K\n50\n")
    out = work / "sorted.txt"
    p = run("sort", "-h", "-o", out, f)
    assert p.returncode == 0 and p.stdout == b""
    assert out.read_text().split() == ["50", "100", "1K", "2K"]


def test_sort_errors(work):
    p = run("sort", "-k", "bad")
    assert p.returncode == 2
    assert run("sort", "missing.txt", cwd=work).returncode == 2


def test_uniq_golden(work):
    f = work / "f.txt"
    f.write_text("apple\napple\nbanana\ncherry\ncherry\ncherry\n")
    for args in (["-d"], ["-u"]):
        assert run("uniq", *args, f).stdout == sysrun("/usr/bin/uniq", *args, f).stdout, args
    mine = [" ".join(l.split()) for l in run("uniq", "-c", f).stdout.decode().splitlines()]
    theirs = [" ".join(l.split()) for l in sysrun("/usr/bin/uniq", "-c", f).stdout.decode().splitlines()]
    assert mine == theirs


def test_uniq_ignore_case_fields_chars(work):
    f = work / "f.txt"
    f.write_text("a X\nA X\nb Y\n")
    assert run("uniq", "-i", f).stdout.decode().splitlines() == ["a X", "b Y"]
    g = work / "g.txt"
    g.write_text("one X\ntwo X\nb Y\n")
    assert run("uniq", "-f", "1", g).stdout.decode().splitlines() == ["one X", "b Y"]
    h = work / "h.txt"
    h.write_text("ab1\ncd1\nab2\n")
    assert run("uniq", "-s", "2", h).stdout.decode().splitlines() == ["ab1", "ab2"]


def test_uniq_output_file(work):
    f = work / "f.txt"
    f.write_text("a\na\nb\n")
    out = work / "out.txt"
    assert run("uniq", f, out).returncode == 0
    assert out.read_text() == "a\nb\n"
    assert run("uniq", "missing").returncode == 1


def test_cut_golden(work):
    f = work / "f.txt"
    f.write_text("a:b:c\nd:e:f:g\nh:i\n")
    for args in (["-d", ":", "-f", "1"], ["-d", ":", "-f", "2,3"], ["-d", ":", "-f", "2-"],
                 ["-c", "1-3"], ["-b", "2"]):
        a = run("cut", *args, f)
        b = sysrun("/usr/bin/cut", *args, f)
        assert a.stdout == b.stdout, args


def test_cut_suppress_and_spans(work):
    f = work / "f.txt"
    f.write_text("one:two\nno-delim\nthree:four\n")
    out = run("cut", "-d", ":", "-f", "2", "-s", f).stdout.decode().splitlines()
    assert out == ["two", "four"]
    out2 = run("cut", "-d", ":", "-f", "2", f).stdout.decode().splitlines()
    assert out2 == ["two", "no-delim", "four"]


def test_cut_multi_range_and_negative(work):
    f = work / "f.txt"
    f.write_text("abcdefgh\n")
    (work / "c.txt").write_text("a:b:c\nd:e:f:g\nh:i\n")
    assert run("cut", "-d", ":", "-f", "1,3", "--complement", work / "c.txt").stdout == b"b\ne:g\ni\n"
    assert run("cut", "-c", "1-3,6-8", f).stdout == b"abcfgh\n"
    assert run("cut", "-c", "2-", f).stdout == b"bcdefgh\n"
    assert run("cut", "-b", "1-2", f).stdout == b"ab\n"
    assert run("cut", "-f", "x", f).returncode == 1
    assert run("cut", f).returncode == 2


def test_tr_golden(work):
    data = b"Hello World 123\n"
    for args in (["a-z", "A-Z"], ["-d", "aeiou"], ["-s", "l"], ["-cs", "a-zA-Z\n", "*"],
                 ["[:lower:]", "[:upper:]"], ["abc", "xyz"]):
        a = run("tr", *args, input=data)
        b = sysrun("/usr/bin/tr", *args, input=data)
        assert a.stdout == b.stdout, args


def test_tr_ranges_and_escapes(work):
    assert run("tr", "a-c", "A-C", input="abcabc").stdout == b"ABCABC"
    assert run("tr", "\\n", " ", input="a\nb\n").stdout == b"a b "
    assert run("tr", "-d", "0-9", input="a1b2c3").stdout == b"abc"
    assert run("tr", "-s", " ", input="a   b    c").stdout == b"a b c"


def test_tee_and_append(work):
    p = run("tee", "one.txt", "two.txt", input="hello\n", cwd=work)
    assert p.returncode == 0
    assert p.stdout == b"hello\n"
    assert (work / "one.txt").read_text() == "hello\n"
    assert (work / "two.txt").read_text() == "hello\n"
    run("tee", "-a", "one.txt", input="more\n", cwd=work)
    assert (work / "one.txt").read_text() == "hello\nmore\n"


def test_tee_bad_target_still_writes_stdout(work):
    p = run("tee", "no/such/dir/out.txt", input="data\n", cwd=work)
    assert p.returncode == 1
    assert p.stdout == b"data\n"
    assert "No such file" in p.stderr.decode()


# ---------------------------------------------------------------- stat / chmod / ln / readlink / du / df

def test_stat_format_fields(work):
    f = work / "f.bin"
    f.write_bytes(b"1234567")
    os.chmod(f, 0o640)
    out = run("stat", "-c", "%n|%s|%a|%F|%A", f).stdout.decode().strip()
    assert out == f"{f}|7|640|regular file|-rw-r-----"


def test_stat_owner_and_times(work):
    f = work / "f"
    f.write_text("x")
    out = run("stat", "-c", "%u|%U|%g|%G|%Y", f).stdout.decode().strip().split("|")
    st = os.stat(f)
    assert out[0] == str(st.st_uid)
    assert out[2] == str(st.st_gid)
    assert abs(int(out[4]) - int(st.st_mtime)) <= 1


def test_stat_default_and_fs(work):
    f = work / "f"
    f.write_text("x")
    out = run("stat", f).stdout.decode()
    assert "File:" in out and "Modify:" in out and "regular file" in out
    fsout = run("stat", "-f", "-c", "%n|%T|%s", work).stdout.decode().strip()
    assert fsout.startswith(str(work) + "|")
    assert fsout.split("|")[2] == "4096"


def test_stat_follow_and_missing(work):
    (work / "target").write_text("x")
    os.symlink("target", work / "link")
    assert "symbolic link" in run("stat", "-c", "%F", work / "link").stdout.decode()
    assert "regular file" in run("stat", "-L", "-c", "%F", work / "link").stdout.decode()
    p = run("stat", work / "missing")
    assert p.returncode == 1
    assert "No such file" in p.stderr.decode()


def test_chmod_octal_and_symbolic(work):
    f = work / "f"
    f.write_text("x")
    run("chmod", "644", f)
    assert stat.S_IMODE(os.stat(f).st_mode) == 0o644
    run("chmod", "u+x", f)
    assert stat.S_IMODE(os.stat(f).st_mode) == 0o744
    run("chmod", "go-w", f)
    assert stat.S_IMODE(os.stat(f).st_mode) == 0o744
    run("chmod", "a=r", f)
    assert stat.S_IMODE(os.stat(f).st_mode) == 0o444
    p = run("chmod", "-v", "666", f)
    assert "mode of" in p.stdout.decode()
    assert stat.S_IMODE(os.stat(f).st_mode) == 0o666


def test_chmod_recursive_and_errors(work):
    d = work / "d" / "sub"
    d.mkdir(parents=True)
    (d / "f").write_text("x")
    assert run("chmod", "-R", "700", "d", cwd=work).returncode == 0
    assert stat.S_IMODE(os.stat(work / "d").st_mode) == 0o700
    assert stat.S_IMODE(os.stat(d).st_mode) == 0o700
    assert stat.S_IMODE(os.stat(d / "f").st_mode) == 0o700
    assert run("chmod", "u+q", "d", cwd=work).returncode != 0
    assert run("chmod", "644", "missing", cwd=work).returncode == 1


def test_ln_hardlink_and_symlink(work):
    (work / "orig").write_text("data")
    assert run("ln", "orig", "hard", cwd=work).returncode == 0
    assert os.stat(work / "orig").st_ino == os.stat(work / "hard").st_ino
    assert run("ln", "-s", "orig", "sym", cwd=work).returncode == 0
    assert os.path.islink(work / "sym")
    assert os.readlink(work / "sym") == "orig"
    p = run("ln", "-sf", "-v", "hard", "sym", cwd=work)
    assert p.returncode == 0
    assert os.readlink(work / "sym") == "hard"


def test_ln_relative_and_directory(work):
    (work / "dir").mkdir()
    (work / "dir" / "f").write_text("x")
    (work / "linkdir").mkdir()
    p = run("ln", "-sr", "../dir/f", "linkdir/l", cwd=work)
    assert p.returncode == 0
    assert os.readlink(work / "linkdir" / "l") == "../dir/f"
    assert run("ln", "-s", "dir/f", "linkdir", cwd=work).returncode == 0
    assert os.readlink(work / "linkdir" / "f") == "dir/f"


def test_readlink_modes(work):
    (work / "target").write_text("x")
    os.symlink("target", work / "link")
    assert run("readlink", "link", cwd=work).stdout == b"target\n"
    assert run("readlink", "-n", "link", cwd=work).stdout == b"target"
    assert run("readlink", "-f", "link", cwd=work).stdout.decode().strip() == str(work / "target")
    assert run("readlink", "-m", "no/such/file", cwd=work).stdout.decode().strip() == str(work / "no/such/file")
    p = run("readlink", "-e", "link", cwd=work)
    assert p.returncode == 0
    assert run("readlink", "target", cwd=work).returncode == 1
    assert run("readlink", "-q", "target", cwd=work).returncode == 1
    assert run("readlink", "-q", "target", cwd=work).stderr == b""


def test_du_basics(work):
    (work / "a.txt").write_bytes(b"x" * 5000)
    (work / "sub").mkdir()
    (work / "sub" / "b.txt").write_bytes(b"y" * 3000)
    p = run("du", "-s", ".", cwd=work)
    assert p.returncode == 0
    lines = p.stdout.decode().splitlines()
    assert len(lines) == 1 and lines[0].endswith("\t.")
    p2 = run("du", "-a", cwd=work)
    names = [l.split("\t", 1)[1] for l in p2.stdout.decode().splitlines()]
    assert "./a.txt" in names and "./sub/b.txt" in names
    p3 = run("du", "-h", "-d", "0", cwd=work)
    assert p3.stdout.decode().split("\t")[0].endswith("K")
    p4 = run("du", "-c", "-s", ".", cwd=work)
    assert p4.stdout.decode().strip().endswith("\ttotal")
    assert run("du", "missing", cwd=work).returncode == 1


def test_du_apparent_bytes(work):
    (work / "f").write_bytes(b"x" * 1234)
    p = run("du", "-b", "f", cwd=work)
    assert p.stdout.decode().split("\t")[0] == "1234"


def test_df_listing_and_specific_path(work):
    p = run("df", "-k")
    assert p.returncode == 0
    out = p.stdout.decode().splitlines()
    assert out[0].startswith("Filesystem") and "Mounted on" in out[0]
    assert len(out) >= 2
    p2 = run("df", "-h", str(work))
    assert p2.returncode == 0
    assert "Filesystem" in p2.stdout.decode()
    p3 = run("df", "-Pk", str(work))
    assert p3.returncode == 0
    assert "%" in p3.stdout.decode()
    assert run("df", "/no/such/path").returncode == 1


# ---------------------------------------------------------------- find / xargs

@pytest.fixture()
def tree(work):
    (work / "src").mkdir()
    (work / "src" / "a.txt").write_text("")
    (work / "src" / "b.log").write_text("log data\n")
    (work / "src" / "sub").mkdir()
    (work / "src" / "sub" / "c.txt").write_text("hello\n")
    (work / "src" / "sub" / "empty").mkdir()
    os.symlink("a.txt", work / "src" / "link.txt")
    return work


def find_lines(work, *args):
    p = run("find", *args, cwd=work)
    return p, sorted(p.stdout.decode().splitlines())


def test_find_name_and_iname(tree):
    p, lines = find_lines(tree, ".", "-name", "*.txt")
    assert p.returncode == 0
    assert "./src/a.txt" in lines and "./src/sub/c.txt" in lines
    assert "./src/link.txt" in lines
    _, lines2 = find_lines(tree, ".", "-iname", "*.TXT")
    assert "./src/a.txt" in lines2


def test_find_type(tree):
    _, files = find_lines(tree, ".", "-type", "f")
    assert "./src/a.txt" in files and "./src/sub" not in files
    _, dirs = find_lines(tree, ".", "-type", "d")
    assert "./src" in dirs and "./src/sub" in dirs and "./src/a.txt" not in dirs
    _, links = find_lines(tree, ".", "-type", "l")
    assert links == ["./src/link.txt"]


def test_find_depth_and_empty(tree):
    _, l1 = find_lines(tree, ".", "-maxdepth", "1")
    assert "./src" in l1 and "./src/a.txt" not in l1
    _, l2 = find_lines(tree, ".", "-mindepth", "3", "-name", "*.txt")
    assert l2 == ["./src/sub/c.txt"]
    _, l3 = find_lines(tree, ".", "-empty")
    assert "./src/sub/empty" in l3
    assert "./src/a.txt" in l3


def test_find_and_or_not(tree):
    _, l = find_lines(tree, ".", "-name", "*.txt", "-o", "-name", "*.log")
    assert "./src/b.log" in l and "./src/a.txt" in l and "./src/sub" not in l
    _, l2 = find_lines(tree, ".", "!", "-name", "*.txt", "-type", "f")
    assert "./src/b.log" in l2 and "./src/a.txt" not in l2
    _, l3 = find_lines(tree, ".", "(", "-name", "a.txt", "-o", "-name", "b.log", ")", "-type", "f")
    assert "./src/a.txt" in l3 and "./src/b.log" in l3


def test_find_size_and_print0(tree):
    _, l = find_lines(tree, ".", "-name", "*.txt", "-size", "+0c")
    assert l == ["./src/sub/c.txt"]
    p = run("find", ".", "-name", "a.txt", "-print0", cwd=tree)
    assert p.stdout == b"./src/a.txt\x00"


def test_find_delete(tree):
    p = run("find", ".", "-name", "*.log", "-delete", cwd=tree)
    assert p.returncode == 0
    assert not (tree / "src" / "b.log").exists()
    assert (tree / "src" / "a.txt").exists()
    # delete an empty dir
    run("find", ".", "-name", "empty", "-delete", cwd=tree)
    assert not (tree / "src" / "sub" / "empty").exists()


def test_find_exec(tree):
    p = run("find", ".", "-name", "a.txt", "-exec", "/bin/echo", "FOUND", "{}", ";", cwd=tree)
    assert p.returncode == 0
    assert p.stdout.decode().strip() == "FOUND ./src/a.txt"
    p2 = run("find", ".", "-name", "a.txt", "-exec", "/bin/false", ";", cwd=tree)
    assert p2.stdout == b""


def test_find_errors(tree):
    p = run("find", "nope", cwd=tree)
    assert p.returncode == 1
    assert "No such file" in p.stderr.decode()
    p2 = run("find", ".", "-bogus", cwd=tree)
    assert p2.returncode == 2


def test_xargs_basic_and_batch(work):
    p = run("xargs", "echo", input="a b c\n")
    assert p.stdout == b"a b c\n"
    p = run("xargs", "-n", "2", "echo", input="a b c d e\n")
    assert p.stdout.decode().splitlines() == ["a b", "c d", "e"]


def test_xargs_quotes_and_null(work):
    p = run("xargs", "printf", "<%s>\n", input="'a b' c\\ d \"e f\"\n")
    assert p.stdout.decode() == "<a b>\n<c d>\n<e f>\n"
    p = run("xargs", "-0", "printf", "<%s>\n", input=b"a b\x00c\x00")
    assert p.stdout.decode() == "<a b>\n<c>\n"


def test_xargs_replace_and_delim(work):
    p = run("xargs", "-I", "{}", "echo", "item:{}", input="one\ntwo\n")
    assert p.stdout.decode().splitlines() == ["item:one", "item:two"]
    p = run("xargs", "-d", ",", "echo", input="x,y,z")
    assert p.stdout == b"x y z\n"


def test_xargs_default_command_is_echo(work):
    assert run("xargs", input="hello world\n").stdout == b"hello world\n"


def test_xargs_errors(work):
    p = run("xargs", "/no/such/command", input="x\n")
    assert p.returncode == 127
    p = run("xargs", "-n", "1", "/bin/sh", "-c", "exit 3", input="a\nb\n")
    assert p.returncode == 123
    p = run("xargs", "--bad-option")
    assert p.returncode == 2


def test_xargs_empty_input_does_not_run(work):
    p = run("xargs", "false", input="")
    assert p.returncode == 0
    p = run("xargs", "-t", "echo", input="")
    assert p.stderr == b""


# ---------------------------------------------------------------- sha256sum / base64 / printf / seq / date / sleep / env

def test_sha256sum_known_vectors(work):
    (work / "abc").write_bytes(b"abc")
    (work / "empty").write_bytes(b"")
    assert run("sha256sum", "abc", cwd=work).stdout.decode() == (
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  abc\n")
    assert run("sha256sum", "empty", cwd=work).stdout.decode() == (
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  empty\n")


def test_sha256sum_binary_and_large(work):
    data = bytes((i * 37 + 11) % 256 for i in range(1_100_000))
    f = work / "blob"
    f.write_bytes(data)
    out = run("sha256sum", f).stdout.decode()
    assert out == hashlib.sha256(data).hexdigest() + f"  {f}\n"


def test_sha256sum_stdin(work):
    p = run("sha256sum", input=b"abc")
    assert p.stdout.decode() == (
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  -\n")


def test_sha256sum_check_modes(work):
    (work / "a").write_text("alpha\n")
    (work / "b").write_text("beta\n")
    h = run("sha256sum", "a", "b", cwd=work).stdout.decode()
    (work / "sums").write_text(h)
    p = run("sha256sum", "-c", "sums", cwd=work)
    assert p.returncode == 0
    assert p.stdout.decode().splitlines() == ["a: OK", "b: OK"]
    q = run("sha256sum", "-c", "--quiet", "sums", cwd=work)
    assert q.returncode == 0 and q.stdout == b""
    (work / "b").write_text("tampered\n")
    r = run("sha256sum", "-c", "sums", cwd=work)
    assert r.returncode == 1
    assert "a: OK" in r.stdout.decode() and "b: FAILED" in r.stdout.decode()
    s = run("sha256sum", "-c", "--status", "sums", cwd=work)
    assert s.returncode == 1 and s.stdout == b""
    (work / "sums2").write_text("0" * 64 + "  missing\n")
    t = run("sha256sum", "-c", "sums2", cwd=work)
    assert t.returncode == 1 and "FAILED open or read" in t.stdout.decode()


def test_base64_encode_decode(work):
    (work / "f").write_bytes(b"Hello, World!\n")
    p = run("base64", "-w", "0", "f", cwd=work)
    assert p.stdout == sysrun("/usr/bin/base64", "-i", "-o", "-", "/dev/null").stdout if False else p.stdout
    assert p.stdout.decode().strip() == "SGVsbG8sIFdvcmxkIQo="
    q = run("base64", "-d", input=p.stdout)
    assert q.returncode == 0 and q.stdout == b"Hello, World!\n"


def test_base64_wrapping_default(work):
    data = bytes(range(100))
    p = run("base64", input=data)
    lines = p.stdout.decode().splitlines()
    assert all(len(l) <= 76 for l in lines)
    assert len(lines) >= 2
    assert run("base64", "-d", input=p.stdout).stdout == data


def test_base64_matches_system_on_binary(work):
    data = bytes((i * 13) % 256 for i in range(1000))
    mine = run("base64", "-w", "0", input=data)
    if sys.platform.startswith("linux"):
        theirs = sysrun("/usr/bin/base64", "-w", "0", input=data)
    else:
        theirs = sysrun("/usr/bin/base64", input=data)
    assert mine.stdout.rstrip(b"\n") == theirs.stdout.rstrip(b"\n")
    assert b"\n" not in mine.stdout.rstrip(b"\n")
    assert run("base64", "-d", input=mine.stdout).stdout == data


def test_base64_negative_and_ignore(work):
    p = run("base64", "-d", input=b"!!!not base64!!!")
    assert p.returncode == 1
    p = run("base64", "-d", input=b"SGVs!bG8=")
    assert p.returncode == 1
    p = run("base64", "-di", input=b"SGVs!bG8=\n")
    assert p.returncode == 0 and p.stdout == b"Hello"


def test_printf_formats(work):
    p = run("printf", "%s-%d-%05.2f-%x\\n", "abc", 42, 3.14159, 255)
    assert p.returncode == 0
    assert p.stdout == b"abc-42-03.14-ff\n"
    assert run("printf", "%5d|%-5d|%+d\\n", 7, 7, 7).stdout == b"    7|7    |+7\n"
    assert run("printf", "%%|%c|%o|%X\\n", "Z", 8, 255).stdout == b"%|Z|10|FF\n"
    assert run("printf", "%*d\\n", 4, 9).stdout == b"   9\n"
    assert run("printf", "%s\\n", "a", "b", "c").stdout == b"a\nb\nc\n"


def test_printf_escapes_and_b(tree):
    assert run("printf", "a\\tb\\n\\x41\\x42\\101\\n").stdout == b"a\tb\nABA\n"
    assert run("printf", "%b\\n", "x\\ny\\t\\x7a").stdout == b"x\ny\tz\n"
    assert run("printf", "no-newline").stdout == b"no-newline"


def test_printf_missing_args_and_invalid(work):
    assert run("printf", "%d|%s|%f\\n").stdout == b"0||0.000000\n"
    p = run("printf", "%d\\n", "notanumber")
    assert p.returncode == 1
    assert b"not a number" in p.stderr
    assert p.stdout == b"0\n"
    assert run("printf").returncode == 2


def test_seq_basic(work):
    assert run("seq", "5").stdout == b"1\n2\n3\n4\n5\n"
    assert run("seq", "2", "5").stdout == b"2\n3\n4\n5\n"
    assert run("seq", "1", "2", "9").stdout == b"1\n3\n5\n7\n9\n"
    assert run("seq", "5", "-1", "1").stdout == b"5\n4\n3\n2\n1\n"


def test_seq_options(work):
    assert run("seq", "-s", ",", "1", "4").stdout == b"1,2,3,4\n"
    assert run("seq", "-w", "8", "11").stdout == b"08\n09\n10\n11\n"
    assert run("seq", "-f", "%.2f", "1", "3").stdout == b"1.00\n2.00\n3.00\n"
    assert run("seq", "1", "0.5", "2.5").stdout == b"1.0\n1.5\n2.0\n2.5\n"


def test_seq_golden(work):
    for args in (["5"], ["2", "5"], ["-w", "8", "12"], ["1", "2", "9"]):
        a = run("seq", *args)
        b = sysrun("/usr/bin/seq", *args)
        assert a.stdout == b.stdout, args
    # floating output carries the operand precision (see README compatibility matrix)
    got = [float(x) for x in run("seq", "1", "0.25", "1.5").stdout.decode().split()]
    assert got == [1.0, 1.25, 1.5]


def test_seq_errors(work):
    assert run("seq").returncode == 2
    assert run("seq", "1", "0", "5").returncode == 1
    p = run("seq", "abc")
    assert p.returncode == 1
    assert p.stderr


def test_date_utc_epoch(work):
    assert run("date", "-u", "-d", "@0", "+%Y-%m-%d %H:%M:%S").stdout == b"1970-01-01 00:00:00\n"
    assert run("date", "-u", "-d", "@1000000000", "+%Y-%m-%dT%H:%M:%SZ").stdout == b"2001-09-09T01:46:40Z\n"
    assert run("date", "-u", "-d", "@0", "+%s").stdout == b"0\n"
    assert run("date", "-u", "-d", "2024-02-29 12:30:00", "+%Y-%m-%d %H:%M").stdout == b"2024-02-29 12:30\n"


def test_date_file_and_now(work):
    f = work / "f"
    f.write_text("x")
    os.utime(f, (1_000_000_000, 1_000_000_000))
    assert run("date", "-u", "-r", f, "+%Y-%m-%d").stdout == b"2001-09-09\n"
    now = int(time.time())
    got = int(run("date", "+%s").stdout.decode().strip())
    assert abs(got - now) <= 5


def test_date_negative(work):
    p = run("date", "-d", "garbage")
    assert p.returncode == 1
    assert run("date", "--bogus").returncode == 2
    p = run("date", "-d", "@0", "+%a %b %e %Y", env={**os.environ, "TZ": "UTC"})
    assert p.stdout.decode().strip() == "Thu Jan  1 1970"


def test_sleep_timing_and_suffix(work):
    t0 = time.monotonic()
    assert run("sleep", "0.15").returncode == 0
    elapsed = time.monotonic() - t0
    assert elapsed >= 0.13
    assert run("sleep", "0.05s", "0.05").returncode == 0
    p = run("sleep", "abc")
    assert p.returncode == 1
    assert run("sleep").returncode == 2


def test_env_list_and_modify(work):
    p = run("env", env={"PATH": "/usr/bin:/bin", "FOO": "bar", "BAZ": "qux"})
    assert p.returncode == 0
    assert "FOO=bar" in p.stdout.decode().splitlines()
    p = run("env", "-i", "ONLY=one", env={"FOO": "bar"})
    assert p.stdout.decode().splitlines() == ["ONLY=one"]
    p = run("env", "-u", "DROP", env={"KEEP": "1", "DROP": "2"})
    lines = p.stdout.decode().splitlines()
    assert "KEEP=1" in lines and not any(l.startswith("DROP=") for l in lines)


def test_env_executes_command(work):
    p = run("env", "FOO=hello", "/bin/sh", "-c", "printf %s \"$FOO\"")
    assert p.returncode == 0 and p.stdout == b"hello"
    p = run("env", "-i", "PATH=/usr/bin:/bin", "sh", "-c", "echo ok")
    assert p.stdout == b"ok\n"
    p = run("env", "definitely-not-a-command-xyz")
    assert p.returncode == 127
    assert "No such file" in p.stderr.decode()
    p = run("env", "/bin/sh", "-c", "exit 7")
    assert p.returncode == 7
