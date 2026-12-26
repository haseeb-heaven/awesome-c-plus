"""Shared helpers for the csqlite end-to-end tests."""
import csv
import io
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "csqlite")
BIN = os.path.join(APP, "bin", "csqlite")
FIXTURES = os.path.join(HERE, "fixtures")


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True, cwd=ROOT)


def run(args, stdin=None, check=False, env=None, timeout=60):
    ensure_built()
    e = dict(os.environ)
    if env:
        e.update(env)
    p = subprocess.run([BIN] + list(args), input=stdin, capture_output=True, text=True,
                       env=e, timeout=timeout)
    if check and p.returncode != 0:
        raise AssertionError("csqlite %s failed (%d): %s %s" % (args, p.returncode, p.stdout, p.stderr))
    return p


def run_sql(db_path, *statements, mode="csv", extra=None, check=True):
    args = [db_path]
    for s in statements:
        args += ["-c", s]
    args += ["--mode", mode]
    if extra:
        args += extra
    return run(args, check=check)


def parse_csv(text):
    rows = list(csv.reader(io.StringIO(text)))
    return rows


def query(db_path, sql, extra=None):
    p = run_sql(db_path, sql, mode="csv", extra=extra)
    rows = list(csv.reader(io.StringIO(p.stdout)))
    if not rows:
        return [], []
    return rows[0], rows[1:]


def scalar(db_path, sql):
    _, rows = query(db_path, sql)
    assert len(rows) == 1 and len(rows[0]) == 1, "expected one scalar row, got %r" % (rows,)
    return rows[0][0]


def json_rows(db_path, sql):
    import json
    p = run_sql(db_path, sql, mode="json")
    return json.loads(p.stdout)


def make_db(tmp_path, name="test.db"):
    return str(tmp_path / name)


def fixture_db(tmp_path, name="shop.db"):
    db = make_db(tmp_path, name)
    sql = open(os.path.join(FIXTURES, "shop.sql")).read()
    p = run([db, "-c", sql], check=True)
    assert p.returncode == 0
    return db
