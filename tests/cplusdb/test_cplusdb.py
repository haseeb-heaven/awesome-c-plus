"""End-to-end tests for cplusdb — the single-file Git-style database.

Run:  python3 -m pytest tests/cplusdb -q
"""
import os
import re
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "compilers-infra" / "cplusdb"
BIN = PROJECT / "bin" / "cplusdb"

_memo = {}


def binary():
    if "path" in _memo:
        return _memo["path"]
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    _memo["path"] = BIN
    return BIN


class Db:
    def __init__(self, path):
        self.path = str(path)

    def run(self, *args, check=True, stdin=None):
        proc = subprocess.run([str(binary()), self.path, *args], capture_output=True, text=True,
                              input=stdin, timeout=30)
        if check and proc.returncode != 0:
            raise AssertionError(f"cplusdb {' '.join(args)} failed ({proc.returncode}): "
                                 f"{proc.stdout}{proc.stderr}")
        return proc

    def ok(self, *args, **kw):
        return self.run(*args, **kw).stdout

    def fail(self, *args):
        proc = self.run(*args, check=False)
        assert proc.returncode != 0, f"expected failure: {args}"
        return proc


@pytest.fixture
def db(tmp_path):
    d = Db(tmp_path / "store.cdb")
    out = d.ok("init")
    assert "Initialized" in out
    return d


def test_init_creates_single_file(tmp_path):
    d = Db(tmp_path / "s.cdb")
    d.ok("init")
    assert (tmp_path / "s.cdb").exists()
    assert (tmp_path / "s.cdb").read_text().startswith("CDB1\n")
    assert "already exists" in d.fail("init").stderr


def test_missing_database_is_an_error(tmp_path):
    d = Db(tmp_path / "absent.cdb")
    p = d.fail("status")
    assert "does not exist" in p.stderr
    assert not (tmp_path / "absent.cdb").exists()


def test_set_stage_commit_and_show(db):
    out = db.ok("set", "greeting", "hello", "world")
    assert "staged greeting" in out
    assert "new file:  greeting" in db.ok("status")
    out = db.ok("commit", "-m", "first commit")
    assert re.search(r"\[main [0-9a-f]{7}\] first commit", out)
    assert db.ok("show", "HEAD", "greeting") == "hello world\n"
    assert "first commit" in db.ok("show", "HEAD")
    assert "greeting" in db.ok("show", "HEAD")


def test_commit_without_changes_says_clean(db):
    db.ok("set", "a", "1")
    db.ok("commit", "-m", "c1")
    out = db.ok("commit", "-m", "c2")
    assert "nothing to commit" in out
    assert db.ok("log", "--oneline").count("\n") == 1


def test_status_reports_modified_and_deleted(db):
    db.ok("set", "a", "1")
    db.ok("set", "b", "2")
    db.ok("commit", "-m", "c1")
    db.ok("set", "a", "changed")
    db.ok("rm", "b")
    st = db.ok("status")
    assert "modified:  a" in st
    assert "deleted:   b" in st
    assert "2 change(s) staged" in st


def test_unstage(db):
    db.ok("set", "a", "1")
    db.ok("unstage", "a")
    assert "not staged" in db.fail("unstage", "a").stderr
    assert "Nothing staged" in db.ok("status")


def test_binary_and_multiline_values_roundtrip(db):
    payload = "line one\nline two\n\tindented ünïcode\n"
    db.ok("set", "notes", payload)
    db.ok("commit", "-m", "multiline")
    assert db.ok("show", "HEAD", "notes") == payload


def test_set_from_file(db, tmp_path):
    src = tmp_path / "payload.bin"
    src.write_bytes(b"\x00\x01\x02binary\xff\n")
    db.ok("set", "blob", "--from-file", str(src))
    db.ok("commit", "-m", "binary")
    out = subprocess.run([str(binary()), db.path, "show", "HEAD", "blob"], capture_output=True, timeout=30)
    assert out.stdout == b"\x00\x01\x02binary\xff\n"


def test_log_and_all(db):
    db.ok("set", "a", "1")
    db.ok("commit", "-m", "one")
    db.ok("set", "a", "2")
    db.ok("commit", "-m", "two")
    log = db.ok("log", "--oneline")
    lines = log.strip().splitlines()
    assert len(lines) == 2
    assert lines[0].endswith("two") and "(HEAD -> main)" in lines[0]
    assert lines[1].endswith("one")
    full = db.ok("log")
    assert "commit " in full and "Date:" in full and "    two" in full


def test_diff_working_vs_head(db):
    db.ok("set", "config", "alpha\nbeta\ngamma")
    db.ok("commit", "-m", "base")
    db.ok("set", "config", "alpha\nbeta changed\ngamma")
    out = db.ok("diff")
    assert "--- a/config" in out and "+++ b/config" in out
    assert "-beta" in out and "+beta changed" in out
    assert " alpha" in out and " gamma" in out
    assert "no changes" in db.ok("diff", "HEAD") or "--- a/config" in db.ok("diff", "HEAD")


def test_diff_between_commits(db):
    db.ok("set", "k", "v1")
    db.ok("commit", "-m", "c1")
    db.ok("set", "k", "v2")
    db.ok("set", "new", "x")
    db.ok("commit", "-m", "c2")
    first = db.ok("log", "--oneline").strip().splitlines()[1].split()[0]
    out = db.ok("diff", first, "HEAD")
    assert "-v1" in out and "+v2" in out
    assert "new" in out and "+x" in out
    assert "no changes" in db.ok("diff", "HEAD", "HEAD")


def test_branches_and_checkout_isolation(db):
    db.ok("set", "shared", "base")
    db.ok("commit", "-m", "base")
    assert "Created branch feature" in db.ok("branch", "feature")
    assert db.ok("branch").splitlines() == ["* main", "  feature"]
    db.ok("checkout", "feature")
    assert "* feature" in db.ok("branch")
    db.ok("set", "only_feature", "yes")
    db.ok("commit", "-m", "feature work")
    db.ok("checkout", "main")
    assert db.fail("show", "HEAD", "only_feature").returncode != 0
    db.ok("checkout", "feature")
    assert db.ok("show", "HEAD", "only_feature") == "yes\n"
    assert "already exists" in db.fail("branch", "feature").stderr
    assert "no such branch" in db.fail("checkout", "nope").stderr


def test_checkout_refuses_dirty_stage_unless_forced(db):
    db.ok("set", "a", "1")
    db.ok("commit", "-m", "base")
    db.ok("branch", "other")
    db.ok("set", "a", "2")
    p = db.fail("checkout", "other")
    assert "staged changes" in p.stderr
    assert "Switched to branch 'other'" in db.ok("checkout", "other", "--force")


def test_merge_fast_forward(db):
    db.ok("set", "a", "1")
    db.ok("commit", "-m", "base")
    db.ok("branch", "topic")
    db.ok("checkout", "topic")
    db.ok("set", "b", "2")
    db.ok("commit", "-m", "topic commit")
    db.ok("checkout", "main")
    out = db.ok("merge", "topic")
    assert "Fast-forward" in out
    assert db.ok("show", "HEAD", "b") == "2\n"
    assert db.ok("log", "--oneline").strip().splitlines()[0].endswith("topic commit")
    assert "Already up to date" in db.ok("merge", "topic")


def test_merge_three_way_clean(db):
    for k in ("a", "b", "c"):
        db.ok("set", k, f"v-{k}")
    db.ok("commit", "-m", "base")
    db.ok("branch", "feat")
    db.ok("checkout", "feat")
    db.ok("set", "a", "feat-a")
    db.ok("rm", "c")
    db.ok("set", "d", "feat-d")
    db.ok("commit", "-m", "feat changes")
    db.ok("checkout", "main")
    db.ok("set", "b", "main-b")
    db.ok("commit", "-m", "main changes")
    out = db.ok("merge", "feat")
    assert "Merge made by 3-way merge" in out
    assert db.ok("show", "HEAD", "a") == "feat-a\n"
    assert db.ok("show", "HEAD", "b") == "main-b\n"
    assert db.ok("show", "HEAD", "d") == "feat-d\n"
    assert db.fail("show", "HEAD", "c").returncode != 0
    header = db.ok("show", "HEAD")
    assert "Merge:" in header and "Merge branch 'feat' into main" in header
    commits = db.ok("log", "--oneline").strip().splitlines()
    assert len(commits) == 4  # merge, main changes, feat changes, base


def test_merge_conflict_report(db):
    db.ok("set", "greeting", "base value")
    db.ok("set", "untouched", "same")
    db.ok("commit", "-m", "base")
    db.ok("branch", "feature")
    db.ok("checkout", "feature")
    db.ok("set", "greeting", "theirs")
    db.ok("commit", "-m", "feature edit")
    db.ok("checkout", "main")
    db.ok("set", "greeting", "ours")
    db.ok("commit", "-m", "main edit")
    before = db.ok("log", "--oneline")
    p = db.fail("merge", "feature")
    assert "CONFLICT (content): greeting" in p.stdout
    assert "base  : base value" in p.stdout
    assert "ours  : ours" in p.stdout
    assert "theirs: theirs" in p.stdout
    assert "Automatic merge failed" in p.stdout
    assert db.ok("log", "--oneline") == before  # no commit was created
    # resolve manually
    db.ok("set", "greeting", "resolved")
    db.ok("commit", "-m", "resolve")
    assert db.ok("show", "HEAD", "greeting") == "resolved\n"


def test_merge_delete_modify_conflict(db):
    db.ok("set", "k", "v")
    db.ok("commit", "-m", "base")
    db.ok("branch", "del")
    db.ok("checkout", "del")
    db.ok("rm", "k")
    db.ok("commit", "-m", "delete k")
    db.ok("checkout", "main")
    db.ok("set", "k", "v2")
    db.ok("commit", "-m", "modify k")
    p = db.fail("merge", "del")
    assert "CONFLICT (content): k" in p.stdout
    assert "(absent)" in p.stdout


def test_merge_refuses_when_dirty(db):
    db.ok("set", "a", "1")
    db.ok("commit", "-m", "base")
    db.ok("branch", "b2")
    db.ok("set", "a", "dirty")
    assert "staged changes" in db.fail("merge", "b2").stderr


def test_restore(db):
    db.ok("set", "a", "1")
    db.ok("set", "b", "2")
    db.ok("commit", "-m", "base")
    base = db.ok("log", "--oneline").split()[0]
    db.ok("set", "a", "changed")
    db.ok("rm", "b")
    db.ok("commit", "-m", "changed")
    out = db.ok("restore", base)
    assert "Restored 2 record(s)" in out
    assert db.ok("show", "HEAD", "a") == "changed\n"  # restore does not move HEAD
    st = db.ok("status")
    assert "modified:  a" in st and "new file:  b" in st
    db.ok("commit", "-m", "restored")
    assert db.ok("show", "HEAD", "a") == "1\n"
    assert db.ok("show", "HEAD", "b") == "2\n"


def test_restore_single_key(db):
    db.ok("set", "a", "1")
    db.ok("set", "b", "2")
    db.ok("commit", "-m", "base")
    base = db.ok("log", "--oneline").split()[0]
    db.ok("set", "a", "x")
    db.ok("set", "b", "y")
    db.ok("commit", "-m", "edit")
    db.ok("restore", base, "a")
    st = db.ok("status")
    assert "modified:  a" in st and "b" not in st.replace("On branch", "")


def test_branch_delete(db):
    db.ok("set", "a", "1")
    db.ok("commit", "-m", "base")
    db.ok("branch", "temp")
    assert "cannot delete the checked-out branch" in db.fail("branch", "-d", "main").stderr
    assert "Deleted branch temp" in db.ok("branch", "-d", "temp")
    assert db.ok("branch").strip() == "* main"


def test_compact_keeps_state_and_shrinks(db):
    db.ok("set", "a", "one")
    db.ok("commit", "-m", "c1")
    for i in range(5):
        db.ok("set", "a", f"value {i}")
        db.ok("rm", "temp") if i == 3 and db.run("show", "HEAD", "temp", check=False).returncode == 0 else None
        db.ok("commit", "-m", f"c{i + 2}")
    size_before = os.path.getsize(db.path)
    out = db.ok("compact")
    assert "compacted" in out
    assert os.path.getsize(db.path) <= size_before
    commits_before = db.ok("log", "--oneline")
    assert db.ok("show", "HEAD", "a") == "value 4\n"
    assert db.ok("log", "--oneline") == commits_before
    assert "OK" in db.ok("verify")


def test_verify_detects_corruption(tmp_path):
    d = Db(tmp_path / "c.cdb")
    d.ok("init")
    d.ok("set", "a", "1")
    d.ok("commit", "-m", "c1")
    assert "OK" in d.ok("verify")
    lines = []
    for line in (tmp_path / "c.cdb").read_text().splitlines():
        if line.startswith("entry "):
            parts = line.split(" ")
            parts[-1] = "deadbeefdeadbeef"  # blob that does not exist
            line = " ".join(parts)
        lines.append(line)
    (tmp_path / "c.cdb").write_text("\n".join(lines) + "\n")
    p = d.run("verify", check=False)
    assert p.returncode == 1
    assert "missing blob" in p.stdout


def test_short_sha_and_branch_resolution(db):
    db.ok("set", "a", "1")
    db.ok("commit", "-m", "c1")
    full = db.ok("log", "--oneline").split()[0]
    assert db.ok("show", full, "a") == "1\n"
    db.ok("set", "a", "2")
    db.ok("commit", "-m", "c2")
    head7 = db.ok("log", "--oneline").split()[0]
    # 7-char prefix must resolve
    assert db.ok("show", head7, "a") == "2\n"
    first = db.ok("log", "--oneline").strip().splitlines()[1].split()[0]
    assert db.ok("show", first, "a") == "1\n"


def test_shell_mode(db):
    script = "set alpha 1\nset beta 2\nstatus\ncommit -m from-shell\nlog --oneline\nexit\n"
    out = db.ok("shell", stdin=script)
    assert "cplusdb shell on" in out
    assert "from-shell" in out
    assert "bye" in out
    assert db.ok("show", "HEAD", "alpha") == "1\n"


def test_shell_quoted_values(db):
    script = 'set msg "hello shell world"\ncommit -m "quoted message"\nexit\n'
    db.ok("shell", stdin=script)
    assert db.ok("show", "HEAD", "msg") == "hello shell world\n"
    assert "quoted message" in db.ok("log", "--oneline")


def test_shell_survives_errors(db):
    script = "bogus command\nshow nothing\nset a 1\nexit\n"
    proc = db.run("shell", stdin=script)
    out = proc.stdout + proc.stderr
    assert "unknown command" in out
    assert "unknown commit" in out
    st = db.ok("status")
    assert "new file:  a" in st


def test_help_and_version(db):
    out = db.ok("help")
    assert "usage: cplusdb" in out and "merge <branch>" in out
    p = subprocess.run([str(binary()), "--version"], capture_output=True, text=True)
    assert "cplusdb" in p.stdout


def test_unknown_command(db):
    p = db.fail("frobnicate")
    assert "unknown command" in p.stderr


def test_persistence_across_invocations(db):
    """Each CLI call is a fresh process: state must come from the file alone."""
    db.ok("set", "persist", "yes")
    db.ok("commit", "-m", "c1")
    db.ok("set", "staged_only", "pending")
    assert db.ok("show", "HEAD", "persist") == "yes\n"      # committed state replayed
    st = db.ok("status")
    assert "new file:  staged_only" in st                    # staged state replayed
    assert "1 change(s) staged" in st
