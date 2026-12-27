"""Disk-exhaustion, WAL-truncation and concurrent-access tests for cleveldb.

Run: python3 -m pytest tests/cleveldb/test_robustness.py -q
"""
import os
import resource
import shutil
import subprocess
import tempfile

import pytest


ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "apps", "cleveldb", "bin", "cleveldb")


def run(args, preexec=None, timeout=60):
    return subprocess.run([BIN] + [str(a) for a in args], capture_output=True,
                          preexec_fn=preexec, timeout=timeout)


def run_text(args, preexec=None):
    p = run(args, preexec=preexec)
    return p.returncode, p.stdout.decode("utf-8", "replace"), p.stderr.decode("utf-8", "replace")


def limit_fsize(nbytes):
    def apply():
        resource.setrlimit(resource.RLIMIT_FSIZE, (nbytes, nbytes))
    return apply


def fresh_db(tmp_path, name="db"):
    db = str(tmp_path / name)
    p = run(["init", db])
    assert p.returncode == 0, p.stderr
    return db


def wal_files(db):
    return [os.path.join(db, f) for f in os.listdir(db) if f.endswith(".log")]


def test_disk_full_new_key_is_not_visible_and_db_stays_valid(tmp_path):
    db = fresh_db(tmp_path)
    assert run(["put", db, "a", "1"]).returncode == 0
    big = "z" * 200000
    p = run(["put", db, "big", big, "--no-flush"], preexec=limit_fsize(16 * 1024))
    assert p.returncode != 0
    rc, out, err = run_text(["get", db, "big"])
    assert rc != 0, "torn value must not be readable"
    assert "not found" in err.lower()
    # the database still takes writes and verifies cleanly
    assert run(["put", db, "b", "2"]).returncode == 0
    v = run(["verify", db])
    assert v.returncode == 0, v.stdout + v.stderr
    assert run(["get", db, "a", "--raw"]).stdout == b"1"
    assert run(["get", db, "b", "--raw"]).stdout == b"2"


def test_disk_full_replacement_keeps_previous_value(tmp_path):
    db = fresh_db(tmp_path)
    assert run(["put", db, "k", "old", "--no-flush"]).returncode == 0
    p = run(["put", db, "k", "z" * 200000, "--no-flush"], preexec=limit_fsize(16 * 1024))
    assert p.returncode != 0
    rc, out, err = run_text(["get", db, "k", "--raw"])
    assert rc == 0, err
    assert out == "old"
    assert run(["put", db, "k2", "small"]).returncode == 0
    assert run(["verify", db]).returncode == 0
    assert run(["get", db, "k", "--raw"]).stdout == b"old"
    assert run(["get", db, "k2", "--raw"]).stdout == b"small"


def test_wal_truncated_at_multiple_offsets_recovers_complete_prefix(tmp_path):
    src = fresh_db(tmp_path, "src")
    for i in range(5):
        assert run(["put", src, "k%d" % i, "v%d" % i, "--no-flush"]).returncode == 0
    wals = wal_files(src)
    assert wals, "expected a WAL file"
    wal_name = os.path.basename(wals[0])
    data = open(wals[0], "rb").read()
    assert len(data) > 32
    cuts = sorted(set([0, 1, 8, 16, 20, 32, 33, len(data) // 2, len(data) - 1, len(data) - 5]))
    for idx, cut in enumerate(cuts):
        work = tmp_path / ("cut%d" % idx)
        shutil.copytree(src, work)
        target = work / wal_name
        target.write_bytes(data[:cut])
        # a read-only open must either succeed or report a missing key, never crash
        rc, out, err = run_text(["get", str(work), "k0", "--raw"])
        assert rc in (0, 3), (cut, rc, err)
        if rc == 3:
            assert "not found" in err.lower()
        else:
            assert out == "v0"
        # scan reports complete records only: survivors form a prefix k0..kN
        scan = run_text(["scan", str(work)])
        assert scan[0] in (0, 3), (cut, scan)
        present = {}
        for line in scan[1].splitlines():
            if "\t" in line:
                k, v = line.split("\t", 1)
                present[k] = v
        for k, v in present.items():
            assert k.startswith("k") and v == "v" + k[1:], (cut, k, v)
        n = len(present)
        assert set(present) == {"k%d" % i for i in range(n)}, (cut, present)
        # a writable open heals the tail; the database remains verifiable
        p = run(["put", str(work), "after%d" % idx, "ok"])
        assert p.returncode == 0, (cut, p.stdout, p.stderr)
        v = run(["verify", str(work)])
        assert v.returncode == 0, (cut, v.stdout, v.stderr)
        assert run(["get", str(work), "after%d" % idx, "--raw"]).stdout == b"ok"
        for i in range(n):
            assert run(["get", str(work), "k%d" % i, "--raw"]).stdout == b"v%d" % i


def test_sequential_read_after_each_write_sees_latest_value(tmp_path):
    db = fresh_db(tmp_path)
    assert run(["put", db, "seed", "0"]).returncode == 0
    for i in range(12):
        p = run(["put", db, "w_%02d" % i, "value-%d" % i])
        assert p.returncode == 0, p.stderr
        assert run(["get", db, "w_%02d" % i, "--raw"]).stdout == b"value-%d" % i
        assert run(["get", db, "seed", "--raw"]).stdout == b"0"
    v = run(["verify", db])
    assert v.returncode == 0, v.stdout + v.stderr
    scan = run(["scan", db, "--raw"])
    assert scan.returncode == 0, scan.stderr
    assert b"seed\t0" in scan.stdout
    for i in range(12):
        assert b"w_%02d\tvalue-%d" % (i, i) in scan.stdout
