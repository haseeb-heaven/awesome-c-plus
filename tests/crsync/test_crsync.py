"""End-to-end tests for crsync (Modern C+ incremental file synchronization).

Covers the CLI, local delta sync, metadata preservation, --dry-run, --delete,
excludes, the ssh transport (push + pull through a local ssh stand-in), and
protocol-level negative cases driven straight at `crsync --server`.

Run:  python3 -m pytest -q tests/crsync
"""
import hashlib
import os
import shutil
import stat
import struct
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "crsync"
BIN = PROJECT / "bin" / "crsync"

MAGIC = b"CRSYNC1\n"
MSG_S_DIR = 1
MSG_S_FILE = 2
MSG_S_LINK = 3
MSG_S_LITERAL = 4
MSG_S_COPY = 5
MSG_S_END_FILE = 6
MSG_S_BYE = 7
MSG_S_ERROR = 8
MSG_R_SKIP = 9
MSG_R_SIG = 10
MSG_R_ACK = 11
MSG_R_ABORT = 12
MSG_R_STATUS = 13


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    env.setdefault("PATH", "")
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin"
    if sdk.is_dir():
        env["PATH"] = f"{sdk}:{env['PATH']}"
    r = subprocess.run(["bash", str(PROJECT / "build.sh")], cwd=PROJECT, env=env,
                       capture_output=True, text=True, timeout=600)
    if r.returncode != 0:
        raise RuntimeError(f"build failed:\n{r.stdout}\n{r.stderr}")


@pytest.fixture(scope="session", autouse=True)
def _build_once():
    ensure_binary()


def run(args, cwd=None, check=False, timeout=120, env=None):
    r = subprocess.run([str(BIN)] + [str(a) for a in args], cwd=cwd, capture_output=True,
                       text=True, timeout=timeout, env=env)
    if check and r.returncode != 0:
        raise AssertionError(f"crsync failed ({r.returncode}): {r.stdout}\n{r.stderr}")
    return r


def make_fake_ssh(tmpdir: Path) -> Path:
    script = tmpdir / "fakessh.sh"
    script.write_text('#!/bin/sh\n# ssh stand-in: ignore the host and run the remote command locally\n'
                      'host="$1"; shift\nexec sh -c "$1"\n')
    script.chmod(0o755)
    return script


def tree_snapshot(root: Path):
    """Map relative path -> (kind, payload) for byte/mode/link comparison."""
    out = {}
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        dirnames.sort()
        filenames.sort()
        for name in dirnames + filenames:
            p = Path(dirpath) / name
            rel = str(p.relative_to(root))
            st = os.lstat(p)
            if stat.S_ISLNK(st.st_mode):
                out[rel] = ("link", os.readlink(p))
            elif stat.S_ISDIR(st.st_mode):
                out[rel] = ("dir", None)
            else:
                out[rel] = ("file", p.read_bytes())
    return out


def write_tree(root: Path):
    (root / "sub" / "deep").mkdir(parents=True)
    (root / "a.txt").write_bytes(b"hello crsync\n")
    (root / "sub" / "b.bin").write_bytes(bytes(range(256)) * 40)
    (root / "sub" / "deep" / "c.txt").write_bytes(b"deep file\n")
    (root / "empty.dat").write_bytes(b"")
    (root / "space name.txt").write_text("spaces are fine\n")
    (root / "unicode-\u00e9\u00e8.txt").write_text("unicode name\n", encoding="utf-8")
    os.symlink("a.txt", root / "link-to-a")
    os.chmod(root / "a.txt", 0o640)
    os.utime(root / "a.txt", (1_600_000_000, 1_600_000_000))


# --------------------------------------------------------------------------
# CLI surface
# --------------------------------------------------------------------------

def test_help_lists_features_and_exit_zero():
    r = run(["--help"])
    assert r.returncode == 0
    for word in ("--dry-run", "--delete", "--exclude", "--checksum", "--whole-file",
                 "--rsh", "--selftest", "USAGE", "EXIT CODES"):
        assert word in r.stdout


def test_version():
    r = run(["--version"])
    assert r.returncode == 0
    assert "crsync 1.0.0" in r.stdout
    assert "CRSYNC1" in r.stdout


def test_selftest_unit_checks_pass():
    r = run(["--selftest"])
    assert r.returncode == 0, r.stdout + r.stderr
    assert "failed" in r.stdout
    assert "0 failed" in r.stdout
    assert "rolling checksum step matches full window recompute" in r.stdout
    assert "mutated file reconstructs byte-identically" in r.stdout
    assert "parent traversal rejected" in r.stdout
    assert "framed message round trip" in r.stdout


def test_no_arguments_is_usage_error():
    r = run([])
    assert r.returncode == 2
    assert "USAGE" in r.stderr


def test_unknown_option_is_usage_error():
    r = run(["--definitely-not-a-flag", "a", "b"])
    assert r.returncode == 2
    assert "unknown option" in r.stderr


def test_invalid_block_size_rejected(tmp_path):
    src = tmp_path / "src"
    src.mkdir()
    (src / "a").write_text("x")
    for bad in ("0", "100", "99999999", "abc"):
        r = run(["--block-size", bad, src, tmp_path / "dst"])
        assert r.returncode == 2, bad
        assert "block-size" in r.stderr


def test_option_missing_value():
    r = run(["--exclude"])
    assert r.returncode == 2


def test_missing_source_fails(tmp_path):
    r = run([tmp_path / "does-not-exist", tmp_path / "dst"])
    assert r.returncode == 1
    assert "source not found" in r.stderr


# --------------------------------------------------------------------------
# Local sync basics
# --------------------------------------------------------------------------

def test_full_tree_sync_local_matches_byte_for_byte(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    write_tree(src)
    r = run(["-av", f"{src}/", dst], check=True)
    assert r.returncode == 0
    snap_src = tree_snapshot(src)
    snap_dst = tree_snapshot(dst)
    assert snap_src == snap_dst
    # second pass is a no-op for unchanged files
    r2 = run(["-av", f"{src}/", dst], check=True)
    assert "files 0 sent" in r2.stdout
    assert "6 up to date" in r2.stdout


def test_permissions_and_times_preserved(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    (src / "d").mkdir(parents=True)
    f = src / "d" / "tool.sh"
    f.write_text("#!/bin/sh\necho hi\n")
    os.chmod(f, 0o750)
    os.utime(f, (1_500_000_000, 1_500_000_000))
    os.chmod(src / "d", 0o700)
    os.utime(src / "d", (1_500_000_100, 1_500_000_100))
    run(["-av", f"{src}/", dst], check=True)
    sf = os.stat(dst / "d" / "tool.sh")
    assert stat.S_IMODE(sf.st_mode) == 0o750
    assert int(sf.st_mtime) == 1_500_000_000
    sd = os.stat(dst / "d")
    assert stat.S_IMODE(sd.st_mode) == 0o700
    assert int(sd.st_mtime) == 1_500_000_100


def test_without_perms_flag_files_get_default_mode(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    f = src / "secret.txt"
    f.write_text("data")
    os.chmod(f, 0o600)
    run(["-r", f"{src}/", dst], check=True)
    assert stat.S_IMODE(os.stat(dst / "secret.txt").st_mode) == 0o644


def test_trailing_slash_semantics(tmp_path):
    src = tmp_path / "src"
    src.mkdir()
    (src / "x.txt").write_text("x")
    # without the trailing slash the directory itself lands under DEST
    d1 = tmp_path / "d1"
    run(["-r", src, d1], check=True)
    assert (d1 / "src" / "x.txt").exists()
    # with it, the contents land directly in DEST
    d2 = tmp_path / "d2"
    run(["-r", f"{src}/", d2], check=True)
    assert (d2 / "x.txt").exists()
    assert not (d2 / "src").exists()


def test_single_file_to_new_name(tmp_path):
    src = tmp_path / "one.txt"
    src.write_text("just one")
    target = tmp_path / "renamed.txt"
    r = run(["-a", src, target], check=True)
    assert target.is_file()
    assert target.read_text() == "just one"


def test_single_file_into_existing_dir(tmp_path):
    src = tmp_path / "one.txt"
    src.write_text("just one")
    d = tmp_path / "dir"
    d.mkdir()
    run(["-a", src, d], check=True)
    assert (d / "one.txt").read_text() == "just one"


def test_multiple_sources_into_one_destination(tmp_path):
    s1 = tmp_path / "s1"
    s2 = tmp_path / "s2"
    s1.mkdir()
    s2.mkdir()
    (s1 / "a.txt").write_text("a")
    (s2 / "b.txt").write_text("b")
    dst = tmp_path / "dst"
    run(["-a", f"{s1}/", f"{s2}/", dst], check=True)
    assert (dst / "a.txt").read_text() == "a"
    assert (dst / "b.txt").read_text() == "b"


def test_symlinks_only_with_links_flag(tmp_path):
    src = tmp_path / "src"
    src.mkdir()
    (src / "target.txt").write_text("t")
    os.symlink("target.txt", src / "sym")
    d1 = tmp_path / "d1"
    r = run(["-r", f"{src}/", d1], check=True)
    assert not (d1 / "sym").exists() and not (d1 / "sym").is_symlink()
    assert "skipping symlink" in r.stderr
    d2 = tmp_path / "d2"
    run(["-rl", f"{src}/", d2], check=True)
    assert (d2 / "sym").is_symlink()
    assert os.readlink(d2 / "sym") == "target.txt"


def test_empty_file_syncs_and_skips(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    (src / "zero").write_bytes(b"")
    run(["-av", f"{src}/", dst], check=True)
    assert (dst / "zero").read_bytes() == b""
    r = run(["-av", f"{src}/", dst], check=True)
    assert "1 up to date" in r.stdout


# --------------------------------------------------------------------------
# Delta algorithm correctness + efficiency
# --------------------------------------------------------------------------

def test_identical_resync_sends_no_file_data(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    (src / "big.bin").write_bytes(os.urandom(512 * 1024))
    run(["-av", f"{src}/", dst], check=True)
    r = run(["-av", f"{src}/", dst], check=True)
    assert "files 0 sent" in r.stdout
    assert "0 bytes" in r.stdout.split("literal")[1].split("matched")[0] or "literal 0" in r.stdout


def test_delta_same_size_mutation_is_small_and_exact(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    size = 1024 * 1024
    data = bytearray(os.urandom(size))
    (src / "blob.bin").write_bytes(bytes(data))
    run(["-a", f"{src}/", dst], check=True)
    # mutate 64 bytes in the middle, keep the length identical
    data[500_000:500_064] = os.urandom(64)
    (src / "blob.bin").write_bytes(bytes(data))
    # make sure the quick check notices the change via mtime
    os.utime(src / "blob.bin", (time.time() + 5, time.time() + 5))
    r = run(["-av", f"{src}/", dst], check=True)
    assert (dst / "blob.bin").read_bytes() == bytes(data)
    stats = r.stdout.splitlines()
    summary = [l for l in stats if l.startswith("total size")][0]
    literal = int(summary.split("literal ")[1].split(" ")[0])
    assert literal <= 4 * 65536, f"delta sent too much literal data: {literal}"
    assert literal < size // 8


def test_delta_append_truncate_and_insert(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    base = os.urandom(300 * 1024)
    (src / "f.bin").write_bytes(base)
    run(["-a", f"{src}/", dst], check=True)
    # append
    appended = base + b"TAIL" * 100
    (src / "f.bin").write_bytes(appended)
    os.utime(src / "f.bin", (time.time() + 5, time.time() + 5))
    run(["-av", f"{src}/", dst], check=True)
    assert (dst / "f.bin").read_bytes() == appended
    # truncate
    truncated = appended[:len(appended) // 2]
    (src / "f.bin").write_bytes(truncated)
    os.utime(src / "f.bin", (time.time() + 10, time.time() + 10))
    run(["-av", f"{src}/", dst], check=True)
    assert (dst / "f.bin").read_bytes() == truncated
    # insert in the middle (shifts every later byte)
    inserted = truncated[:1000] + b"INSERTED-BYTES" * 8 + truncated[1000:]
    (src / "f.bin").write_bytes(inserted)
    os.utime(src / "f.bin", (time.time() + 15, time.time() + 15))
    r = run(["-av", f"{src}/", dst], check=True)
    assert (dst / "f.bin").read_bytes() == inserted
    summary = [l for l in r.stdout.splitlines() if l.startswith("total size")][0]
    literal = int(summary.split("literal ")[1].split(" ")[0])
    # only a few blocks around the insertion should be resent
    assert literal <= 64 * 1024, f"insertion delta too large: {literal}"


def test_checksum_mode_detects_same_size_same_mtime_difference(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    (src / "f.txt").write_text("AAAA")
    run(["-a", f"{src}/", dst], check=True)
    st = os.stat(src / "f.txt")
    (src / "f.txt").write_text("BBBB")
    os.utime(src / "f.txt", ns=(st.st_atime_ns, st.st_mtime_ns))  # same size + mtime
    # default quick check trusts size+mtime -> skipped (documented rsync semantics)
    r0 = run(["-av", f"{src}/", dst], check=True)
    assert (dst / "f.txt").read_text() == "AAAA"
    assert "files 0 sent" in r0.stdout
    # --checksum forces content comparison through the delta
    r1 = run(["-avc", f"{src}/", dst], check=True)
    assert (dst / "f.txt").read_text() == "BBBB"
    assert "files 1 sent" in r1.stdout


def test_whole_file_flag_skips_delta(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    data = os.urandom(200 * 1024)
    (src / "f.bin").write_bytes(data)
    run(["-a", f"{src}/", dst], check=True)
    data = data[:1000] + b"Z" + data[1001:]
    (src / "f.bin").write_bytes(data)
    os.utime(src / "f.bin", (time.time() + 5, time.time() + 5))
    r = run(["-avW", f"{src}/", dst], check=True)
    assert (dst / "f.bin").read_bytes() == data
    summary = [l for l in r.stdout.splitlines() if l.startswith("total size")][0]
    literal = int(summary.split("literal ")[1].split(" ")[0])
    assert literal == len(data)


def test_big_file_mutation_efficiency_8mib(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    size = 8 * 1024 * 1024
    data = bytearray(os.urandom(size))
    (src / "huge.bin").write_bytes(bytes(data))
    run(["-a", f"{src}/", dst], check=True)
    data[4 * 1024 * 1024:4 * 1024 * 1024 + 32] = os.urandom(32)
    (src / "huge.bin").write_bytes(bytes(data))
    os.utime(src / "huge.bin", (time.time() + 5, time.time() + 5))
    r = run(["-av", f"{src}/", dst], check=True)
    assert (dst / "huge.bin").read_bytes() == bytes(data)
    summary = [l for l in r.stdout.splitlines() if l.startswith("total size")][0]
    literal = int(summary.split("literal ")[1].split(" ")[0])
    assert literal <= 4 * 65536
    sent = int([l for l in r.stdout.splitlines() if l.startswith("sent ")][0].split(" ")[1])
    assert sent < size // 8


def test_weak_checksum_collision_is_verified_by_strong_hash(tmp_path):
    """Two different 4 KiB blocks with an identical weak checksum must not be
    confused: the SHA-256 block signature has to reject the candidate."""
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    block = 4096
    a = bytes([100]) * block
    b = bytearray(a)
    b[0], b[1], b[2] = 101, 98, 101  # same byte sum and same weighted sum as a
    b = bytes(b)

    def weak(data: bytes):
        s1 = sum(data) % 65536
        s2 = sum((len(data) - i) * byte for i, byte in enumerate(data)) % 65536
        return (s1, s2)

    assert weak(a) == weak(b) and a != b
    (src / "collide.bin").write_bytes(a)
    run(["-a", f"{src}/", dst], check=True)
    assert (dst / "collide.bin").read_bytes() == a
    (src / "collide.bin").write_bytes(b)
    os.utime(src / "collide.bin", (time.time() + 5, time.time() + 5))
    r = run(["-av", f"{src}/", dst], check=True)
    assert (dst / "collide.bin").read_bytes() == b
    summary = [l for l in r.stdout.splitlines() if l.startswith("total size")][0]
    assert "literal 4096" in summary  # the colliding block was resent as literal


# --------------------------------------------------------------------------
# --dry-run, --delete, --exclude
# --------------------------------------------------------------------------

def test_dry_run_writes_nothing(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    (src / "new.txt").write_text("new")
    run(["-a", f"{src}/", dst], check=True)
    (src / "new.txt").write_text("changed content")
    (src / "another.txt").write_text("another")
    (dst / "stale.txt").write_text("stale")
    before = tree_snapshot(dst)
    r = run(["-avn", "--delete", f"{src}/", dst], check=True)
    assert "dry-run" in r.stdout
    assert tree_snapshot(dst) == before
    assert not (dst / "another.txt").exists()
    assert (dst / "new.txt").read_text() == "new"
    assert (dst / "stale.txt").exists()
    # and the real run applies it
    run(["-av", "--delete", f"{src}/", dst], check=True)
    assert (dst / "another.txt").read_text() == "another"
    assert (dst / "new.txt").read_text() == "changed content"
    assert not (dst / "stale.txt").exists()


def test_dry_run_on_fresh_destination_creates_nothing(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    (src / "f").write_text("x")
    r = run(["-an", f"{src}/", dst], check=True)
    assert not dst.exists()
    assert "dry-run" in r.stdout


def test_delete_removes_extraneous_files_and_dirs(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    (src / "keep").mkdir(parents=True)
    (src / "keep" / "a.txt").write_text("a")
    (dst / "old" / "nested").mkdir(parents=True)
    (dst / "old" / "nested" / "junk.txt").write_text("junk")
    (dst / "keep").mkdir(parents=True)
    (dst / "keep" / "stale.txt").write_text("stale")
    r = run(["-av", "--delete", f"{src}/", dst], check=True)
    assert "deleted" in r.stdout
    assert not (dst / "old").exists()
    assert not (dst / "keep" / "stale.txt").exists()
    assert (dst / "keep" / "a.txt").read_text() == "a"


def test_delete_protects_excluded_paths(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    src.mkdir()
    (src / "a.txt").write_text("a")
    dst.mkdir()
    (dst / "keep.log").write_text("local log")
    (dst / "cache").mkdir()
    (dst / "cache" / "c.bin").write_text("cached")
    (dst / "junk.txt").write_text("junk")
    run(["-av", "--delete", "--exclude=*.log", "--exclude=cache/", f"{src}/", dst], check=True)
    assert (dst / "keep.log").read_text() == "local log"
    assert (dst / "cache" / "c.bin").read_text() == "cached"
    assert not (dst / "junk.txt").exists()


def test_exclude_patterns(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    (src / "build" / "obj").mkdir(parents=True)
    (src / "docs" / "private").mkdir(parents=True)
    (src / "docs" / "public").mkdir(parents=True)
    (src / "build" / "out.o").write_text("o")
    (src / "build" / "obj" / "x.o").write_text("x")
    (src / "docs" / "private" / "secret.md").write_text("s")
    (src / "docs" / "public" / "readme.md").write_text("r")
    (src / "keep.txt").write_text("k")
    (src / "notes.tmp").write_text("t")
    (src / "sub").mkdir()
    (src / "sub" / "deep.tmp").write_text("t2")
    excl = tmp_path / "excludes.txt"
    excl.write_text("# comment\n*.tmp\nbuild/\ndocs/private/*.md\n")
    r = run(["-av", f"--exclude-from={excl}", f"{src}/", dst], check=True)
    got = sorted(tree_snapshot(dst).keys())
    assert "keep.txt" in got
    assert "docs/public/readme.md" in got
    assert not any(k.startswith("build") for k in got)
    assert "notes.tmp" not in got and "sub/deep.tmp" not in got
    assert "docs/private/secret.md" not in got
    assert not (dst / "notes.tmp").exists()


def test_exclude_globstar(tmp_path):
    src = tmp_path / "src"
    dst = tmp_path / "dst"
    (src / "a" / "b").mkdir(parents=True)
    (src / "a" / "b" / "one.log").write_text("1")
    (src / "a" / "two.log").write_text("2")
    (src / "keep.txt").write_text("k")
    run(["-av", "--exclude=**/*.log", f"{src}/", dst], check=True)
    got = sorted(tree_snapshot(dst).keys())
    assert "keep.txt" in got
    assert "a/two.log" not in got
    assert "a/b/one.log" not in got


# --------------------------------------------------------------------------
# ssh transport (push + pull via a local ssh stand-in)
# --------------------------------------------------------------------------

def ssh_args(tmp_path, fake_ssh, host="testhost"):
    return ["--rsync-path", str(BIN), "-e", str(fake_ssh)]


def test_ssh_push_full_then_delta(tmp_path):
    fake = make_fake_ssh(tmp_path)
    src = tmp_path / "src"
    write_tree(src)
    remote = tmp_path / "remote"
    r = run(["-av"] + ssh_args(tmp_path, fake) + [f"{src}/", f"testhost:{remote}"], check=True)
    assert tree_snapshot(src) == tree_snapshot(remote)
    assert "files 6 sent" in r.stdout  # 6 regular files
    # second push transfers no file data
    r2 = run(["-av"] + ssh_args(tmp_path, fake) + [f"{src}/", f"testhost:{remote}"], check=True)
    assert "files 0 sent" in r2.stdout
    # mutate one file in place and push again: delta over ssh
    p = src / "sub" / "b.bin"
    data = bytearray(p.read_bytes())
    data[2000:2010] = b"0123456789"
    p.write_bytes(bytes(data))
    os.utime(p, (time.time() + 5, time.time() + 5))
    r3 = run(["-av"] + ssh_args(tmp_path, fake) + [f"{src}/", f"testhost:{remote}"], check=True)
    assert tree_snapshot(src) == tree_snapshot(remote)
    summary = [l for l in r3.stdout.splitlines() if l.startswith("total size")][0]
    assert "files 1 sent" in summary
    assert int(summary.split("literal ")[1].split(" ")[0]) <= 16384


def test_ssh_pull_full_and_delta(tmp_path):
    fake = make_fake_ssh(tmp_path)
    remote = tmp_path / "remote_src"
    write_tree(remote)
    local = tmp_path / "local"
    r = run(["-av"] + ssh_args(tmp_path, fake) + [f"testhost:{remote}/", local], check=True)
    assert tree_snapshot(remote) == tree_snapshot(local)
    # mutate the remote source, pull again: delta is applied locally
    p = remote / "sub" / "b.bin"
    data = bytearray(p.read_bytes())
    data[5000:5010] = b"abcdefghij"
    p.write_bytes(bytes(data))
    os.utime(p, (time.time() + 5, time.time() + 5))
    r2 = run(["-av"] + ssh_args(tmp_path, fake) + [f"testhost:{remote}/", local], check=True)
    assert tree_snapshot(remote) == tree_snapshot(local)
    assert "skipped" in r2.stdout


def test_ssh_remote_failure_is_reported(tmp_path):
    bad = tmp_path / "badssh.sh"
    bad.write_text("#!/bin/sh\necho 'ssh: connect to host testhost port 22: Connection refused' >&2\nexit 255\n")
    bad.chmod(0o755)
    src = tmp_path / "src"
    src.mkdir()
    (src / "a").write_text("a")
    r = run(["-av", "--rsync-path", str(BIN), "-e", str(bad), f"{src}/", "testhost:/tmp/nowhere"])
    assert r.returncode == 1
    assert r.stderr.strip() != ""


def test_both_remote_and_multiple_remote_sources_rejected(tmp_path):
    fake = make_fake_ssh(tmp_path)
    r = run(["-av"] + ssh_args(tmp_path, fake) + ["h1:/a", "h2:/b"])
    assert r.returncode == 1
    assert "remote" in r.stderr


# --------------------------------------------------------------------------
# Protocol-level negative tests (drive crsync --server by hand)
# --------------------------------------------------------------------------

def encode_str(text: str) -> bytes:
    raw = text.encode()
    return struct.pack(">H", len(raw)) + raw


def frame(msg_type: int, payload: bytes = b"") -> bytes:
    return struct.pack(">BI", msg_type, len(payload)) + payload


def read_msg(stream):
    hdr = stream.read(5)
    if len(hdr) != 5:
        return None, b""
    msg_type, length = struct.unpack(">BI", hdr)
    payload = stream.read(length)
    return msg_type, payload


def start_server(dest: Path, extra_args=()):
    proc = subprocess.Popen([str(BIN), "--server", *extra_args, ".", str(dest)],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE)
    return proc


def finish(proc, timeout=10):
    out, err = proc.communicate(timeout=timeout)
    return proc.returncode, err.decode(errors="replace")


def test_server_rejects_non_protocol_garbage(tmp_path):
    dest = tmp_path / "dst"
    proc = subprocess.run([str(BIN), "--server", ".", str(dest)],
                          input=b"GET / HTTP/1.1\r\n\r\n", capture_output=True, timeout=10)
    assert proc.returncode != 0
    assert "handshake" in proc.stderr.decode(errors="replace").lower()
    assert not dest.exists() or not any(dest.iterdir())


def test_server_rejects_parent_traversal(tmp_path):
    dest = tmp_path / "dst"
    dest.mkdir()
    proc = start_server(dest)
    assert proc.stdin and proc.stdout
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    payload = encode_str("../escaped.txt") + struct.pack(">IQ", 0o644, 0) + struct.pack(">Q", 4)
    proc.stdin.write(frame(MSG_S_FILE, payload))
    proc.stdin.flush()
    msg_type, payload = read_msg(proc.stdout)
    assert msg_type == MSG_R_ABORT
    rc, err = finish(proc)
    assert rc != 0
    assert not (tmp_path / "escaped.txt").exists()
    assert not (dest / "escaped.txt").exists()


def test_server_rejects_absolute_path(tmp_path):
    dest = tmp_path / "dst"
    dest.mkdir()
    proc = start_server(dest)
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    victim = tmp_path / "absolute-victim.txt"
    payload = encode_str(str(victim)) + struct.pack(">Q", 4) + struct.pack(">IQ", 0o644, 0)
    proc.stdin.write(frame(MSG_S_FILE, payload))
    proc.stdin.flush()
    msg_type, _ = read_msg(proc.stdout)
    assert msg_type == MSG_R_ABORT
    rc, _ = finish(proc)
    assert rc != 0
    assert not victim.exists()


def test_server_rejects_integrity_mismatch_and_leaves_no_temp(tmp_path):
    dest = tmp_path / "dst"
    dest.mkdir()
    proc = start_server(dest)
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    # announce a 3-byte file; receiver has nothing so it replies with an empty signature
    proc.stdin.write(frame(MSG_S_FILE, encode_str("a.txt") + struct.pack(">Q", 3) +
                           struct.pack(">IQ", 0o644, 0)))
    proc.stdin.flush()
    msg_type, payload = read_msg(proc.stdout)
    assert msg_type == MSG_R_SIG
    block_size, count = struct.unpack(">II", payload[:8])
    assert count == 0
    proc.stdin.write(frame(MSG_S_LITERAL, b"abc"))
    wrong = hashlib.sha256(b"abd").digest()
    proc.stdin.write(frame(MSG_S_END_FILE, struct.pack(">Q", 3) + wrong))
    proc.stdin.flush()
    msg_type, _ = read_msg(proc.stdout)
    assert msg_type == MSG_R_ABORT
    rc, err = finish(proc)
    assert rc != 0
    assert "integrity" in err.lower()
    assert not (dest / "a.txt").exists()
    assert not any(p.name.startswith(".crsync.tmp") for p in dest.iterdir())


def test_server_rejects_invalid_copy_token(tmp_path):
    dest = tmp_path / "dst"
    dest.mkdir()
    proc = start_server(dest)
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    proc.stdin.write(frame(MSG_S_FILE, encode_str("b.txt") + struct.pack(">Q", 4096) +
                           struct.pack(">IQ", 0o644, 0)))
    proc.stdin.flush()
    msg_type, payload = read_msg(proc.stdout)
    assert msg_type == MSG_R_SIG and struct.unpack(">II", payload[:8])[1] == 0
    proc.stdin.write(frame(MSG_S_COPY, struct.pack(">II", 0, 1)))
    proc.stdin.flush()
    msg_type, _ = read_msg(proc.stdout)
    assert msg_type == MSG_R_ABORT
    rc, _ = finish(proc)
    assert rc != 0
    assert not (dest / "b.txt").exists()


def test_server_truncated_stream_leaves_no_partial_file(tmp_path):
    dest = tmp_path / "dst"
    dest.mkdir()
    proc = start_server(dest)
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    proc.stdin.write(frame(MSG_S_FILE, encode_str("t.txt") + struct.pack(">Q", 100) +
                           struct.pack(">IQ", 0o644, 0)))
    proc.stdin.flush()
    read_msg(proc.stdout)
    proc.stdin.write(frame(MSG_S_LITERAL, b"partial"))
    proc.stdin.flush()
    proc.stdin.close()
    rc = proc.wait(timeout=10)
    assert rc != 0
    assert not (dest / "t.txt").exists()
    assert not any(p.name.startswith(".crsync.tmp") for p in dest.iterdir())


def test_server_rejects_oversized_declared_frame(tmp_path):
    dest = tmp_path / "dst"
    dest.mkdir()
    proc = start_server(dest)
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    proc.stdin.write(struct.pack(">BI", MSG_S_LITERAL, 0x7FFFFFFF))
    proc.stdin.flush()
    rc = proc.wait(timeout=10)
    assert rc != 0


def test_server_error_message_reports_remote_error(tmp_path):
    dest = tmp_path / "dst"
    dest.mkdir()
    proc = start_server(dest)
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    proc.stdin.write(frame(MSG_S_ERROR, encode_str("sender says no")))
    proc.stdin.flush()
    rc, err = finish(proc)
    assert rc != 0
    assert "sender says no" in err


def test_server_successful_manual_transfer_with_delete(tmp_path):
    """A hand-built minimal protocol session: directory + file + delete + status."""
    dest = tmp_path / "dst"
    dest.mkdir()
    (dest / "stale.txt").write_text("stale")
    proc = start_server(dest, extra_args=["--delete", "--times", "--perms"])
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    proc.stdin.write(frame(MSG_S_DIR, encode_str("d") + struct.pack(">IQ", 0o755, 0)))
    body = b"manual protocol payload"
    proc.stdin.write(frame(MSG_S_FILE, encode_str("d/f.txt") + struct.pack(">Q", len(body)) +
                           struct.pack(">IQ", 0o640, 1_600_000_000_000_000_000)))
    proc.stdin.flush()
    msg_type, payload = read_msg(proc.stdout)
    assert msg_type == MSG_R_SIG
    proc.stdin.write(frame(MSG_S_LITERAL, body))
    proc.stdin.write(frame(MSG_S_END_FILE, struct.pack(">Q", len(body)) + hashlib.sha256(body).digest()))
    proc.stdin.flush()
    msg_type, _ = read_msg(proc.stdout)
    assert msg_type == MSG_R_ACK
    proc.stdin.write(frame(MSG_S_BYE))
    proc.stdin.flush()
    msg_type, payload = read_msg(proc.stdout)
    assert msg_type == MSG_R_STATUS
    deleted, written, written_bytes = struct.unpack(">QQQ", payload)
    rc, err = finish(proc)
    assert rc == 0, err
    assert (dest / "d" / "f.txt").read_bytes() == body
    assert not (dest / "stale.txt").exists()
    assert deleted == 1
    assert written == 1 and written_bytes == len(body)
    st = os.stat(dest / "d" / "f.txt")
    assert stat.S_IMODE(st.st_mode) == 0o640
    assert int(st.st_mtime) == 1_600_000_000


def test_server_is_quiet_on_stdout_when_successful(tmp_path):
    """The server must only emit protocol bytes to stdout, never log lines."""
    dest = tmp_path / "dst"
    dest.mkdir()
    proc = start_server(dest, extra_args=["--verbose"])
    proc.stdin.write(MAGIC)
    proc.stdin.flush()
    assert proc.stdout.read(8) == MAGIC
    proc.stdin.write(frame(MSG_S_DIR, encode_str("d") + struct.pack(">IQ", 0o755, 0)))
    proc.stdin.write(frame(MSG_S_BYE))
    proc.stdin.flush()
    msg_type, _ = read_msg(proc.stdout)
    assert msg_type == MSG_R_STATUS
    rest = proc.stdout.read()
    rc, err = finish(proc)
    assert rc == 0
    assert rest == b"", f"unexpected stdout after protocol bytes: {rest!r}"
