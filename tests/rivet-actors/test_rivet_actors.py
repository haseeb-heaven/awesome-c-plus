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
PROJECT = ROOT / "apps" / "rivet-actors"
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
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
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


# --------------------------------------------------------------------------
# RivetKit-style API: type + key, actions, events, connections, kv,
# schedules, sleep and the in-process mock client
# --------------------------------------------------------------------------

ROOM_SCRIPT = """
actor room
    state messages = 0
    state last = ""
    event "message"
    event "online"
    event "offline"

    action say text
        add messages 1
        set last $text
        kvset "last" $text
        broadcast "message" $text
        return messages

    action bump
        add messages 1
        broadcast "message" messages
        return messages

    action recall
        kvget "last" last
        return last

    action two a b
        add messages $a
        add messages $b
        return messages

    action whisper text
        sendto $conn "message" $text
        return "sent"

    action wait delay who
        schedule $delay "expire" $who
        return "scheduled"

    action expire who
        append last $who
        broadcast "message" last
        return last

    action snooze ms
        sleep $ms
        return "zzz"

    action forget
        kvdel "last"
        return "ok"

    onConnect
        set conn.user $param.user
        broadcast "online" $conn.user

    onDisconnect
        broadcast "offline" $conn.user
"""


class Sub:
    """A JSON-lines socket that can subscribe to an actor and read replies/events."""

    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.s.settimeout(3)
        self.buf = b""

    def _line(self, timeout=3):
        self.s.settimeout(timeout)
        while b"\n" not in self.buf:
            chunk = self.s.recv(4096)
            if not chunk:
                return ""
            self.buf += chunk
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode()

    def send(self, **req):
        self.s.sendall((json.dumps(req) + "\n").encode())

    def req(self, **req):
        self.send(**req)
        return json.loads(self._line())

    def call(self, type_, key, action, *args):
        return self.req(op="call", type=type_, key=key, action=action, args=list(args))

    def event(self):
        line = self._line()
        assert line, "connection closed before event"
        return json.loads(line)

    def no_message(self, timeout=0.15):
        try:
            return self._line(timeout) == ""
        except socket.timeout:
            return True

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass


def room_rt(tmp_path, data_dir=None):
    return Runtime(tmp_path, ROOM_SCRIPT, data_dir=data_dir, name="room.rvt").start()


def test_get_or_create_by_type_and_key(tmp_path):
    rt = room_rt(tmp_path)
    try:
        r = rt.rpc(op="call", type="room", key="a", action="say", args=["hi"])
        assert r["ok"] is True and r["result"] == 1
        assert r["actor"] == "room:a" and r["key"] == "a"
        assert r["state"] == {"messages": 1, "last": "hi"}
        # same key -> same actor and state
        r = rt.rpc(op="call", type="room", key="a", action="bump")
        assert r["result"] == 2 and r["state"]["messages"] == 2
        # new key -> a fresh actor
        r = rt.rpc(op="call", type="room", key="b", action="bump")
        assert r["result"] == 1 and r["state"] == {"messages": 1, "last": ""}
        # getOrCreate op returns the existing state without creating a duplicate
        go = rt.rpc(op="getOrCreate", type="room", key="a")
        assert go["ok"] is True and go["state"]["messages"] == 2
        names = sorted(a["name"] for a in rt.rpc(op="list")["actors"])
        assert names == ["room", "room:a", "room:b"]
        keys = {a["key"] for a in rt.rpc(op="list")["actors"] if a["type"] == "room"}
        assert keys == {"", "a", "b"}
        assert (rt.data / "room_3aa.jsonl").exists()
        assert (rt.data / "room_3ab.jsonl").exists()
    finally:
        rt.stop()


def test_keyed_actors_survive_restart(tmp_path):
    rt = room_rt(tmp_path)
    rt.rpc(op="call", type="room", key="alice", action="say", args=["hello"])
    rt.rpc(op="call", type="room", key="bob", action="bump")
    rt.stop()
    rt2 = room_rt(tmp_path, data_dir=rt.data)
    try:
        assert rt2.rpc(op="getOrCreate", type="room", key="alice")["state"] == {"messages": 1, "last": "hello"}
        assert rt2.rpc(op="getOrCreate", type="room", key="bob")["state"] == {"messages": 1, "last": ""}
        r = rt2.rpc(op="call", type="room", key="alice", action="bump")
        assert r["result"] == 2
    finally:
        rt2.stop()


def test_action_named_params_and_return_values(tmp_path):
    rt = room_rt(tmp_path)
    try:
        r = rt.rpc(op="call", type="room", action="two", args=["3", "4"])
        assert r["ok"] is True and r["result"] == 7
        assert r["state"]["messages"] == 7
        r = rt.rpc(op="call", type="room", action="say", arg="single")
        assert r["result"] == 8 and r["state"]["last"] == "single"
        bad = rt.rpc(op="call", type="room", action="nope")
        assert bad["ok"] is False and "no action" in bad["error"]
        bad = rt.rpc(op="call", type="ghost", key="x", action="say")
        assert bad["ok"] is False and "unknown actor type" in bad["error"]
        bad = rt.rpc(op="call", type="room", action="two", args=["1"])  # missing arg -> 0
        assert bad["ok"] is True and bad["result"] == 9  # 8 + 1 + missing arg -> 0
    finally:
        rt.stop()


def test_connect_broadcast_events_hooks_and_connections(tmp_path):
    rt = room_rt(tmp_path)
    s1 = s2 = None
    try:
        s1 = Sub(rt.port)
        r = s1.req(op="connect", type="room", key="general", params={"user": "ada"})
        assert r["ok"] is True and r["conn_id"] == "c1"
        assert r["params"] == {"user": "ada"} and r["vars"] == {"user": "ada"}
        assert r["state"] == {"messages": 0, "last": ""}
        # onConnect broadcast
        ev = s1.event()
        assert ev == {"event": "online", "data": "ada", "actor": "room:general"}

        s2 = Sub(rt.port)
        r = s2.req(op="subscribe", type="room", key="general", params={"user": "bob"})
        assert r["ok"] is True and r["conn_id"] == "c2"
        assert r["vars"] == {"user": "bob"}
        assert s2.event()["data"] == "bob"
        assert s1.event() == {"event": "online", "data": "bob", "actor": "room:general"}

        conns = s1.req(op="connections", type="room", key="general")
        assert [c["conn_id"] for c in conns["connections"]] == ["c1", "c2"]
        assert conns["connections"][0]["params"] == {"user": "ada"}
        assert conns["connections"][0]["vars"] == {"user": "ada"}
        assert conns["connections"][1]["actor"] == "room:general"
        assert rt.rpc(op="stats")["connections"] == 2

        # an action broadcast reaches every connected client
        r = s2.call("room", "general", "say", "hi all")
        assert r["ok"] is True and r["result"] == 1
        assert s2.event() == {"event": "message", "data": "hi all", "actor": "room:general"}
        assert s1.event() == {"event": "message", "data": "hi all", "actor": "room:general"}

        # sendto targets only the calling connection
        r = s2.call("room", "general", "whisper", "psst")
        assert r["result"] == "sent"
        assert s2.event() == {"event": "message", "data": "psst", "actor": "room:general"}
        assert s1.no_message()

        # explicit disconnect runs onDisconnect for the other connections
        r = s2.req(op="disconnect")
        assert r["ok"] is True and r["disconnected"] is True
        assert s1.event() == {"event": "offline", "data": "bob", "actor": "room:general"}
        conns = s1.req(op="connections")["connections"]
        assert [c["conn_id"] for c in conns] == ["c1"]
        # the disconnected socket can connect again
        r = s2.req(op="connect", type="room", key="general", params={"user": "bob"})
        assert r["ok"] is True and r["conn_id"] == "c3"
        assert s2.event()["event"] == "online"
        assert s1.event()["event"] == "online"

        # closing the socket outright also runs onDisconnect
        s2.close()
        s2 = None
        assert s1.event() == {"event": "offline", "data": "bob", "actor": "room:general"}

        # connect creates a brand new keyed actor and reports its state
        s3 = Sub(rt.port)
        r = s3.req(op="connect", type="room", key="fresh", params={"user": "eve"})
        assert r["ok"] is True and r["actor"] == "room:fresh" and r["state"]["messages"] == 0
        assert s3.event()["data"] == "eve"
        s3.close()
    finally:
        if s1:
            s1.close()
        if s2:
            s2.close()
        rt.stop()


def test_durable_schedule_fires_after_restart(tmp_path):
    rt = room_rt(tmp_path)
    s = Sub(rt.port)
    s.req(op="connect", type="room", key="sched", params={"user": "ada"})
    assert s.event()["event"] == "online"
    r = s.call("room", "sched", "wait", "300", "later")
    assert r["ok"] is True and r["result"] == "scheduled"
    assert (rt.data / "room_3asched.sched.jsonl").exists()
    s.close()
    rt.stop()

    rt2 = room_rt(tmp_path, data_dir=rt.data)
    s2 = Sub(rt2.port)
    try:
        s2.req(op="connect", type="room", key="sched", params={"user": "ada"})
        assert s2.event()["event"] == "online"
        ev = s2.event()
        assert ev == {"event": "message", "data": "later", "actor": "room:sched"}
        state = rt2.rpc(op="getOrCreate", type="room", key="sched")["state"]
        assert state["last"] == "later"
    finally:
        s2.close()
        rt2.stop()


def test_rpc_schedule_op(tmp_path):
    rt = room_rt(tmp_path)
    try:
        r = rt.rpc(op="schedule", type="room", key="k", delay_ms=120, action="expire", arg="due")
        assert r["ok"] is True and r["id"] >= 1
        time.sleep(0.35)
        state = rt.rpc(op="getOrCreate", type="room", key="k")["state"]
        assert state["last"] == "due"
        bad = rt.rpc(op="schedule", type="room", key="k", delay_ms=10, action="nope")
        assert bad["ok"] is False and "unknown action" in bad["error"]
    finally:
        rt.stop()


def test_kv_actions_rpc_and_restart(tmp_path):
    rt = room_rt(tmp_path)
    try:
        rt.rpc(op="call", type="room", key="kv", action="say", args=["alpha"])
        g = rt.rpc(op="kv.get", type="room", key="kv", k="last")
        assert g["ok"] is True and g["value"] == "alpha" and g["found"] is True
        r = rt.rpc(op="call", type="room", key="kv", action="recall")
        assert r["result"] == "alpha"
        s = rt.rpc(op="kv.set", type="room", key="kv", k="visits", v="42")
        assert s["ok"] is True and s["value"] == 42
        listing = rt.rpc(op="kv.list", type="room", key="kv")["kv"]
        assert listing == {"last": "alpha", "visits": 42}
        d = rt.rpc(op="call", type="room", key="kv", action="forget")
        assert d["result"] == "ok"
        assert rt.rpc(op="kv.get", type="room", key="kv", k="last")["found"] is False
        missing = rt.rpc(op="kv.get", type="room", key="other", k="nope")
        assert missing["found"] is False
    finally:
        rt.stop()
    rt2 = room_rt(tmp_path, data_dir=rt.data)
    try:
        listing = rt2.rpc(op="kv.list", type="room", key="kv")["kv"]
        assert listing == {"visits": 42}
        r = rt2.rpc(op="call", type="room", key="kv", action="recall")
        assert r["result"] == ""  # "last" was forgotten, survives the restart
        rt2.rpc(op="call", type="room", key="kv", action="say", args=["beta"])
    finally:
        rt2.stop()
    rt3 = room_rt(tmp_path, data_dir=rt.data)
    try:
        assert rt3.rpc(op="call", type="room", key="kv", action="recall")["result"] == "beta"
    finally:
        rt3.stop()


def test_sleep_marks_actor_and_wakes_on_request(tmp_path):
    rt = room_rt(tmp_path)
    try:
        r = rt.rpc(op="call", type="room", key="nap", action="snooze", args=["150"])
        assert r["result"] == "zzz"
        actors = {a["name"]: a for a in rt.rpc(op="list")["actors"]}
        assert actors["room:nap"]["sleeping"] is True
        time.sleep(0.3)
        actors = {a["name"]: a for a in rt.rpc(op="list")["actors"]}
        assert actors["room:nap"]["sleeping"] is False

        rt.rpc(op="call", type="room", key="nap", action="snooze", args=["5000"])
        assert {a["name"]: a for a in rt.rpc(op="list")["actors"]}["room:nap"]["sleeping"] is True
        # any request wakes the actor immediately
        g = rt.rpc(op="getOrCreate", type="room", key="nap")
        assert g["sleeping"] is False
    finally:
        rt.stop()


def test_cli_call(tmp_path):
    rt = room_rt(tmp_path)
    try:
        p = rt.cli("call", rt.port, "room:cli", "say", "hey")
        reply = json.loads(p.stdout)
        assert reply["ok"] is True and reply["result"] == 1 and reply["key"] == "cli"
        p = rt.cli("call", rt.port, "room", "bump")
        assert json.loads(p.stdout)["result"] == 1
        p = rt.cli("call", rt.port, "room", "nope", check=False)
        assert p.returncode == 1 and json.loads(p.stdout)["ok"] is False
    finally:
        rt.stop()


def test_mock_in_process_no_network(tmp_path):
    script = tmp_path / "room.rvt"
    script.write_text(ROOM_SCRIPT)
    p = subprocess.run([str(binary()), "mock", str(script), "room:k.say", "hello"],
                       capture_output=True, text=True, timeout=10)
    assert p.returncode == 0, p.stderr
    reply = json.loads(p.stdout)
    assert reply["ok"] is True and reply["result"] == 1
    assert reply["state"] == {"messages": 1, "last": "hello"}
    assert reply["events"] == [{"event": "message", "data": "hello", "actor": "room:k"}]

    # bracket key syntax and multiple args
    p = subprocess.run([str(binary()), "mock", str(script), "room[sum].two", "3", "4"],
                       capture_output=True, text=True, timeout=10)
    reply = json.loads(p.stdout)
    assert reply["result"] == 7 and reply["key"] == "sum"

    # no --data: each invocation starts from the script's defaults
    p = subprocess.run([str(binary()), "mock", str(script), "room:k.bump"],
                       capture_output=True, text=True, timeout=10)
    assert json.loads(p.stdout)["result"] == 1

    # --data gives a durable in-process store shared across mock invocations
    data = tmp_path / "mockdata"
    args = [str(binary()), "mock", str(script), "--data", str(data)]
    p = subprocess.run([str(binary()), "mock", str(script), "room:k.say", "first", "--data", str(data)],
                       capture_output=True, text=True, timeout=10)
    assert json.loads(p.stdout)["result"] == 1
    p = subprocess.run([str(binary()), "mock", str(script), "room:k.bump", "--data", str(data)],
                       capture_output=True, text=True, timeout=10)
    assert json.loads(p.stdout)["result"] == 2
    p = subprocess.run([str(binary()), "mock", str(script), "room:k.recall", "--data", str(data)],
                       capture_output=True, text=True, timeout=10)
    assert json.loads(p.stdout)["result"] == "first"

    # unknown action fails with exit code 1
    p = subprocess.run([str(binary()), "mock", str(script), "room.nope"],
                       capture_output=True, text=True, timeout=10)
    assert p.returncode == 1 and json.loads(p.stdout)["ok"] is False


def test_check_reports_new_dsl_and_validates(tmp_path):
    p = tmp_path / "room.rvt"
    p.write_text(ROOM_SCRIPT)
    out = subprocess.run([str(binary()), "check", str(p)], capture_output=True, text=True).stdout
    assert "actor room: 2 field(s), 11 handler(s), 0 timer(s)" in out
    assert 'event "message"' in out
    assert 'action "say" text:' in out
    assert "broadcast message $text" in out
    assert "return messages" in out
    assert "onConnect: connset user=$param.user" in out
    assert "onDisconnect:" in out
    assert "schedule $delay expire $who" in out

    bad_cases = [
        ('actor a\n  event "ok"\n  action go\n    broadcast "nope" 1\n', "undeclared event"),
        ('actor a\n  action go\n    schedule 10 "missing"\n', "unknown action"),
        ('actor a\n  action go\n    kvget "k" ghost\n    return 1\n', "undeclared field"),
        ('actor a\n  onConnect\n    set conn.x 1\n  onDisconnect\n    set conn.y 2\n', None),
    ]
    for body, fragment in bad_cases:
        q = tmp_path / "bad.rvt"
        q.write_text(body)
        proc = subprocess.run([str(binary()), "check", str(q)], capture_output=True, text=True)
        if fragment is None:
            assert proc.returncode == 0, proc.stderr
        else:
            assert proc.returncode == 1 and fragment in proc.stderr
