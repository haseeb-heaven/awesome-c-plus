"""End-to-end tests for rivet-actors: the durable realtime actor runtime.

Each test spawns the real runtime on a free localhost port, talks to it over
the JSON-lines TCP interface, and stops it again.

Run:  python3 -m pytest tests/rivet-actors -q
"""
import json
import os
import socket
import subprocess
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "compilers-infra" / "rivet-actors"
BIN = PROJECT / "bin" / "rivet-actors"

COUNTER_SCRIPT = """
actor counter
    field count = 0
    field label = "counter"
    on "inc": add count 1
    on "add": add count $arg
    on "reset": set count 0
    on "rename": set label $arg
    on "tag": append label tag
    on "noop": reply

actor gauge
    field value = 0
    field history = ""
    on "set": set value $arg ; append history set
    on "clear": set value 0 ; set history ""
"""

TIMER_SCRIPT = """
actor ticker
    field ticks = 0
    on "tick": add ticks 1
    timer "tick" every 100
"""

PING_SCRIPT = """
actor ping
    field pongs = 0
    on "ping": emit "pong" ; add pongs 1
    on "pong": add pongs 10
    on "relay": send pong "pong"

actor pong
    field received = 0
    on "pong": add received 1
"""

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


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Runtime:
    def __init__(self, tmp_path, script_text, data_dir=None, name="script.rvt"):
        self.script = tmp_path / name
        self.script.write_text(script_text)
        self.data = Path(data_dir) if data_dir else tmp_path / "data"
        self.port = free_port()
        self.proc = None

    def start(self):
        self.proc = subprocess.Popen(
            [str(binary()), "run", str(self.script), "--port", str(self.port), "--data", str(self.data)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        deadline = time.time() + 5
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise AssertionError(f"runtime exited early: {self.proc.stdout.read()}")
            try:
                with socket.create_connection(("127.0.0.1", self.port), timeout=0.2):
                    return self
            except OSError:
                time.sleep(0.03)
        raise AssertionError("runtime did not start listening")

    def rpc(self, **req):
        with socket.create_connection(("127.0.0.1", self.port), timeout=5) as s:
            s.sendall((json.dumps(req) + "\n").encode())
            f = s.makefile("r")
            line = f.readline()
        assert line, "empty reply from runtime"
        return json.loads(line)

    def raw(self, text):
        with socket.create_connection(("127.0.0.1", self.port), timeout=5) as s:
            s.sendall(text.encode())
            f = s.makefile("r")
            return json.loads(f.readline())

    def send(self, actor, msg, arg=None):
        req = {"op": "send", "actor": actor, "msg": msg}
        if arg is not None:
            req["arg"] = arg
        return self.rpc(**req)

    def get(self, actor):
        return self.rpc(op="get", actor=actor)

    def cli(self, *args, check=True):
        return subprocess.run([str(binary()), *[str(a) for a in args]], capture_output=True, text=True,
                              timeout=30, check=check)

    def stop(self):
        if self.proc is None:
            return
        try:
            self.rpc(op="stop")
        except OSError:
            pass
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        self.proc = None


@pytest.fixture
def runtime(tmp_path):
    rt = Runtime(tmp_path, COUNTER_SCRIPT).start()
    yield rt
    rt.stop()


def make_rt(tmp_path, script, data_dir=None):
    return Runtime(tmp_path, script, data_dir=data_dir).start()


# --------------------------------------------------------------------------
# script checking
# --------------------------------------------------------------------------

def test_check_reports_actors_handlers_timers(tmp_path):
    rt = Runtime(tmp_path, COUNTER_SCRIPT)
    out = rt.cli("check", rt.script).stdout
    assert "actor counter: 2 field(s), 6 handler(s), 0 timer(s)" in out
    assert 'on "add": add count=$arg' in out
    assert "actor gauge" in out
    timer = Runtime(tmp_path, TIMER_SCRIPT, name="timer.rvt")
    out = timer.cli("check", timer.script).stdout
    assert 'timer "tick" every 100 ms' in out


@pytest.mark.parametrize("script,fragment", [
    ("actor a\n  field x = 0\n  on \"go\": frobnicate x\n", "unknown action"),
    ("actor a\n  field x = 0\n  on \"go\": add y 1\n", "undeclared field"),
    ("field x = 0\n", "before any 'actor'"),
    ("actor a\n  on \"go\": add x\n", "'add' needs"),
    ("# only a comment\n", "defines no actors"),
])
def test_check_rejects_bad_scripts(tmp_path, script, fragment):
    p = tmp_path / "bad.rvt"
    p.write_text(script)
    proc = subprocess.run([str(binary()), "check", str(p)], capture_output=True, text=True)
    assert proc.returncode == 1
    assert fragment in proc.stderr


def test_run_rejects_bad_script(tmp_path):
    p = tmp_path / "bad.rvt"
    p.write_text("actor a\n  field x = 0\n  on \"go\": nope\n")
    proc = subprocess.run([str(binary()), "run", str(p), "--port", str(free_port())],
                          capture_output=True, text=True, timeout=10)
    assert proc.returncode == 1 and "script error" in proc.stderr


# --------------------------------------------------------------------------
# RPC surface
# --------------------------------------------------------------------------

def test_send_updates_state(runtime):
    r = runtime.send("counter", "inc")
    assert r["ok"] is True
    assert r["state"] == {"count": 1, "label": "counter"}
    r = runtime.send("counter", "add", "5")
    assert r["state"]["count"] == 6
    r = runtime.send("counter", "reset")
    assert r["state"]["count"] == 0
    assert runtime.get("counter")["state"] == {"count": 0, "label": "counter"}


def test_arg_substitution_and_append(runtime):
    r = runtime.send("counter", "rename", "my counter")
    assert r["state"]["label"] == "my counter"
    r = runtime.send("counter", "tag")
    assert r["state"]["label"] == "my counter tag"
    r = runtime.send("counter", "tag")
    assert r["state"]["label"] == "my counter tag tag"


def test_reply_action_is_accepted(runtime):
    r = runtime.send("counter", "noop")
    assert r["ok"] is True and r["state"]["count"] == 0


def test_list_and_stats(runtime):
    runtime.send("counter", "inc")
    listing = runtime.rpc(op="list")
    assert listing["ok"] is True
    names = [a["name"] for a in listing["actors"]]
    assert names == ["counter", "gauge"]
    counter = listing["actors"][0]
    assert counter["type"] == "counter" and counter["processed"] == 1
    assert counter["state"]["count"] == 1
    stats = runtime.rpc(op="stats")
    assert stats["actors"] == 2 and stats["messages"] >= 1


def test_unknown_actor_and_message_are_errors(runtime):
    r = runtime.rpc(op="send", actor="ghost", msg="inc")
    assert r["ok"] is False and "unknown actor" in r["error"]
    r = runtime.send("counter", "explode")
    assert r["ok"] is False and "no handler" in r["error"]
    r = runtime.rpc(op="get", actor="ghost")
    assert r["ok"] is False
    r = runtime.rpc(op="frobnicate")
    assert r["ok"] is False and "unknown op" in r["error"]
    r = runtime.raw("{\"actor\":\"counter\"}\n")
    assert r["ok"] is False and "missing 'op'" in r["error"]


def test_multiple_requests_on_one_connection(runtime):
    with socket.create_connection(("127.0.0.1", runtime.port), timeout=5) as s:
        f = s.makefile("r")
        for i in range(50):
            s.sendall((json.dumps({"op": "send", "actor": "counter", "msg": "inc"}) + "\n").encode())
            reply = json.loads(f.readline())
            assert reply["ok"] is True
            assert reply["state"]["count"] == i + 1
        s.sendall((json.dumps({"op": "get", "actor": "counter"}) + "\n").encode())
        assert json.loads(f.readline())["state"]["count"] == 50


def test_cli_client_commands(runtime):
    p = runtime.cli("send", runtime.port, "counter", "inc")
    assert p.returncode == 0 and json.loads(p.stdout)["state"]["count"] == 1
    p = runtime.cli("get", runtime.port, "counter")
    assert json.loads(p.stdout)["state"]["count"] == 1
    p = runtime.cli("list", runtime.port)
    assert [a["name"] for a in json.loads(p.stdout)["actors"]] == ["counter", "gauge"]
    p = runtime.cli("stats", runtime.port)
    assert json.loads(p.stdout)["ok"] is True
    p = runtime.cli("get", runtime.port, "ghost", check=False)
    assert p.returncode == 1 and json.loads(p.stdout)["ok"] is False
    p = runtime.cli("get", free_port(), "counter", check=False)
    assert p.returncode != 0


def test_spawn_creates_a_named_instance(runtime):
    r = runtime.rpc(op="spawn", actor="gauge", name="gauge-2")
    assert r["ok"] is True and r["state"] == {"value": 0, "history": ""}
    r = runtime.send("gauge-2", "set", "42")
    assert r["state"] == {"value": 42, "history": "set"}
    assert runtime.get("gauge")["state"]["value"] == 0
    assert (runtime.data / "gauge-2.jsonl").exists()
    dup = runtime.rpc(op="spawn", actor="gauge", name="gauge-2")
    assert dup["ok"] is False and "already exists" in dup["error"]


# --------------------------------------------------------------------------
# durability
# --------------------------------------------------------------------------

def test_log_is_append_only_jsonl(runtime):
    runtime.send("counter", "inc")
    runtime.send("counter", "add", "4")
    runtime.send("counter", "rename", "x")
    lines = (runtime.data / "counter.jsonl").read_text().strip().splitlines()
    assert len(lines) == 3
    records = [json.loads(l) for l in lines]
    assert [r["seq"] for r in records] == [1, 2, 3]
    assert [r["msg"] for r in records] == ["inc", "add", "rename"]
    assert [r["arg"] for r in records] == ["", "4", "x"]
    assert records[-1]["state"] == {"count": 5, "label": "x"}
    # appending continues, never rewrites
    runtime.send("counter", "inc")
    lines2 = (runtime.data / "counter.jsonl").read_text().strip().splitlines()
    assert lines2[:3] == lines and len(lines2) == 4


def test_state_survives_restart(tmp_path):
    rt = make_rt(tmp_path, COUNTER_SCRIPT)
    rt.send("counter", "inc")
    rt.send("counter", "add", "9")
    rt.send("counter", "rename", "persisted")
    before = rt.get("counter")
    rt.stop()

    rt2 = make_rt(tmp_path, COUNTER_SCRIPT, data_dir=rt.data)
    try:
        after = rt2.get("counter")
        assert after["state"] == {"count": 10, "label": "persisted"}
        assert after["processed"] == before["processed"] == 3
        r = rt2.send("counter", "inc")
        assert r["state"]["count"] == 11
        lines = (rt.data / "counter.jsonl").read_text().strip().splitlines()
        assert len(lines) == 4 and json.loads(lines[-1])["seq"] == 4
    finally:
        rt2.stop()


def test_spawned_instances_survive_restart(tmp_path):
    rt = make_rt(tmp_path, COUNTER_SCRIPT)
    rt.rpc(op="spawn", actor="gauge", name="persisted-gauge")
    rt.send("persisted-gauge", "set", "7")
    rt.stop()
    rt2 = make_rt(tmp_path, COUNTER_SCRIPT, data_dir=rt.data)
    try:
        state = rt2.get("persisted-gauge")["state"]
        assert state == {"value": 7, "history": "set"}
        names = [a["name"] for a in rt2.rpc(op="list")["actors"]]
        assert names == ["counter", "gauge", "persisted-gauge"]
    finally:
        rt2.stop()


def test_stop_shuts_the_runtime_down_cleanly(tmp_path):
    rt = make_rt(tmp_path, COUNTER_SCRIPT)
    r = rt.rpc(op="stop")
    assert r == {"ok": True, "stopping": True}
    out, _ = rt.proc.communicate(timeout=5)
    assert rt.proc.returncode == 0
    assert "rivet-actors stopped" in out
    rt.proc = None


# --------------------------------------------------------------------------
# timers, emits, cross-actor sends
# --------------------------------------------------------------------------

def test_timer_fires_periodically(tmp_path):
    rt = make_rt(tmp_path, TIMER_SCRIPT)
    try:
        time.sleep(0.55)
        ticks = rt.get("ticker")["state"]["ticks"]
        assert ticks >= 3, ticks
        time.sleep(0.35)
        later = rt.get("ticker")["state"]["ticks"]
        assert later > ticks
        # timer ticks are logged like any other message
        records = [json.loads(l) for l in (rt.data / "ticker.jsonl").read_text().splitlines()]
        assert all(r["msg"] == "tick" for r in records)
        assert records[-1]["state"]["ticks"] == later
    finally:
        rt.stop()


def test_emit_self_message_and_cross_actor_send(tmp_path):
    rt = make_rt(tmp_path, PING_SCRIPT)
    try:
        r = rt.send("ping", "ping")
        # handler adds 1 and emits "pong", which the same actor handles with +10
        assert r["state"]["pongs"] == 11
        assert rt.get("ping")["processed"] == 2
        r = rt.send("ping", "relay")
        assert r["ok"] is True
        assert rt.get("pong")["state"]["received"] == 1
        assert rt.get("pong")["processed"] == 1
    finally:
        rt.stop()


def test_data_dir_is_created(tmp_path):
    rt = Runtime(tmp_path, COUNTER_SCRIPT, data_dir=tmp_path / "nested" / "dirs")
    rt.start()
    try:
        assert (tmp_path / "nested" / "dirs").is_dir()
        rt.send("counter", "inc")
        assert (tmp_path / "nested" / "dirs" / "counter.jsonl").exists()
    finally:
        rt.stop()


def test_usage_errors(tmp_path):
    p = subprocess.run([str(binary())], capture_output=True, text=True)
    assert p.returncode == 2 and "rivet-actors run <script.rvt>" in p.stdout
    p = subprocess.run([str(binary()), "bogus"], capture_output=True, text=True)
    assert p.returncode == 2 and "unknown command" in p.stderr
    p = subprocess.run([str(binary()), "--version"], capture_output=True, text=True)
    assert p.returncode == 0 and "rivet-actors" in p.stdout
