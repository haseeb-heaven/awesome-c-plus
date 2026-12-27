"""Corruption handling and disk-exhaustion tests for csqlite.

These complement test_transactions.py / test_concurrency.py: they damage the
database file in deterministic ways and simulate a full disk with RLIMIT_FSIZE,
asserting the binary reports an error instead of crashing and that the
on-disk database stays usable afterwards.
"""
import os
import random
import resource
import shutil
import subprocess

from helpers import BIN, ensure_built, make_db, run, scalar


def _seed(tmp_path):
    db = make_db(tmp_path)
    sql = "CREATE TABLE t (id INTEGER PRIMARY KEY, v TEXT);"
    for i in range(20):
        sql += "INSERT INTO t (id, v) VALUES (%d, 'row%d');" % (i, i)
    p = run([db, "-c", sql])
    assert p.returncode == 0, p.stderr
    return db


def test_corrupt_page_header_is_reported_not_aborted(tmp_path):
    db = _seed(tmp_path)
    data = bytearray(open(db, "rb").read())
    # page 1 starts at 4096: byte 2..3 is the cell-count field.  0xffff makes
    # the page claim 65535 cells, which must be rejected instead of walking
    # off the page (previously this aborted the process with SIGABRT).
    assert len(data) >= 4096 * 2
    data[4096 + 2] = 0xFF
    data[4096 + 3] = 0xFF
    open(db, "wb").write(data)
    p = run([db, "-c", "SELECT count(*) FROM t"])
    assert p.returncode == 1, (p.returncode, p.stdout, p.stderr)
    assert p.returncode not in (-6, 134)
    assert "corrupt page 1" in p.stderr, p.stderr


def test_corrupt_page_slot_offsets_rejected(tmp_path):
    db = _seed(tmp_path)
    data = bytearray(open(db, "rb").read())
    # first slot offset sits at page+12; force it outside the page
    data[4096 + 12] = 0xFF
    data[4096 + 13] = 0xFF
    open(db, "wb").write(data)
    p = run([db, "-c", "SELECT * FROM t"])
    assert p.returncode == 1, (p.returncode, p.stderr)
    assert "corrupt page" in p.stderr, p.stderr


def test_bad_header_magic_rejected(tmp_path):
    db = _seed(tmp_path)
    data = bytearray(open(db, "rb").read())
    data[:8] = b"NOTADB!!"
    open(db, "wb").write(data)
    p = run([db, "-c", "SELECT 1"])
    assert p.returncode == 1
    assert "bad header magic" in p.stderr


def test_header_checksum_mismatch_rejected(tmp_path):
    db = _seed(tmp_path)
    data = bytearray(open(db, "rb").read())
    data[16] ^= 0xFF  # catalog root inside the checksummed header region
    open(db, "wb").write(data)
    p = run([db, "-c", "SELECT 1"])
    assert p.returncode == 1
    assert "checksum" in p.stderr.lower()


def test_truncated_database_file_rejected(tmp_path):
    db = _seed(tmp_path)
    with open(db, "r+b") as f:
        f.truncate(200)
    p = run([db, "-c", "SELECT * FROM t"])
    assert p.returncode == 1
    assert "not a multiple of 4096" in p.stderr


def test_empty_file_starts_a_fresh_database(tmp_path):
    db = make_db(tmp_path, "empty.db")
    open(db, "wb").close()
    p = run([db, "-c", "CREATE TABLE t (a INTEGER)", "-c", "INSERT INTO t VALUES (7)"])
    assert p.returncode == 0, p.stderr
    assert scalar(db, "SELECT a FROM t") == "7"
    assert os.path.getsize(db) >= 4096


def test_seeded_page_corruption_never_crashes(tmp_path):
    db = _seed(tmp_path)
    original = open(db, "rb").read()
    rng = random.Random(20261227)
    probe = str(tmp_path / "probe.db")
    for i in range(40):
        data = bytearray(original)
        for _ in range(rng.randint(1, 3)):
            if rng.random() < 0.7:
                pos = rng.randrange(4096, min(len(data), 4096 * 3))
            else:
                pos = rng.randrange(len(data))
            data[pos] = rng.randrange(256)
        open(probe, "wb").write(data)
        p = run([probe, "-c", "SELECT count(*) FROM t"])
        assert p.returncode in (0, 1), "mutation %d crashed with rc=%r: %s" % (i, p.returncode, p.stderr[:200])


def _limit_fsize(limit):
    def apply():
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))
    return apply


def test_disk_full_during_commit_rolls_back_and_leaves_usable_db(tmp_path):
    ensure_built()
    db = make_db(tmp_path)
    p = run([db, "-c", "CREATE TABLE t (a INTEGER, b TEXT)"])
    assert p.returncode == 0, p.stderr
    script = "BEGIN;\n" + "\n".join(
        "INSERT INTO t VALUES (%d, '%s');" % (i, "x" * 100) for i in range(300)
    ) + "\nCOMMIT;\n"
    proc = subprocess.run([BIN, db], input=script, capture_output=True, text=True,
                          preexec_fn=_limit_fsize(8 * 1024), timeout=30)
    # The OS kills the writer (SIGXFSZ) or it reports an I/O error; either way
    # the transaction must not be visible as a torn commit.
    assert proc.returncode != 0
    assert scalar(db, "SELECT count(*) FROM t") == "0"
    assert not os.path.exists(db + "-journal"), "journal must be cleaned up after recovery"
    p = run([db, "-c", "INSERT INTO t VALUES (999, 'after')"])
    assert p.returncode == 0, p.stderr
    assert scalar(db, "SELECT count(*) FROM t") == "1"
    assert scalar(db, "SELECT b FROM t") == "after"
    assert not os.path.exists(db + "-journal")


def test_disk_full_autocommit_keeps_only_prefix_or_clean_error(tmp_path):
    ensure_built()
    db = make_db(tmp_path)
    p = run([db, "-c", "CREATE TABLE t (a INTEGER, b TEXT)"])
    assert p.returncode == 0, p.stderr
    statements = "\n".join("INSERT INTO t VALUES (%d, '%s');" % (i, "y" * 200) for i in range(300))
    proc = subprocess.run([BIN, db], input=statements, capture_output=True, text=True,
                          preexec_fn=_limit_fsize(8 * 1024), timeout=30)
    assert proc.returncode != 0
    # every row that survived must be a complete, integer-keyed committed row
    count = int(scalar(db, "SELECT count(*) FROM t"))
    if count > 0:
        assert scalar(db, "SELECT min(a) FROM t") == "0"
        assert scalar(db, "SELECT max(a) FROM t") == str(count - 1)
    # the database accepts new writes afterwards
    p = run([db, "-c", "INSERT INTO t VALUES (1000, 'tail')"])
    assert p.returncode == 0, p.stderr
    assert scalar(db, "SELECT count(*) FROM t") == str(count + 1)
