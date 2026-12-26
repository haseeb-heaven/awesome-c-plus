"""Transaction and crash-safety tests for csqlite.

Covers BEGIN/COMMIT/ROLLBACK, statement atomicity, the rollback journal, and
process crashes at two deterministic points of the commit protocol through the
CSQLITE_CRASH_* test seams.  Also kills a real CLI process mid-transaction.
"""
import os
import signal
import subprocess
import time

from helpers import BIN, ensure_built, make_db, query, run, run_sql, scalar


def test_begin_commit_rollback(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER)",
            "INSERT INTO t (v) VALUES (1)")
    p = run([db, "-c", "BEGIN", "-c", "INSERT INTO t (v) VALUES (2)", "-c", "INSERT INTO t (v) VALUES (3)"])
    assert p.returncode == 0, p.stderr
    # The CLI process ended without COMMIT: the open transaction is rolled back.
    assert scalar(db, "SELECT count(*) FROM t") == "1"
    p = run([db, "-c", "BEGIN", "-c", "INSERT INTO t (v) VALUES (2)", "-c", "COMMIT"])
    assert p.returncode == 0, p.stderr
    assert scalar(db, "SELECT count(*) FROM t") == "2"
    p = run([db, "-c", "BEGIN", "-c", "DELETE FROM t", "-c", "ROLLBACK"])
    assert p.returncode == 0, p.stderr
    assert scalar(db, "SELECT count(*) FROM t") == "2"
    assert not os.path.exists(db + "-journal")


def test_transaction_errors(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (a INTEGER)")
    p = run([db, "-c", "BEGIN", "-c", "BEGIN"])
    assert p.returncode == 1
    assert "within a transaction" in p.stderr
    p = run([db, "-c", "COMMIT"])
    assert p.returncode == 1
    assert "no transaction is active" in p.stderr
    p = run([db, "-c", "ROLLBACK"])
    assert p.returncode == 1
    assert "no transaction is active" in p.stderr


def test_failed_statement_inside_transaction_rolls_back(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER NOT NULL)",
            "INSERT INTO t (v) VALUES (1)")
    p = run([db, "-c", "BEGIN", "-c", "INSERT INTO t (v) VALUES (2)",
             "-c", "INSERT INTO t (v) VALUES (NULL)", "-c", "COMMIT"])
    assert p.returncode == 1
    assert "NOT NULL" in p.stderr
    assert scalar(db, "SELECT count(*) FROM t") == "1"
    # the connection is usable again after the rollback
    run_sql(db, "INSERT INTO t (v) VALUES (5)")
    assert scalar(db, "SELECT count(*) FROM t") == "2"


def test_ddl_inside_transaction_rolls_back(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (a INTEGER)")
    p = run([db, "-c", "BEGIN", "-c", "CREATE TABLE temp_t (x INTEGER)",
             "-c", "INSERT INTO temp_t (x) VALUES (1)", "-c", "ROLLBACK"])
    assert p.returncode == 0, p.stderr
    p = run_sql(db, "SELECT * FROM temp_t", check=False)
    assert p.returncode == 1 and "no such table" in p.stderr
    p = run([db, "-c", ".tables"])
    assert p.stdout.split() == ["t"]


def test_large_transaction_commits_and_reopens(tmp_path):
    db = make_db(tmp_path)
    lines = ["BEGIN;", "CREATE TABLE big (id INTEGER PRIMARY KEY, v TEXT, n INTEGER);"]
    for i in range(1, 401):
        lines.append("INSERT INTO big (v, n) VALUES ('row-%03d', %d);" % (i, i * 7))
    lines.append("COMMIT;")
    script = "\n".join(lines)
    p = run([db], stdin=script)
    assert p.returncode == 0, p.stderr
    assert scalar(db, "SELECT count(*) FROM big") == "400"
    assert scalar(db, "SELECT sum(n) FROM big") == str(sum(i * 7 for i in range(1, 401)))
    assert scalar(db, "SELECT v FROM big WHERE id = 250") == "row-250"
    assert not os.path.exists(db + "-journal")


def test_crash_after_journal_rolls_back(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v TEXT)", "INSERT INTO t (v) VALUES ('base')")
    p = run([db, "-c", "INSERT INTO t (v) VALUES ('lost')"], env={"CSQLITE_CRASH_AFTER_JOURNAL": "1"})
    assert p.returncode == 77
    assert os.path.exists(db + "-journal")
    # Opening the database recovers the journal and sees the pre-transaction state.
    assert scalar(db, "SELECT count(*) FROM t") == "1"
    assert scalar(db, "SELECT v FROM t WHERE id = 1") == "base"
    assert not os.path.exists(db + "-journal")
    # Normal writes work again after recovery.
    run_sql(db, "INSERT INTO t (v) VALUES ('after')")
    assert scalar(db, "SELECT count(*) FROM t") == "2"


def test_crash_mid_write_rolls_back(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v TEXT)",
            "INSERT INTO t (v) VALUES ('base'), ('keep')")
    p = run([db, "-c", "INSERT INTO t (v) VALUES ('lost1'), ('lost2')"], env={"CSQLITE_CRASH_MID_WRITE": "1"})
    assert p.returncode == 78
    assert os.path.exists(db + "-journal")
    assert scalar(db, "SELECT count(*) FROM t") == "2"
    _, r = query(db, "SELECT id, v FROM t ORDER BY id")
    assert r == [["1", "base"], ["2", "keep"]]
    assert not os.path.exists(db + "-journal")


def test_readonly_open_refuses_hot_journal(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (a INTEGER)", "INSERT INTO t (a) VALUES (1)")
    p = run([db, "-c", "INSERT INTO t (a) VALUES (2)"], env={"CSQLITE_CRASH_AFTER_JOURNAL": "1"})
    assert p.returncode == 77
    assert os.path.exists(db + "-journal")
    p = run([db, "--readonly", "-c", "SELECT * FROM t"])
    assert p.returncode == 1
    assert "hot journal" in p.stderr
    # a read-write open recovers and then readonly reads work
    assert scalar(db, "SELECT count(*) FROM t") == "1"
    p = run([db, "--readonly", "-c", "SELECT count(*) FROM t", "--mode", "csv"])
    assert p.returncode == 0


def test_kill_mid_transaction_leaves_database_intact(tmp_path):
    ensure_built()
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v TEXT)", "INSERT INTO t (v) VALUES ('stable')")
    script = tmp_path / "long.sql"
    with open(script, "w") as f:
        f.write("CREATE TABLE IF NOT EXISTS t (id INTEGER PRIMARY KEY, v TEXT);\nBEGIN;\n")
        for i in range(6000):
            f.write("INSERT INTO t (v) VALUES ('pending-%d');\n" % i)
        # no COMMIT on purpose: the transaction stays open until the process dies
    proc = subprocess.Popen([BIN, db, "-f", str(script)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.05)
    if proc.poll() is None:
        proc.send_signal(signal.SIGKILL)
    proc.wait(timeout=30)
    # Either the kill landed mid-transaction or the shell exited and rolled
    # back; in both cases the database holds exactly the committed row.
    assert scalar(db, "SELECT count(*) FROM t") == "1"
    assert scalar(db, "SELECT v FROM t WHERE id = 1") == "stable"
    assert not os.path.exists(db + "-journal")
    run_sql(db, "INSERT INTO t (v) VALUES ('post-crash')")
    assert scalar(db, "SELECT count(*) FROM t") == "2"


def test_journal_is_removed_after_each_commit(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (a INTEGER)")
    for i in range(5):
        run_sql(db, "INSERT INTO t (a) VALUES (%d)" % i)
        assert not os.path.exists(db + "-journal")
    assert scalar(db, "SELECT count(*) FROM t") == "5"


def test_database_header_stays_valid_after_recovery(tmp_path):
    db = make_db(tmp_path)
    run_sql(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER)", "INSERT INTO t (v) VALUES (1)")
    run([db, "-c", "UPDATE t SET v = 99"], env={"CSQLITE_CRASH_MID_WRITE": "1"})
    assert scalar(db, "SELECT v FROM t WHERE id = 1") == "1"
    p = run([db, "-c", ".dbinfo"])
    info = dict(line.split(": ", 1) for line in p.stdout.strip().splitlines())
    assert int(info["page_count"]) * 4096 == os.path.getsize(db)
