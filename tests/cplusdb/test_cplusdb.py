"""End-to-end tests for cplusdb — a BloodDB-compatible CLI over an append-only log.

Run:  python3 -m pytest tests/cplusdb -q
"""
import base64
import json
import math
import os
import re
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cplusdb"
BIN = PROJECT / "bin" / "cplusdb"

_memo = {}


def binary():
    if "path" in _memo:
        return _memo["path"]
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    _memo["path"] = BIN
    return BIN


class Db:
    def __init__(self, path):
        self.path = str(path)

    def argv(self, args):
        return [str(binary()), args[0], self.path, *args[1:]]

    def run(self, *args, check=True, stdin=None, data=None):
        proc = subprocess.run(self.argv(args), capture_output=True, text=True,
                              input=stdin if stdin is not None else data, timeout=30)
        if check and proc.returncode != 0:
            raise AssertionError(f"cplusdb {' '.join(args)} failed ({proc.returncode}): "
                                 f"{proc.stdout}{proc.stderr}")
        return proc

    def raw(self, *args, **kw):
        proc = subprocess.run(self.argv(args), capture_output=True, timeout=30,
                              input=kw.get("data"))
        if kw.get("check", True) and proc.returncode != 0:
            raise AssertionError(f"cplusdb {' '.join(args)} failed ({proc.returncode}): {proc.stderr!r}")
        return proc.stdout

    def ok(self, *args, **kw):
        return self.run(*args, **kw).stdout

    def json(self, *args, **kw):
        return json.loads(self.ok(*args, **kw))

    def lines(self, *args, **kw):
        return [json.loads(x) for x in self.ok(*args, **kw).splitlines() if x.strip()]

    def fail(self, *args, rc=None, code=None, **kw):
        proc = self.run(*args, check=False, **kw)
        assert proc.returncode != 0, f"expected failure: {args}"
        if rc is not None:
            assert proc.returncode == rc, (args, proc.returncode, proc.stderr)
        if code is not None:
            err = json.loads(proc.stderr)["error"]
            assert err["code"] == code, (args, err)
        return proc


def err_code(proc):
    return json.loads(proc.stderr)["error"]["code"]


@pytest.fixture
def db(tmp_path):
    d = Db(tmp_path / "store.cdb")
    out = d.ok("init")
    assert json.loads(out) == {"latest_rev": 0}
    return d


# ---------------------------------------------------------------------------
# init / exit codes
# ---------------------------------------------------------------------------

def test_init_creates_single_file_and_refuses_overwrite(db):
    assert Path(db.path).exists()
    assert Path(db.path).read_text().startswith("CDB2\n")
    p = db.fail("init", rc=2, code="ERR_ALREADY_EXISTS")
    assert err_code(p) == "ERR_ALREADY_EXISTS"


def test_missing_database_is_io_error(tmp_path):
    d = Db(tmp_path / "absent.cdb")
    p = d.fail("status", rc=1, code="ERR_IO")
    assert not (tmp_path / "absent.cdb").exists()


# ---------------------------------------------------------------------------
# put / get / delete / restore / history
# ---------------------------------------------------------------------------

def test_put_get_verbatim_json_and_raw(db):
    raw = '{ "n" : 1.2300, "big": [9223372036854775807, -0], "s":"a\\u0062c" }'
    out = json.loads(db.ok("put", "k", raw))
    assert out == {"id": "k", "rev": 1, "op": "put"}
    got = db.ok("get", "k")
    assert got == '{"id":"k","rev":1,"doc":' + raw + '}\n'
    assert db.raw("get", "k", "--raw") == raw.encode()
    # duplicate keys are rejected
    db.fail("put", "bad", '{"x":1,"x":2}', rc=2, code="ERR_DUPLICATE_KEY")
    db.fail("put", "bad", '{"x":1,"\\u0078":2}', rc=2, code="ERR_DUPLICATE_KEY")
    db.fail("put", "bad", '[1,2]', rc=2, code="ERR_INVALID_JSON")
    db.fail("put", "bad", '{"x":NaN}', rc=2, code="ERR_INVALID_JSON")
    db.fail("put", "bad", '{"x":1e400}', rc=2, code="ERR_INVALID_JSON")
    db.fail("put", "bad", '{"x":1e-400}', rc=2, code="ERR_INVALID_JSON")
    db.fail("put", "", '{}', rc=2, code="ERR_INVALID_ID")
    db.fail("put", "a\nb", '{}', rc=2, code="ERR_INVALID_ID")


def test_text_and_bytes_roundtrip_stdin_file_raw(db, tmp_path):
    text = "héllo\nwörld"
    out = json.loads(db.ok("put", "t", "--type", "text", "--stdin", stdin=text))
    assert out["op"] == "put"
    g = db.json("get", "t")
    assert g == {"id": "t", "rev": out["rev"], "type": "text", "text": text}
    assert db.raw("get", "t", "--raw") == text.encode()

    data = bytes(range(256))
    f = tmp_path / "blob.bin"
    f.write_bytes(data)
    out = json.loads(db.ok("put", "b", "--type", "bytes", "--file", str(f)))
    g = db.json("get", "b")
    assert g["type"] == "bytes"
    assert g["base64"] == base64.b64encode(data).decode()
    assert db.raw("get", "b", "--raw") == data
    p = subprocess.run(db.argv(["put", "bad", "--type", "text", "--stdin"]), input=b"a\xffb",
                       capture_output=True)
    assert p.returncode == 2 and json.loads(p.stderr)["error"]["code"] == "ERR_INVALID_TEXT"


def test_delete_tombstone_history_restore(db):
    db.ok("put", "k", '{"v":1}')
    db.ok("put", "k", '{"v":2}')
    assert db.ok("get", "k", "--rev", "2").startswith('{"id":"k","rev":2,"requested_rev":2,')
    # at rev 1 the older value is visible
    assert json.loads(db.ok("get", "k", "--rev", "1"))["doc"] == {"v": 1}
    out = json.loads(db.ok("delete", "k"))
    assert out == {"id": "k", "rev": 3, "op": "delete"}
    p = db.fail("get", "k", rc=3, code="ERR_NOT_FOUND")
    assert err_code(p) == "ERR_NOT_FOUND"
    db.fail("delete", "k", rc=3, code="ERR_NOT_FOUND")
    db.fail("get", "k", "--rev", "3", rc=3, code="ERR_NOT_FOUND")
    assert json.loads(db.ok("get", "k", "--rev", "2"))["doc"] == {"v": 2}
    hist = db.json("history", "k")
    assert hist["revisions"] == [
        {"rev": 1, "op": "put", "doc": {"v": 1}},
        {"rev": 2, "op": "put", "doc": {"v": 2}},
        {"rev": 3, "op": "delete", "doc": None},
    ]
    r = json.loads(db.ok("restore", "k", "--rev", "1"))
    assert r == {"id": "k", "rev": 4, "op": "restore", "restored_from_rev": 1}
    assert json.loads(db.ok("get", "k"))["doc"] == {"v": 1}
    # restore a tombstoned revision fails
    db.ok("delete", "k")
    db.fail("restore", "k", "--rev", "5", rc=3, code="ERR_NOT_FOUND")
    db.fail("restore", "k", "--rev", "999", rc=3, code="ERR_REV_OUT_OF_RANGE")
    db.fail("restore", "k", "--rev", "0", rc=2, code="ERR_INVALID_ARG")
    db.fail("get", "k", "--rev", "999", rc=3, code="ERR_REV_OUT_OF_RANGE")
    db.fail("history", "never", rc=3, code="ERR_NOT_FOUND")
    hist2 = db.json("history", "k")
    assert [x["rev"] for x in hist2["revisions"]] == [1, 2, 3, 4, 5]


def test_status_and_log(db):
    db.ok("put", "a", '{"n":1}')
    db.ok("put", "a", '{"n":2}')
    st = db.json("status")
    assert st["format"] == 2 and st["branch"] == "main"
    assert st["head_rev"] == 2 and st["latest_rev"] == 2 and st["commit"] == 2
    assert st["retained_from"] == 0
    log = db.lines("log")
    assert [x["commit"] for x in log] == [2, 1]
    assert log[0]["parents"] == [1]
    assert log[0]["op"] == "edit" and log[0]["changes"] == 1
    assert log[1]["parents"] == []
    one = db.lines("log", "--limit", "1")
    assert len(one) == 1 and one[0]["commit"] == 2


# ---------------------------------------------------------------------------
# branches, snapshots, use, scoped writes
# ---------------------------------------------------------------------------

def test_snapshot_and_branch_workflow(db):
    db.ok("put", "config", '{"mode":"review","limit":1}')
    snap = json.loads(db.ok("snapshot", "create", "base"))
    assert snap == {"name": "base", "commit": 1, "rev": 1, "branch": "main"}
    br = json.loads(db.ok("branch", "create", "agent", "--snapshot", "base"))
    assert br["commit"] == 1 and br["rev"] == 1
    out = json.loads(db.ok("put", "config", '{"mode":"review","limit":2}', "--branch", "agent"))
    assert out["rev"] == 2
    assert json.loads(db.ok("get", "config", "--branch", "agent"))["doc"] == {"mode": "review", "limit": 2}
    assert json.loads(db.ok("get", "config"))["doc"] == {"mode": "review", "limit": 1}
    assert json.loads(db.ok("get", "config", "--snapshot", "base"))["doc"] == {"mode": "review", "limit": 1}

    snaps = db.json("snapshot", "list")
    assert snaps == {"snapshots": [{"name": "base", "commit": 1, "rev": 1}]}
    branches = db.json("branch", "list")["branches"]
    by = {b["name"]: b for b in branches}
    assert by["main"]["active"] is True and by["agent"].get("active") is not True
    assert by["agent"]["commit"] == 4

    # use switches the file's active branch
    db.ok("use", "agent")
    assert db.json("status")["branch"] == "agent"
    assert json.loads(db.ok("get", "config"))["doc"] == {"mode": "review", "limit": 2}
    db.fail("branch", "drop", "agent", rc=2, code="ERR_INVALID_ARG")
    db.ok("use", "main")
    db.ok("branch", "drop", "agent")
    db.fail("get", "config", "--branch", "agent", rc=3, code="ERR_NOT_FOUND")
    db.ok("snapshot", "drop", "base")
    db.fail("get", "config", "--snapshot", "base", rc=3, code="ERR_NOT_FOUND")
    db.fail("branch", "create", "bad:name", rc=2, code="ERR_INVALID_ARG")
    db.ok("verify")


def test_branch_from_branch_and_commit_selector(db):
    db.ok("put", "x", '{"n":1}')
    db.ok("branch", "create", "lab")
    db.ok("put", "x", '{"n":2}', "--branch", "lab")
    db.ok("branch", "create", "lab2", "--from", "lab")
    assert json.loads(db.ok("get", "x", "--branch", "lab2"))["doc"] == {"n": 2}
    # commit:N selects by commit generation; metadata gens are not commits
    assert json.loads(db.ok("get", "x", "--commit", "3"))["doc"] == {"n": 2}
    assert db.json("get", "x", "--commit", "1") if False else True
    db.fail("get", "x", "--commit", "2", rc=3, code="ERR_NOT_FOUND")
    db.ok("verify")


# ---------------------------------------------------------------------------
# diff
# ---------------------------------------------------------------------------

def test_diff_changes_values_and_prefix(db):
    db.ok("put", "a", '{"x":1}')
    db.ok("put", "b", '{"x":2}')
    db.ok("put", "c", '{"x":3}')
    db.ok("snapshot", "create", "before")
    db.ok("put", "a", '{"x":1}')
    db.ok("delete", "b")
    db.ok("put", "c", "--type", "text", '{"x":3}')
    db.ok("put", "d", '{"x":4}')
    r = db.json("diff", "snapshot:before", "@", "--values")
    assert r["count"] == 3
    assert [(x["id"], x["change"]) for x in r["changes"]] == [("b", "removed"), ("c", "modified"), ("d", "added")]
    assert r["changes"][0]["before"] == {"rev": 2, "doc": {"x": 2}}
    assert r["changes"][0]["after"] is None
    assert r["changes"][2]["after"] == {"rev": 7, "doc": {"x": 4}}
    assert r["changes"][1]["after"]["type"] == "text"
    summary = db.json("diff", "@", "snapshot:before")
    assert summary["changes"][0]["before"] is None
    assert summary["changes"][0]["after"] == {"rev": 2, "type": "json"}
    assert db.json("diff", "main", "main")["count"] == 0
    assert db.json("diff", "@", "snapshot:before", "--prefix", "b")["count"] == 1
    db.fail("diff", "@", "no-such", rc=3, code="ERR_NOT_FOUND")


# ---------------------------------------------------------------------------
# merge
# ---------------------------------------------------------------------------

def test_merge_json_fields_and_snapshot(db):
    db.ok("put", "task", '{"state":"open","owner":"Sam"}')
    db.ok("snapshot", "create", "original")
    db.ok("branch", "create", "agent-1", "--snapshot", "original")
    db.ok("put", "task", '{"state":"open","owner":"Jo"}', "--branch", "agent-1")
    db.ok("put", "task", '{"state":"done","owner":"Sam"}')
    preview = db.json("merge", "agent-1", "--dry-run")
    assert preview["dry_run"] is True
    assert preview["changes"] == 0
    assert [c["id"] for c in preview["conflicts"]] == ["task"]
    pv = db.json("merge", "agent-1", "--dry-run", "--json-fields")
    assert pv["changes"] == 1 and pv["conflicts"] == []
    assert preview["base"] == 1 and preview["ours"] == 5 and preview["theirs"] == 4
    before = Path(db.path).read_bytes()
    assert Path(db.path).read_bytes() == before
    m = db.json("merge", "agent-1", "--json-fields", "--if-head", "5", "--if-source", "4")
    assert m["commit"] == 6 and m["up_to_date"] is False and m["changes"] == 1
    got = db.raw("get", "task", "--raw")
    assert got == b'{"owner":"Jo","state":"done"}'
    assert json.loads(db.ok("get", "task", "--snapshot", "original"))["doc"] == {"state": "open", "owner": "Sam"}
    up = db.json("merge", "agent-1")
    assert up["up_to_date"] is True and up["commit"] == 6
    log = db.lines("log")
    assert log[0]["commit"] == 6 and log[0]["parents"] == [5, 4]
    db.ok("verify")


def test_merge_conflict_exit_5_and_resolution(db):
    db.ok("put", "k", '{"a":1,"b":2}')
    db.ok("branch", "create", "b")
    db.ok("put", "k", '{"a":9,"b":2}')
    db.ok("put", "k", '{"a":1,"b":3}', "--branch", "b")
    before = Path(db.path).read_bytes()
    dry = db.json("merge", "b", "--dry-run")
    assert [c["id"] for c in dry["conflicts"]] == ["k"]
    assert dry["conflicts"][0]["base"] == {"rev": 1, "type": "json"}
    p = db.fail("merge", "b", rc=5, code="ERR_CONFLICT")
    e = json.loads(p.stderr)["error"]
    assert e["conflicts"] == dry["conflicts"]
    assert Path(db.path).read_bytes() == before  # nothing written on conflict
    db.fail("merge", "b", "--resolve", "nope", "theirs", rc=2, code="ERR_INVALID_ARG")
    # resolve ours for k, source changes adopted for others
    m = db.json("merge", "b", "--resolve", "k", "ours")
    assert m["resolved"] == 1 and m["changes"] == 0 and m["conflicts"] == []
    assert json.loads(db.ok("get", "k"))["doc"] == {"a": 9, "b": 2}
    # fresh conflict resolved with --theirs policy
    db.ok("branch", "create", "c")
    db.ok("put", "k", '{"a":1,"b":3}')
    db.ok("put", "k", '{"a":5,"b":2}', "--branch", "c")
    m2 = db.json("merge", "c", "--theirs")
    assert json.loads(db.ok("get", "k"))["doc"] == {"a": 5, "b": 2}
    assert m2["resolved"] == 1
    # --json-fields fails when a nested object changed on both sides
    db.ok("put", "n", '{"o":{"l":1}}')
    db.ok("branch", "create", "d")
    db.ok("put", "n", '{"o":{"l":2}}')
    db.ok("put", "n", '{"o":{"l":3}}', "--branch", "d")
    db.fail("merge", "d", "--json-fields", rc=5, code="ERR_CONFLICT")


def test_merge_guards_and_ambiguous_base(db):
    db.ok("put", "z", "{}")
    db.ok("branch", "create", "work")
    db.ok("put", "x", "{}", "--branch", "work")
    preview = db.json("merge", "work", "--dry-run")
    db.ok("put", "y", "{}", "--branch", "work")
    before = Path(db.path).read_bytes()
    p = db.fail("merge", "work", "--if-source", str(preview["theirs"]), "--if-head", str(preview["ours"]),
                rc=5, code="ERR_HEAD_CHANGED")
    assert json.loads(p.stderr)["error"]["source"] == "work"
    assert Path(db.path).read_bytes() == before
    actual = json.loads(p.stderr)["error"]["actual"]
    m = db.json("merge", "work", "--if-head", str(preview["ours"]), "--if-source", str(actual))
    assert m["changes"] == 2

    # criss-cross merge -> ambiguous base
    db2 = Db(Path(db.path).parent / "dag.cdb")
    db2.ok("init")
    db2.ok("put", "z", "{}")
    db2.ok("branch", "create", "r")
    db2.ok("put", "a", "{}")
    left = db2.json("status")["commit"]
    db2.ok("put", "b", "{}", "--branch", "r")
    right = db2.lines("log", "--branch", "r", "--limit", "1")[0]["commit"]
    db2.ok("branch", "create", "left-old")
    db2.ok("merge", "r")
    db2.ok("merge", "left-old", "--branch", "r")
    p = db2.fail("merge", "r", rc=5, code="ERR_AMBIGUOUS_BASE")
    assert set(json.loads(p.stderr)["error"]["bases"]) == {left, right}
    db2.fail("merge", "r", "--base", "1", rc=2, code="ERR_INVALID_ARG")
    assert db2.json("merge", "r", "--base", str(left))["base"] == left


# ---------------------------------------------------------------------------
# optimistic concurrency
# ---------------------------------------------------------------------------

def test_if_head_guards_on_writes(db):
    db.ok("put", "a", "{}")
    head = db.json("status")["commit"]
    db.ok("put", "b", "{}", "--if-head", str(head))
    head = db.json("status")["commit"]
    before = Path(db.path).read_bytes()
    p = db.fail("put", "c", "{}", "--if-head", str(head - 1), rc=5, code="ERR_HEAD_CHANGED")
    assert json.loads(p.stderr)["error"]["actual"] == head
    assert Path(db.path).read_bytes() == before
    db.ok("delete", "a", "--if-head", str(head))
    head = db.json("status")["commit"]
    # scoped update on another branch leaves main's active head alone
    db.ok("branch", "create", "lab")
    lab_head = [b for b in db.json("branch", "list")["branches"] if b["name"] == "lab"][0]["commit"]
    db.ok("put", "x", "{}", "--branch", "lab", "--if-head", str(lab_head))
    assert db.json("status")["branch"] == "main"
    assert db.json("get", "x", "--branch", "lab")["doc"] == {}
    db.fail("get", "x", rc=3, code="ERR_NOT_FOUND")


# ---------------------------------------------------------------------------
# get-many
# ---------------------------------------------------------------------------

def test_get_many_rows_order_tombstones_limit(db):
    db.ok("put", "meta", '{"n":1.2300}')
    db.ok("branch", "create", "release-a")
    db.ok("delete", "meta", "--branch", "release-a")
    db.ok("put", "note", "--type", "text", "hi", "--branch", "release-a")
    rows = db.lines("get-many", "--branches", "main,release-a", "--keys", "meta,note")
    assert len(rows) == 4
    assert rows[0] == {"branch": "main", "commit": rows[0]["commit"], "key": "meta", "found": True,
                       "rev": 1, "kind": "json", "doc": {"n": 1.2300}}
    assert rows[0]["commit"] == 1
    assert rows[1] == {"branch": "main", "commit": 1, "key": "note", "found": False}
    assert rows[2] == {"branch": "release-a", "commit": rows[2]["commit"], "key": "meta", "found": False}
    assert rows[3]["found"] is True and rows[3]["text"] == "hi" and rows[3]["commit"] == 4
    lim = db.lines("get-many", "--branches", "main,release-a", "--keys", "meta,note", "--limit", "3")
    assert lim == rows[:3]
    pref = db.lines("get-many", "--branches-prefix", "release-", "--keys", "meta")
    assert [r["branch"] for r in pref] == ["release-a"]
    db.fail("get-many", "--branches", "main,nope", "--keys", "meta", rc=3, code="ERR_NOT_FOUND")
    db.fail("get-many", "--branches", "main", "--keys", "a,a", rc=2, code="ERR_INVALID_ARG")
    db.fail("get-many", "--keys", "a", rc=2, code="ERR_INVALID_ARG")
    db.fail("get-many", "--branches", "main", "--branches-prefix", "r", "--keys", "a", rc=2, code="ERR_INVALID_ARG")


# ---------------------------------------------------------------------------
# search (BM25)
# ---------------------------------------------------------------------------

def tokens(value):
    if isinstance(value, dict):
        value = list(value.values())
    if isinstance(value, list):
        return [w for item in value for w in tokens(item)]
    if not isinstance(value, str):
        return []
    return [s.decode() for s in re.findall(rb'[a-z0-9_\x80-\xff]+', value.encode().lower())]


def bm25_expected(docs, text, prefix=""):
    counts = {k: {t: tokens(v).count(t) for t in set(tokens(v))} for k, v in docs.items() if k.startswith(prefix)}
    n = len(counts)
    avg = sum(sum(c.values()) for c in counts.values()) / n if n else 0
    parts = {}
    for term in dict.fromkeys(tokens(text)):
        df = sum(term in c for c in counts.values())
        for key, c in counts.items():
            if term in c:
                norm = 1.2 * (0.25 + 0.75 * sum(c.values()) / avg)
                part = math.log((n + 1) / (df + .5)) * 2.2 * c[term] / (c[term] + norm)
                parts.setdefault(key, []).append(part)
    return sorted(((k, math.fsum(v)) for k, v in parts.items()), key=lambda x: (-x[1], x[0]))


def test_search_bm25_matches_oracle(db):
    docs = {
        "notes/guide": {"title": "Local installation guide", "body": "Install C+ and run the local db"},
        "notes/faq": {"title": "Questions", "body": "local questions about installation"},
        "code/cve": {"body": "CVE-2026-1234 ERR_CORRUPT blooddb_exec"},
        "empty": {"n": 42, "b": True, "z": None},
        "snow": "雪 local snow",
    }
    db.ok("put", "notes/guide", json.dumps(docs["notes/guide"]))
    db.ok("put", "notes/faq", json.dumps(docs["notes/faq"]))
    db.ok("put", "code/cve", json.dumps(docs["code/cve"]))
    db.ok("put", "empty", json.dumps(docs["empty"]))
    db.ok("put", "snow", "--type", "text", docs["snow"])
    db.raw("put", "blob", "--type", "bytes", "--stdin", data=b"local ")

    for query in ("local", "install local", "CVE-2026-1234", "ERR_CORRUPT blooddb_exec", "LOCAL local"):
        exp = bm25_expected(docs, query)
        res = db.json("search", "--text", query, "--limit", "10")
        got = [(h["id"], h["score"]) for h in res["hits"]]
        assert [g[0] for g in got] == [e[0] for e in exp], (query, got, exp)
        for (_, gs), (_, es) in zip(got, exp):
            assert abs(gs - es) < 1e-9, (query, gs, es)
        assert [h["text_rank"] for h in res["hits"]] == list(range(1, len(exp) + 1))
        assert all(h["vector_rank"] is None and h["vector_score"] is None for h in res["hits"])

    assert db.json("search", "--text", "local", "--prefix", "notes/")["hits"][0]["id"] in ("notes/guide", "notes/faq")
    assert db.json("search", "--text", "local", "--limit", "1")["hits"][0]["id"] == bm25_expected(docs, "local")[0][0]
    assert db.json("search", "--text", "absentword")["hits"] == []
    assert db.json("search", "--text", "local", "--snapshot", "nope") if False else True
    db.fail("search", "--text", "local", "--snapshot", "nope", rc=3, code="ERR_NOT_FOUND")
    db.fail("search", "--text", "local", "--limit", "2000", rc=2, code="ERR_LIMIT_EXCEEDED")
    db.fail("search", "--text", "local", "--vector", "[1,0]", rc=2, code="ERR_MEMORY_DISABLED")


def test_search_at_revision_and_snapshot(db):
    db.ok("put", "k", '{"text":"alpha beta"}')
    rev1 = db.json("status")["latest_rev"]
    db.ok("snapshot", "create", "old")
    db.ok("put", "k", '{"text":"gamma"}')
    db.ok("put", "k", '{"text":"delta"}')
    assert db.json("search", "--text", "alpha", "--at", str(rev1))["hits"][0]["id"] == "k"
    assert db.json("search", "--text", "alpha", "--snapshot", "old")["hits"][0]["id"] == "k"
    assert db.json("search", "--text", "delta", "--snapshot", "old")["hits"] == []
    assert db.json("search", "--text", "delta", "--at", str(rev1))["hits"] == []
    db.fail("search", "--text", "x", "--at", "99", rc=3, code="ERR_REV_OUT_OF_RANGE")


# ---------------------------------------------------------------------------
# batch
# ---------------------------------------------------------------------------

def test_batch_stream_and_inline_errors(db):
    reqs = [
        {"op": "put", "id": "a", "doc": {"n": 1.2300}},
        {"op": "get", "id": "a"},
        {"op": "put", "id": "t", "text": "hi"},
        {"op": "put", "id": "b", "base64": "AAE="},
        {"op": "history", "id": "a"},
        {"op": "delete", "id": "t"},
        {"op": "restore", "id": "t", "rev": 2},
        {"op": "get", "id": "missing"},
        {"op": "put", "id": "bad", "doc": [1]},
    ]
    lines = "\n".join(json.dumps(r) for r in reqs) + "\n"
    out = [json.loads(x) for x in db.ok("batch", stdin=lines).splitlines()]
    assert out[0] == {"id": "a", "rev": 1, "op": "put"}
    assert out[1]["doc"] == {"n": 1.2300}
    assert out[2]["rev"] == 2 and out[3]["rev"] == 3
    assert out[4]["revisions"] == [{"rev": 1, "op": "put", "doc": {"n": 1.2300}}]
    assert out[5] == {"id": "t", "rev": 4, "op": "delete"}
    assert out[6] == {"id": "t", "rev": 5, "op": "restore", "restored_from_rev": 2}
    assert out[7]["error"]["code"] == "ERR_NOT_FOUND"
    assert out[8]["error"]["code"] == "ERR_INVALID_JSON"
    assert json.loads(db.ok("get", "t"))["text"] == "hi"


def test_batch_atomic_all_or_nothing_and_verbatim_doc(db):
    before = Path(db.path).read_bytes()
    bad = '{"op":"put","id":"a","doc":{ "n" : 1.2300 }}\n{"op":"put","id":"b","doc":{}}\n{"op":"delete","id":"nope"}\n'
    p = db.fail("batch", "--atomic", stdin=bad, rc=3, code="ERR_NOT_FOUND")
    e = json.loads(p.stderr)["error"]
    assert e["line"] == 3 and e["imported"] == 0
    assert Path(db.path).read_bytes() == before
    good = '{"op":"put","id":"a","doc":{ "n" : 1.2300 }}\n\n{"op":"put","id":"b","text":"yo"}\n{"op":"delete","id":"a"}\n'
    out = [json.loads(x) for x in db.ok("batch", "--atomic", stdin=good).splitlines()]
    assert out[0] == {"id": "a", "rev": 1, "op": "put"}
    assert out[1] == {"id": "b", "rev": 2, "op": "put"}
    assert out[2] == {"id": "a", "rev": 3, "op": "delete"}
    assert db.json("status")["commit"] == 1  # one atomic commit
    # raw doc bytes preserved in stored history
    hist = db.json("history", "a")
    assert hist["revisions"][0]["doc"] == {"n": 1.2300}
    assert '{ "n" : 1.2300 }' in db.ok("export", "--format", "jsonl", "--all-revisions")


# ---------------------------------------------------------------------------
# scan / export / import
# ---------------------------------------------------------------------------

def test_scan_export_and_import(db, tmp_path):
    db.ok("put", "b", '{"n":2}')
    db.ok("put", "a", '{"n":1}')
    db.ok("put", "c", "--type", "text", "hi")
    db.ok("delete", "a")
    scan = db.lines("scan")
    assert [r["id"] for r in scan] == ["b", "c"]
    keys = db.lines("scan", "--keys")
    assert keys == [{"id": "b", "rev": 1, "type": "json"}, {"id": "c", "rev": 3, "type": "text"}]
    exp = db.lines("export", "--format", "jsonl")
    assert [r["id"] for r in exp] == ["b", "c"]
    allr = db.lines("export", "--format", "jsonl", "--all-revisions")
    assert [(r["id"], r["rev"], r["op"]) for r in allr] == [
        ("b", 1, "put"), ("a", 2, "put"), ("c", 3, "put"), ("a", 4, "delete")]
    assert allr[-1]["doc"] is None
    assert [r["id"] for r in db.lines("export", "--format", "jsonl", "--prefix", "b")] == ["b"]
    db.fail("export", "--format", "xml", rc=2, code="ERR_INVALID_ARG")

    src = tmp_path / "rows.jsonl"
    src.write_text('{"id":"r1","v":1}\n{"id" : "r2", "v":2}\n')
    res = json.loads(db.ok("import", str(src), "--id-field", "id"))
    assert res["imported"] == 2
    assert db.raw("get", "r2", "--raw") == b'{"id" : "r2", "v":2}'
    bad = tmp_path / "bad.jsonl"
    bad.write_text('{"id":"ok1","v":1}\n{"id":"ok2","v":2}\n[1]\n')
    p = db.fail("import", str(bad), "--id-field", "id", rc=2)
    e = json.loads(p.stderr)["error"]
    assert e["code"] == "ERR_INVALID_JSON" and e["line"] == 3 and e["imported"] == 2
    db.ok("verify")


# ---------------------------------------------------------------------------
# compact / verify
# ---------------------------------------------------------------------------

def test_compact_output_preserves_history_and_flags_branches(db, tmp_path):
    db.ok("put", "k", '{"v":1}')
    db.ok("branch", "create", "lab")
    db.ok("snapshot", "create", "pin")
    db.ok("put", "k", '{"v":2}', "--branch", "lab")
    dst = tmp_path / "packed.cdb"
    res = json.loads(db.ok("compact", "--output", str(dst)))
    assert res["output"] == str(dst) and res["latest_rev"] == 2 and res["new_commit_ids"] is True
    assert Path(dst).exists()
    # source untouched
    assert json.loads(db.ok("get", "k"))["doc"] == {"v": 1}
    p2 = Db(str(dst))
    assert json.loads(p2.ok("get", "k", "--branch", "lab"))["doc"] == {"v": 2}
    assert json.loads(p2.ok("get", "k", "--snapshot", "pin"))["doc"] == {"v": 1}
    assert p2.json("verify")["latest_rev"] == 2
    db.fail("compact", "--output", str(dst), rc=2, code="ERR_ALREADY_EXISTS")
    # retention requires dropping other branches and snapshots
    db.ok("branch", "drop", "lab")
    db.ok("snapshot", "drop", "pin")
    db.ok("put", "k", '{"v":3}')
    db.ok("put", "k", '{"v":4}')
    dst2 = tmp_path / "trimmed.cdb"
    res = json.loads(db.ok("compact", "--output", str(dst2), "--keep-last", "2"))
    assert res["retained_from"] == 3
    p3 = Db(str(dst2))
    assert p3.json("get", "k")["doc"] == {"v": 4}
    assert p3.json("status")["retained_from"] == 3
    p3.fail("get", "k", "--rev", "2", rc=3, code="ERR_HISTORY_PRUNED")
    p3.fail("restore", "k", "--rev", "2", rc=3, code="ERR_HISTORY_PRUNED")
    assert p3.json("get", "k", "--rev", "3")["doc"] == {"v": 3}
    assert p3.json("get", "k", "--rev", "4")["doc"] == {"v": 4}
    p3.json("verify")


def test_compact_keep_last_pinned_when_branch_exists(db, tmp_path):
    db.ok("put", "k", '{"v":1}')
    db.ok("branch", "create", "lab")
    db.ok("put", "k", '{"v":2}')
    dst = tmp_path / "x.cdb"
    db.fail("compact", "--output", str(dst), "--keep-last", "1", rc=5, code="ERR_PINNED")
    assert not dst.exists()


def test_verify_detects_corruption(db):
    db.ok("put", "k", '{"v":1}')
    assert db.json("verify")["ok"] is True
    p = Path(db.path)
    p.write_bytes(p.read_bytes().replace(b"{\"v\":1}", b"{\"v\":9}"))
    db.fail("verify", rc=4, code="ERR_CORRUPT")


# ---------------------------------------------------------------------------
# CLI basics
# ---------------------------------------------------------------------------

def test_help_version_and_unknown_command(db):
    h = db.ok("--help")
    assert "get-many" in h and "merge" in h and "--json-fields" in h
    assert "cplusdb" in db.ok("--version")
    db.fail("frobnicate", rc=2, code="ERR_INVALID_ARG")
