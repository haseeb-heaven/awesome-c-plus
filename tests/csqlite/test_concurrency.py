"""Concurrent reader/writer tests for csqlite (multi-process, file locks)."""
import subprocess

from helpers import BIN, ensure_built, make_db, run, run_sql, scalar


def test_concurrent_readers_and_writers_keep_counter_exact(tmp_path):
    ensure_built()
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE counter (id INTEGER PRIMARY KEY, v INTEGER)",
            "INSERT INTO counter (v) VALUES (0)")
    writer_args = []
    for _ in range(2):
        args = [BIN, db]
        for _ in range(15):
            args += ["-c", "UPDATE counter SET v = v + 1 WHERE id = 1"]
        writer_args.append(args)
    writers = [subprocess.Popen(a, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) for a in writer_args]
    reader_script = "".join("SELECT v FROM counter;\n" for _ in range(20))
    readers = [subprocess.Popen([BIN, db, "--mode", "csv", "--no-header"], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) for _ in range(4)]
    reader_out = [r.communicate(input=reader_script, timeout=60) for r in readers]
    for r, (out, err) in zip(readers, reader_out):
        assert r.returncode == 0, err
        values = [int(line) for line in out.strip().splitlines()]
        assert len(values) == 20
        assert values == sorted(values), "a reader saw the counter go backwards: %r" % values
        assert all(0 <= v <= 30 for v in values)
    for w in writers:
        out, err = w.communicate(timeout=60)
        assert w.returncode == 0, err
    assert scalar(db, "SELECT v FROM counter WHERE id = 1") == "30"


def test_concurrent_inserts_from_multiple_processes(tmp_path):
    ensure_built()
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, owner INTEGER, label TEXT)",
            "CREATE INDEX idx_owner ON items(owner)")
    procs = []
    for owner in range(3):
        values = ", ".join("(%d, 'p%d-%d')" % (owner, owner, i) for i in range(40))
        sql = "INSERT INTO items (owner, label) VALUES %s" % values
        procs.append(subprocess.Popen([BIN, db, "-c", sql], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True))
    for p in procs:
        out, err = p.communicate(timeout=60)
        assert p.returncode == 0, err
    assert scalar(db, "SELECT count(*) FROM items") == "120"
    assert scalar(db, "SELECT count(DISTINCT id) FROM items") == "120"
    for owner in range(3):
        assert scalar(db, "SELECT count(*) FROM items WHERE owner = %d" % owner) == "40"


def test_readers_see_consistent_snapshot_during_big_commit(tmp_path):
    ensure_built()
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE ledger (id INTEGER PRIMARY KEY, amount INTEGER)",
            "INSERT INTO ledger (amount) VALUES (0)")
    script = tmp_path / "batch.sql"
    with open(script, "w") as f:
        f.write("BEGIN;\n")
        for i in range(200):
            f.write("INSERT INTO ledger (amount) VALUES (%d);\n" % (i + 1))
        f.write("COMMIT;\n")
    writer = subprocess.Popen([BIN, db, "-f", str(script)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    reader_script = "".join("SELECT count(*), sum(amount) FROM ledger;\n" for _ in range(15))
    readers = [subprocess.Popen([BIN, db, "--mode", "csv", "--no-header"], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) for _ in range(3)]
    outs = [r.communicate(input=reader_script, timeout=60) for r in readers]
    for r, (out, err) in zip(readers, outs):
        assert r.returncode == 0, err
        rows = [line.split(",") for line in out.strip().splitlines()]
        assert len(rows) == 15
        for count, total in rows:
            c = int(count)
            # either the batch has not committed (1 row) or it committed (201 rows)
            assert c in (1, 201), "unexpected row count %d" % c
            assert int(total) == (0 if c == 1 else sum(range(1, 201)))
    out, err = writer.communicate(timeout=60)
    assert writer.returncode == 0, err
    assert scalar(db, "SELECT count(*) FROM ledger") == "201"


def test_reader_during_long_write_transaction_does_not_block_forever(tmp_path):
    ensure_built()
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER)", "INSERT INTO t (v) VALUES (1)")
    # A writer that keeps a transaction open and then exits without COMMIT:
    # the lock is released by process exit and the rollback happens.
    script = "BEGIN;\n" + "INSERT INTO t (v) VALUES (2);\n" * 200
    p = run([db, "--mode", "csv"], stdin=script, timeout=60)
    assert p.returncode == 0
    assert scalar(db, "SELECT count(*) FROM t") == "1"
