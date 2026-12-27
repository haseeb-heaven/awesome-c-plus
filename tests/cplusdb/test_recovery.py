"""Crash-recovery and disk-corruption tests for cplusdb.

Covers a SIGKILL during a streaming batch, a write cut short by a full disk,
garbage appended to the log and multiple file truncation points.
"""
import json
import os
import resource
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cplusdb" / "bin" / "cplusdb"


def run(*args, stdin=None, check=True, timeout=30):
    p = subprocess.run([str(BIN), *map(str, args)], capture_output=True, text=True,
                       input=stdin, timeout=timeout)
    if check and p.returncode != 0:
        raise AssertionError(f"cplusdb {' '.join(map(str, args))} failed ({p.returncode}): {p.stdout}{p.stderr}")
    return p


def init_db(tmp_path, name="db"):
    db = tmp_path / name
    run("init", db)
    return db


def verify_rc(db):
    p = run("verify", db, check=False)
    return p.returncode, p.stdout, p.stderr


def test_streaming_batch_sigkill_midway_keeps_acked_records_and_verifies(tmp_path):
    db = init_db(tmp_path)
    infile = tmp_path / "batch.jsonl"
    with open(infile, "w") as f:
        for i in range(400):
            f.write(json.dumps({"op": "put", "id": "k%04d" % i, "doc": {"v": "x" * 200}}) + "\n")
    proc = subprocess.Popen([str(BIN), "batch", str(db)], stdin=open(infile),
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
    acked = []
    for line in proc.stdout:
        obj = json.loads(line)
        acked.append(obj["id"])
        if len(acked) == 10:
            proc.kill()
            break
    proc.wait(timeout=10)
    assert len(acked) == 10
    rc, out, err = verify_rc(db)
    assert rc == 0, (rc, out, err)
    for rid in acked:
        p = run("get", db, rid, check=False)
        assert p.returncode == 0, (rid, p.stderr)
        assert json.loads(p.stdout)["doc"]["v"] == "x" * 200
    # the log still accepts a new write after the kill
    p = run("put", db, "after", "--stdin", "--type", "text", stdin="ok")
    assert p.returncode == 0, p.stderr
    rc2, _, err2 = verify_rc(db)
    assert rc2 == 0, err2


def _limit_fsize(nbytes):
    def apply():
        resource.setrlimit(resource.RLIMIT_FSIZE, (nbytes, nbytes))
    return apply


def test_disk_full_write_is_detected_as_corrupt_not_silently_read(tmp_path):
    db = init_db(tmp_path)
    big = tmp_path / "big.txt"
    big.write_text("y" * 100000)
    proc = subprocess.run([str(BIN), "put", str(db), "big", "--stdin", "--type", "text"],
                          stdin=open(big), capture_output=True, text=True,
                          preexec_fn=_limit_fsize(16 * 1024), timeout=30)
    assert proc.returncode != 0
    rc, out, err = verify_rc(db)
    assert rc == 4, (rc, out, err)
    assert "ERR_CORRUPT" in err
    # reading the damaged document fails closed rather than returning partial data
    p = run("get", db, "big", check=False)
    assert p.returncode != 0


def test_garbage_appended_to_log_is_ignored_by_reads(tmp_path):
    db = init_db(tmp_path)
    run("put", db, "a", "--stdin", "--type", "text", stdin="hello")
    run("put", db, "b", "--stdin", "--type", "text", stdin="world")
    with open(db, "ab") as f:
        f.write(b"GARBAGE-NOT-A-RECORD")
    rc, out, err = verify_rc(db)
    assert rc == 0, (rc, out, err)
    for key, val in (("a", "hello"), ("b", "world")):
        p = run("get", db, key)
        assert json.loads(p.stdout)["text"] == val


def test_file_truncated_at_many_offsets_never_crashes(tmp_path):
    src = init_db(tmp_path, "src")
    run("put", src, "a", "--stdin", "--type", "text", stdin="first")
    run("put", src, "b", "--stdin", "--type", "text", stdin="second")
    data = open(src, "rb").read()
    cuts = sorted(set([0, 4, 8, 12, 20, 40, len(data) // 3, len(data) // 2,
                       len(data) - 20, len(data) - 10, len(data) - 1]))
    for i, cut in enumerate(cuts):
        p = tmp_path / ("t%d" % i)
        p.write_bytes(data[:cut])
        rc, out, err = verify_rc(p)
        assert rc in (0, 4), (cut, rc, out, err)
        g = run("get", p, "a", check=False)
        assert g.returncode in (0, 3, 4), (cut, g.returncode, g.stderr)
        if g.returncode == 0:
            assert json.loads(g.stdout)["text"] == "first"
        # the file never makes a later command crash the process
        assert g.returncode < 128
