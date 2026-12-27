"""End-to-end tests for ckafka — a single-binary event-streaming system (Kafka subset).

Run:  python3 -m pytest tests/ckafka -q
"""
import json
import os
import signal
import socket
import struct
import subprocess
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "ckafka"
BIN = PROJECT / "bin" / "ckafka"

_memo = {}


def binary():
    if "bin" in _memo:
        return _memo["bin"]
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    _memo["bin"] = BIN
    return BIN


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def ck(*args, broker=None, input=None, check=True, timeout=30):
    argv = [str(binary())] + [str(a) for a in args]
    if broker:
        argv += ["--broker", broker]
    proc = subprocess.run(argv, capture_output=True, text=True, input=input, timeout=timeout)
    if check and proc.returncode != 0:
        raise AssertionError(f"ckafka {' '.join(map(str, args))} failed ({proc.returncode}):\n{proc.stdout}\n{proc.stderr}")
    return proc


class Broker:
    """A ckafka serve process on a dedicated port and data dir."""

    def __init__(self, data_dir, port=None, extra=()):
        self.data_dir = Path(data_dir)
        self.data_dir.mkdir(parents=True, exist_ok=True)
        self.port = port or free_port()
        self.addr = f"127.0.0.1:{self.port}"
        self.extra = list(extra)
        self.proc = None

    def start(self, extra=None):
        argv = [str(binary()), "serve", "--data", str(self.data_dir), "--port", str(self.port),
                "--host", "127.0.0.1"] + list(extra if extra is not None else self.extra)
        self.proc = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        deadline = time.time() + 8
        while time.time() < deadline:
            if self.proc.poll() is not None:
                out, err = self.proc.communicate()
                raise AssertionError(f"broker exited early: {out}\n{err}")
            r = subprocess.run([str(binary()), "ping", "--broker", self.addr], capture_output=True, text=True)
            if r.returncode == 0:
                return self
            time.sleep(0.05)
        raise AssertionError("broker did not start in time")

    def stop(self, sig=signal.SIGTERM):
        if self.proc and self.proc.poll() is None:
            self.proc.send_signal(sig)
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        if self.proc:
            try:
                self.proc.stdout.close()
                self.proc.stderr.close()
            except Exception:
                pass
        self.proc = None

    def __enter__(self):
        return self.start()

    def __exit__(self, *exc):
        self.stop()


@pytest.fixture(scope="session")
def broker(tmp_path_factory):
    b = Broker(tmp_path_factory.mktemp("ckafka-broker"), extra=["--segment-bytes", "65536"])
    b.start()
    yield b
    b.stop()


@pytest.fixture()
def fresh_topic(broker, request):
    name = "t_" + request.node.name.replace("[", "_").replace("]", "_").replace("-", "_")[:40]
    ck("topic", "create", name, "--partitions", "1", broker=broker.addr, check=False)
    yield name
    ck("topic", "delete", name, broker=broker.addr, check=False)


# ---------------------------------------------------------------------------
# CLI surface
# ---------------------------------------------------------------------------

def test_help_lists_commands():
    out = ck("--help").stdout
    for word in ("serve", "topic", "produce", "consume", "groups", "offsets", "ping", "--selftest", "broker"):
        assert word in out


def test_version():
    out = ck("--version").stdout
    assert out.startswith("ckafka 0.1.0")
    assert "protocol 1" in out


def test_no_args_shows_usage_and_fails():
    p = ck(check=False)
    assert p.returncode == 2
    assert "Usage:" in p.stdout


def test_unknown_command_fails():
    p = ck("frobnicate", check=False)
    assert p.returncode == 2
    assert "unknown command" in p.stderr


def test_serve_requires_data_dir():
    p = ck("serve", check=False)
    assert p.returncode == 2
    assert "--data" in p.stderr


def test_ping_and_ping_json(broker):
    out = ck("ping", broker=broker.addr).stdout.strip()
    assert out == "ckafka/0.1.0 protocol=1"
    j = json.loads(ck("ping", "--json", broker=broker.addr).stdout)
    assert j == {"server": "ckafka/0.1.0", "protocol": 1, "ok": True}


def test_selftest_passes():
    p = ck("--selftest", timeout=60)
    assert "not ok" not in p.stdout
    assert "0 failed" in p.stdout
    assert p.returncode == 0


# ---------------------------------------------------------------------------
# Topics
# ---------------------------------------------------------------------------

def test_topic_lifecycle(broker):
    name = "t_lifecycle"
    ck("topic", "delete", name, broker=broker.addr, check=False)
    out = ck("topic", "create", name, "--partitions", "3", "--retention-bytes", "1048576",
             "--retention-ms", "60000", broker=broker.addr).stdout
    assert "created topic t_lifecycle (partitions=3)" in out

    listed = ck("topic", "list", broker=broker.addr).stdout
    assert name in listed
    row = [ln for ln in listed.splitlines() if ln.startswith(name)][0]
    assert "3" in row

    d = ck("topic", "describe", name, broker=broker.addr).stdout
    assert "partitions: 3" in d
    assert "retention_bytes: 18446744073709551616" not in d
    assert "retention_bytes: 1048576" in d
    assert "retention_ms: 60000" in d

    j = json.loads(ck("topic", "describe", name, "--json", broker=broker.addr).stdout)
    assert j["name"] == name and j["partitions"] == 3
    assert len(j["partition_detail"]) == 3
    assert j["retention_bytes"] == 1048576 and j["retention_ms"] == 60000

    ck("topic", "delete", name, broker=broker.addr)
    assert "UNKNOWN_TOPIC" in ck("topic", "describe", name, broker=broker.addr, check=False).stderr


def test_topic_create_negative(broker):
    p = ck("topic", "create", "bad/name", broker=broker.addr, check=False)
    assert p.returncode == 1 and "INVALID_TOPIC" in p.stderr
    p = ck("topic", "create", "../escape", broker=broker.addr, check=False)
    assert p.returncode == 1 and "INVALID_TOPIC" in p.stderr
    ck("topic", "create", "t_dup", broker=broker.addr)
    p = ck("topic", "create", "t_dup", broker=broker.addr, check=False)
    assert p.returncode == 1 and "TOPIC_EXISTS" in p.stderr
    ck("topic", "delete", "t_dup", broker=broker.addr)
    p = ck("topic", "create", broker=broker.addr, check=False)
    assert p.returncode == 2 and "missing topic name" in p.stderr
    p = ck("topic", "delete", "never_existed", broker=broker.addr, check=False)
    assert p.returncode == 1 and "UNKNOWN_TOPIC" in p.stderr
    p = ck("topic", "create", "t_huge", "--partitions", "99", broker=broker.addr, check=False)
    assert p.returncode == 1


# ---------------------------------------------------------------------------
# Produce / consume ordering, offsets and resume
# ---------------------------------------------------------------------------

def test_produce_consume_ordering(broker, fresh_topic):
    lines = "\n".join(f"event-{i}" for i in range(250)) + "\n"
    out = ck("produce", fresh_topic, broker=broker.addr, input=lines).stdout
    assert "produced 250 records" in out
    assert "offsets 0..249" in out

    got = ck("consume", fresh_topic, broker=broker.addr).stdout.splitlines()
    assert got == [f"event-{i}" for i in range(250)]

    jl = [json.loads(l) for l in ck("consume", fresh_topic, "--format", "jsonl", broker=broker.addr).stdout.splitlines()]
    assert [r["offset"] for r in jl] == list(range(250))
    assert [r["value"] for r in jl] == [f"event-{i}" for i in range(250)]
    assert all(r["partition"] == 0 and r["topic"] == fresh_topic for r in jl)
    assert all(r["timestamp"] > 1_600_000_000_000 for r in jl)
    assert all(r["key"] is None for r in jl)


def test_single_value_and_keys_roundtrip(broker, fresh_topic):
    out = ck("produce", fresh_topic, "--key", "alpha", "--value", "hello world", broker=broker.addr).stdout
    assert "produced 1 records" in out
    r = json.loads(ck("consume", fresh_topic, "--format", "jsonl", broker=broker.addr).stdout.strip())
    assert r["key"] == "alpha" and r["value"] == "hello world" and r["offset"] == 0


def test_generated_count_messages(broker, fresh_topic):
    out = ck("produce", fresh_topic, "--count", "120", "--value-size", "32", "--batch", "50",
             "--json", broker=broker.addr).stdout
    j = json.loads(out)
    assert j["records"] == 120 and j["first_offset"] == 0 and j["next_offset"] == 120
    got = ck("consume", fresh_topic, "--max", "3", broker=broker.addr).stdout.splitlines()
    assert len(got) == 3 and all(len(v) == 32 for v in got)


def test_partition_routing_by_key(broker):
    name = "t_routing"
    ck("topic", "delete", name, broker=broker.addr, check=False)
    ck("topic", "create", name, "--partitions", "4", broker=broker.addr)
    try:
        for k in ("user-a", "user-b", "user-c", "user-d"):
            for i in range(5):
                ck("produce", name, "--key", k, "--value", f"{k}-{i}", broker=broker.addr)
        per_partition = {}
        for p in range(4):
            rows = [json.loads(l) for l in ck("consume", name, "--partition", p, "--format", "jsonl",
                                               broker=broker.addr).stdout.splitlines()]
            per_partition[p] = rows
        # every key lands on exactly one partition and all 20 records are present
        keys_seen = {}
        total = 0
        for p, rows in per_partition.items():
            for r in rows:
                total += 1
                keys_seen.setdefault(r["key"], set()).add(p)
                assert r["partition"] == p
        assert total == 20
        assert all(len(ps) == 1 for ps in keys_seen.values())
        assert set(keys_seen) == {"user-a", "user-b", "user-c", "user-d"}
        used = {next(iter(ps)) for ps in keys_seen.values()}
        assert len(used) >= 2, "hash routing should spread four keys over more than one partition"
        # offsets inside every partition are dense 0..n-1
        for p, rows in per_partition.items():
            assert [r["offset"] for r in rows] == list(range(len(rows)))
    finally:
        ck("topic", "delete", name, broker=broker.addr, check=False)


def test_offset_resume_without_duplicates_or_gaps(broker, fresh_topic):
    ck("produce", fresh_topic, "--count", "500", "--value-size", "48", broker=broker.addr)
    seen = []
    pos = 0
    while pos < 500:
        batch = [json.loads(l) for l in ck("consume", fresh_topic, "--offset", str(pos), "--max", "37",
                                           "--format", "jsonl", broker=broker.addr).stdout.splitlines()]
        assert len(batch) == min(37, 500 - pos)
        assert batch[0]["offset"] == pos
        assert [r["offset"] for r in batch] == list(range(pos, pos + len(batch)))
        seen.extend(r["offset"] for r in batch)
        pos = batch[-1]["offset"] + 1
    assert seen == list(range(500))


def test_offset_earliest_latest_and_past_end(broker, fresh_topic):
    ck("produce", fresh_topic, "--count", "10", broker=broker.addr)
    assert len(ck("consume", fresh_topic, "--offset", "latest", broker=broker.addr).stdout.splitlines()) == 0
    assert len(ck("consume", fresh_topic, "--offset", "earliest", broker=broker.addr).stdout.splitlines()) == 10
    assert len(ck("consume", fresh_topic, "--offset", "10", broker=broker.addr).stdout.splitlines()) == 0
    assert len(ck("consume", fresh_topic, "--offset", "999", broker=broker.addr).stdout.splitlines()) == 0
    assert len(ck("consume", fresh_topic, "--offset", "3", "--max", "2", broker=broker.addr).stdout.splitlines()) == 2
    p = ck("consume", fresh_topic, "--offset", "bogus", broker=broker.addr, check=False)
    assert p.returncode == 2 and "invalid offset" in p.stderr


def test_consume_negative_options(broker, fresh_topic):
    p = ck("consume", "no_such_topic_xyz", broker=broker.addr, check=False)
    assert p.returncode == 1 and "UNKNOWN_TOPIC" in p.stderr
    p = ck("consume", fresh_topic, "--partition", "9", broker=broker.addr, check=False)
    assert p.returncode == 1 and "UNKNOWN_PARTITION" in p.stderr
    p = ck("consume", fresh_topic, "--format", "xml", broker=broker.addr, check=False)
    assert p.returncode == 2 and "unknown format" in p.stderr
    p = ck("consume", broker=broker.addr, check=False)
    assert p.returncode == 2 and "missing topic name" in p.stderr
    p = ck("produce", "no_such_topic_xyz", "--value", "x", broker=broker.addr, check=False)
    assert p.returncode == 1 and "UNKNOWN_TOPIC" in p.stderr
    p = ck("produce", fresh_topic, "--partition", "7", "--value", "x", broker=broker.addr, check=False)
    assert p.returncode == 1 and "UNKNOWN_PARTITION" in p.stderr
    p = ck("ping", "--broker", "127.0.0.1:1", check=False)
    assert p.returncode == 1 and "cannot connect" in p.stderr
    p = ck("ping", "--broker", "not-an-address", check=False)
    assert p.returncode == 1 and "invalid broker address" in p.stderr


# ---------------------------------------------------------------------------
# Consumer groups
# ---------------------------------------------------------------------------

def test_group_consume_and_offset_resume(broker):
    name = "t_group"
    group = "g_group_test"
    ck("topic", "delete", name, broker=broker.addr, check=False)
    ck("groups", "delete", group, broker=broker.addr, check=False)
    ck("topic", "create", name, "--partitions", "2", broker=broker.addr)
    try:
        ck("produce", name, "--count", "40", "--value-size", "24", "--partition", "0", broker=broker.addr)
        ck("produce", name, "--count", "10", "--value-size", "24", "--partition", "1", broker=broker.addr)

        first = ck("consume", name, "--group", group, "--format", "jsonl", broker=broker.addr)
        rows = [json.loads(l) for l in first.stdout.splitlines()]
        assert len(rows) == 50, "group consumer reads every partition"
        assert sorted((r["partition"], r["offset"]) for r in rows) == \
            sorted([(0, i) for i in range(40)] + [(1, i) for i in range(10)])
        assert "consumed 50 records" in first.stderr

        # offsets committed per partition
        assert ck("offsets", "fetch", "--group", group, "--topic", name, "--partition", "0",
                  broker=broker.addr).stdout.strip() == "40"
        assert ck("offsets", "fetch", "--group", group, "--topic", name, "--partition", "1",
                  broker=broker.addr).stdout.strip() == "10"

        # second run resumes at committed offsets and reads nothing new
        again = ck("consume", name, "--group", group, broker=broker.addr)
        assert again.stdout.strip() == ""
        assert "consumed 0 records" in again.stderr

        # new records are delivered to the same group only
        ck("produce", name, "--count", "5", "--value-size", "24", "--partition", "0", broker=broker.addr)
        more = [json.loads(l) for l in ck("consume", name, "--group", group, "--format", "jsonl",
                                          broker=broker.addr).stdout.splitlines()]
        assert [r["offset"] for r in more] == [40, 41, 42, 43, 44]

        # groups list / describe
        listed = ck("groups", "list", broker=broker.addr).stdout
        assert group in listed and "Empty" in listed
        desc = ck("groups", "describe", group, broker=broker.addr).stdout
        assert f"group: {group}" in desc and "45" in desc
        jd = json.loads(ck("groups", "describe", group, "--json", broker=broker.addr).stdout)
        assert jd["group"] == group and jd["topic"] == name
        offs = {o["partition"]: o["offset"] for o in jd["offsets"]}
        assert offs == {0: 45, 1: 10}

        # reset to earliest and re-consume the first 6 records
        reset = ck("offsets", "reset", "--group", group, "--topic", name, "--partition", "0",
                   "--to", "earliest", broker=broker.addr).stdout
        assert "committed offset 0" in reset
        replay = ck("consume", name, "--group", group, "--partition", "0", "--max", "6",
                    "--format", "jsonl", broker=broker.addr).stdout.splitlines()
        assert [json.loads(l)["offset"] for l in replay] == list(range(6))

        # reset to latest and verify nothing is re-delivered
        ck("offsets", "reset", "--group", group, "--topic", name, "--partition", "0", "--to", "latest",
           broker=broker.addr)
        assert ck("offsets", "fetch", "--group", group, "--topic", name, "--partition", "0",
                  broker=broker.addr).stdout.strip() == "45"
        assert ck("consume", name, "--group", group, "--partition", "0", broker=broker.addr).stdout.strip() == ""

        # numeric reset and validation
        ck("offsets", "reset", "--group", group, "--topic", name, "--partition", "1", "--to", "3",
           "--metadata", "manual", broker=broker.addr)
        jf = json.loads(ck("offsets", "fetch", "--group", group, "--topic", name, "--partition", "1",
                           "--json", broker=broker.addr).stdout)
        assert jf["offset"] == 3 and jf["metadata"] == "manual"
        p = ck("offsets", "reset", "--group", group, "--topic", name, "--partition", "1", "--to", "999",
               broker=broker.addr, check=False)
        assert p.returncode == 2

        # delete group
        ck("groups", "delete", group, broker=broker.addr)
        assert ck("offsets", "fetch", "--group", group, "--topic", name, "--partition", "0",
                  broker=broker.addr).stdout.strip() == "none"
        p = ck("groups", "describe", group, broker=broker.addr, check=False)
        assert p.returncode == 1 and "GROUP_NOT_FOUND" in p.stderr
        p = ck("groups", "delete", group, broker=broker.addr, check=False)
        assert p.returncode == 1 and "GROUP_NOT_FOUND" in p.stderr
    finally:
        ck("topic", "delete", name, broker=broker.addr, check=False)
        ck("groups", "delete", group, broker=broker.addr, check=False)


def test_group_reset_to_earliest_replays_in_order(broker, fresh_topic):
    group = "g_replay_" + fresh_topic
    ck("produce", fresh_topic, "--count", "20", broker=broker.addr)
    ck("consume", fresh_topic, "--group", group, "--max", "5", broker=broker.addr)
    assert ck("offsets", "fetch", "--group", group, "--topic", fresh_topic, "--partition", "0",
              broker=broker.addr).stdout.strip() == "5"
    ck("offsets", "reset", "--group", group, "--topic", fresh_topic, "--partition", "0", "--to", "earliest",
       broker=broker.addr)
    jl = [json.loads(l) for l in ck("consume", fresh_topic, "--group", group, "--format", "jsonl",
                                    broker=broker.addr).stdout.splitlines()]
    assert [r["offset"] for r in jl] == list(range(20))
    ck("groups", "delete", group, broker=broker.addr)


def test_uncommitted_group_offset_is_none(broker, fresh_topic):
    out = ck("offsets", "fetch", "--group", "g_never_committed", "--topic", fresh_topic,
             "--partition", "0", broker=broker.addr).stdout.strip()
    assert out == "none"
    j = json.loads(ck("offsets", "fetch", "--group", "g_never_committed", "--topic", fresh_topic,
                      "--partition", "0", "--json", broker=broker.addr).stdout)
    assert j["offset"] is None


# ---------------------------------------------------------------------------
# Retention, segments and on-disk layout
# ---------------------------------------------------------------------------

def test_size_retention_and_log_start(tmp_path):
    with Broker(tmp_path / "data", extra=["--segment-bytes", "4096"]) as b:
        ck("topic", "create", "ret", "--partitions", "1", "--retention-bytes", "12288", broker=b.addr)
        ck("produce", "ret", "--count", "200", "--value-size", "180", "--batch", "20", broker=b.addr)
        deadline = time.time() + 5
        desc = None
        while time.time() < deadline:
            j = json.loads(ck("topic", "describe", "ret", "--json", broker=b.addr).stdout)
            desc = j["partition_detail"][0]
            if desc["log_start"] > 0:
                break
            time.sleep(0.1)
        assert desc["log_start"] > 0, "retention should drop old segments"
        assert desc["high_watermark"] == 200
        assert desc["segments"] >= 2
        # files on disk respect the policy: total log bytes <= retention + one segment
        part_dir = tmp_path / "data" / "topics" / "ret" / "0"
        logs = sorted(part_dir.glob("*.log"))
        total = sum(f.stat().st_size for f in logs)
        assert total <= 12288 + 4096 + 256, f"retained bytes {total} exceed policy"
        # index files exist alongside and match record count / segment names
        for lg in logs:
            idx = lg.with_suffix(".index")
            assert idx.exists() and idx.stat().st_size % 16 == 0 and idx.stat().st_size > 0

        # fetching below log_start is rejected by the broker
        p = ck("consume", "ret", "--offset", "0", broker=b.addr, check=False)
        assert p.returncode == 1 and "out of range" in p.stderr
        # consuming from earliest returns exactly the retained tail
        rows = [json.loads(l) for l in ck("consume", "ret", "--format", "jsonl", broker=b.addr).stdout.splitlines()]
        assert rows[0]["offset"] == desc["log_start"]
        assert [r["offset"] for r in rows] == list(range(desc["log_start"], 200))
        # a group that committed below the new log_start is moved up to it
        ck("offsets", "reset", "--group", "g_ret", "--topic", "ret", "--partition", "0", "--to", "0",
           broker=b.addr, check=False)
        p = ck("consume", "ret", "--group", "g_ret", broker=b.addr, check=False)
        assert p.returncode == 0
        assert len(p.stdout.splitlines()) == 200 - desc["log_start"]


def test_time_retention(tmp_path):
    with Broker(tmp_path / "data", extra=["--segment-bytes", "2048"]) as b:
        ck("topic", "create", "timed", "--partitions", "1", "--retention-bytes", "1073741824",
           "--retention-ms", "4000", broker=b.addr)
        ck("produce", "timed", "--count", "60", "--value-size", "200", "--batch", "10", broker=b.addr)
        before = json.loads(ck("topic", "describe", "timed", "--json", broker=b.addr).stdout)["partition_detail"][0]
        assert before["segments"] >= 3
        assert before["log_start"] == 0
        time.sleep(4.3)
        deadline = time.time() + 5
        after = before
        while time.time() < deadline:
            after = json.loads(ck("topic", "describe", "timed", "--json", broker=b.addr).stdout)["partition_detail"][0]
            if after["log_start"] > 0:
                break
            time.sleep(0.1)
        assert after["log_start"] > before["log_start"], "aged segments should be removed"
        assert after["high_watermark"] == 60


def test_segment_and_index_files_are_real(tmp_path):
    with Broker(tmp_path / "data", extra=["--segment-bytes", "2048"]) as b:
        ck("topic", "create", "seg", "--partitions", "1", broker=b.addr)
        for i in range(40):
            ck("produce", "seg", "--value", f"value-{i:03d}-" + "x" * 100, broker=b.addr)
        part_dir = tmp_path / "data" / "topics" / "seg" / "0"
        logs = sorted(part_dir.glob("*.log"))
        assert len(logs) >= 2, "2048-byte segments should roll the log"
        entries = []
        for lg in logs:
            base = int(lg.stem)
            idx = lg.with_suffix(".index")
            data = idx.read_bytes()
            assert len(data) % 16 == 0
            for pos in range(0, len(data), 16):
                off, fp = struct.unpack(">Qq", data[pos:pos + 16])
                entries.append((base, off, fp))
            # the first record of every segment carries the segment's base offset
            with open(lg, "rb") as f:
                head = f.read(32)
            length, off = struct.unpack(">Iq", head[:12])
            assert off == base, f"segment {lg.name} starts with offset {off}"
        assert [e[1] for e in entries] == list(range(40)), "index covers every record in offset order"
        # index positions point at the record with that offset inside the segment file
        for base, off, fp in entries:
            lg = part_dir / f"{base:020d}.log"
            with open(lg, "rb") as f:
                f.seek(fp)
                head = f.read(32)
            length, rec_off = struct.unpack(">Iq", head[:12])
            assert rec_off == off
            assert length >= 28
        # topic meta file exists and is honest
        meta = (tmp_path / "data" / "topics" / "seg" / "meta").read_text()
        assert "partitions=1" in meta and "retention_bytes=" in meta


# ---------------------------------------------------------------------------
# Durability and crash recovery
# ---------------------------------------------------------------------------

def test_broker_restart_keeps_topics_records_and_offsets(tmp_path):
    data = tmp_path / "data"
    port = free_port()
    b = Broker(data, port=port)
    b.start()
    try:
        ck("topic", "create", "durable", "--partitions", "2", broker=b.addr)
        ck("produce", "durable", "--count", "30", "--value-size", "40", "--partition", "0", broker=b.addr)
        ck("produce", "durable", "--count", "7", "--value-size", "40", "--partition", "1", broker=b.addr)
        ck("consume", "durable", "--group", "g_durable", "--max", "12", "--partition", "0", broker=b.addr)
        b.stop()
    finally:
        b.stop()

    b2 = Broker(data, port=port)
    b2.start()
    try:
        d = json.loads(ck("topic", "describe", "durable", "--json", broker=b2.addr).stdout)
        assert d["partitions"] == 2
        assert d["partition_detail"][0]["high_watermark"] == 30
        assert d["partition_detail"][1]["high_watermark"] == 7
        # committed offset survived
        assert ck("offsets", "fetch", "--group", "g_durable", "--topic", "durable", "--partition", "0",
                  broker=b2.addr).stdout.strip() == "12"
        # resume from the committed offset: 18 remaining records, offsets 12..29
        rows = [json.loads(l) for l in ck("consume", "durable", "--group", "g_durable", "--partition", "0",
                                          "--format", "jsonl", broker=b2.addr).stdout.splitlines()]
        assert [r["offset"] for r in rows] == list(range(12, 30))
        # new writes continue from the recovered high watermark
        j = json.loads(ck("produce", "durable", "--count", "2", "--partition", "0", "--json",
                          broker=b2.addr).stdout)
        assert j["first_offset"] == 30
        assert len(ck("consume", "durable", "--partition", "0", broker=b2.addr).stdout.splitlines()) == 32
    finally:
        b2.stop()


def test_partial_record_tail_is_truncated_on_recovery(tmp_path):
    data = tmp_path / "data"
    port = free_port()
    b = Broker(data, port=port)
    b.start()
    try:
        ck("topic", "create", "crashy", "--partitions", "1", broker=b.addr)
        ck("produce", "crashy", "--count", "15", "--value-size", "30", broker=b.addr)
        b.stop()
        # simulate a torn write: garbage and a half-written record at the tail of the active log
        part_dir = data / "topics" / "crashy" / "0"
        log = sorted(part_dir.glob("*.log"))[-1]
        with open(log, "ab") as f:
            f.write(b"\x00\x00\x01\x00" + b"short-garbage")
        idx = log.with_suffix(".index")
        before_idx = idx.stat().st_size
    finally:
        b.stop()

    b2 = Broker(data, port=port)
    b2.start()
    try:
        d = json.loads(ck("topic", "describe", "crashy", "--json", broker=b2.addr).stdout)
        assert d["partition_detail"][0]["high_watermark"] == 15
        rows = [json.loads(l) for l in ck("consume", "crashy", "--format", "jsonl", broker=b2.addr).stdout.splitlines()]
        assert [r["offset"] for r in rows] == list(range(15))
        assert idx.stat().st_size == before_idx, "index rebuilt to the 15 valid records"
        # the log works again after recovery
        j = json.loads(ck("produce", "crashy", "--count", "1", "--value-size", "30", "--json", broker=b2.addr).stdout)
        assert j["first_offset"] == 15
        assert len(ck("consume", "crashy", broker=b2.addr).stdout.splitlines()) == 16
    finally:
        b2.stop()


def test_flush_and_fsync_mode(tmp_path):
    with Broker(tmp_path / "data", extra=["--fsync"]) as b:
        ck("topic", "create", "synced", "--partitions", "1", broker=b.addr)
        ck("produce", "synced", "--count", "5", "--value-size", "20", broker=b.addr)
        assert len(ck("consume", "synced", broker=b.addr).stdout.splitlines()) == 5


# ---------------------------------------------------------------------------
# Concurrency and streaming end-to-end
# ---------------------------------------------------------------------------

def test_follow_consumer_receives_stream_in_order(broker, fresh_topic):
    consumer = subprocess.Popen(
        [str(binary()), "consume", fresh_topic, "--follow", "--idle-ms", "600", "--format", "jsonl",
         "--broker", broker.addr],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(0.3)
        for chunk in range(5):
            lines = "\n".join(f"stream-{chunk}-{i}" for i in range(40)) + "\n"
            ck("produce", fresh_topic, "--batch", "20", broker=broker.addr, input=lines)
            time.sleep(0.1)
        out, err = consumer.communicate(timeout=15)
    finally:
        if consumer.poll() is None:
            consumer.kill()
    rows = [json.loads(l) for l in out.splitlines()]
    assert len(rows) == 200
    assert [r["offset"] for r in rows] == list(range(200))
    assert [r["value"] for r in rows] == [f"stream-{c}-{i}" for c in range(5) for i in range(40)]


def test_parallel_producers_keep_offsets_unique(broker, fresh_topic):
    from concurrent.futures import ThreadPoolExecutor

    def produce(p):
        lines = "\n".join(f"p{p}-{i}" for i in range(60)) + "\n"
        return ck("produce", fresh_topic, "--batch", "15", broker=broker.addr, input=lines).returncode

    with ThreadPoolExecutor(max_workers=4) as pool:
        codes = list(pool.map(produce, range(4)))
    assert codes == [0, 0, 0, 0]
    rows = [json.loads(l) for l in ck("consume", fresh_topic, "--format", "jsonl", broker=broker.addr).stdout.splitlines()]
    assert len(rows) == 240
    assert [r["offset"] for r in rows] == list(range(240)), "offsets are unique and gap-free under concurrency"
    assert len({r["value"] for r in rows}) == 240


# ---------------------------------------------------------------------------
# Wire protocol conformance (raw socket client)
# ---------------------------------------------------------------------------

def encode_str(s):
    b = s.encode()
    return struct.pack(">H", len(b)) + b


def encode_bytes(b):
    if b is None:
        return struct.pack(">i", -1)
    return struct.pack(">i", len(b)) + b


def read_exact(sock, n):
    buf = b""
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("connection closed")
        buf += chunk
    return buf


def proto_call(sock, api, payload=b"", corr=7):
    sock.sendall(struct.pack(">IHI", 6 + len(payload), api, corr) + payload)
    (length,) = struct.unpack(">I", read_exact(sock, 4))
    body = read_exact(sock, length)
    corr_out, err = struct.unpack(">Ih", body[:6])
    assert corr_out == corr
    return err, body[6:]


class RawClient:
    def __init__(self, addr):
        host, port = addr.rsplit(":", 1)
        self.sock = socket.create_connection((host, int(port)), timeout=5)

    def call(self, api, payload=b"", corr=7):
        return proto_call(self.sock, api, payload, corr)

    def close(self):
        self.sock.close()


def test_protocol_wire_format(broker):
    c = RawClient(broker.addr)
    try:
        # PING
        err, body = c.call(15)
        assert err == 0
        (slen,) = struct.unpack(">H", body[:2])
        assert body[2:2 + slen].decode().startswith("ckafka/")
        (proto,) = struct.unpack(">I", body[2 + slen:6 + slen])
        assert proto == 1

        # CREATE_TOPIC over raw frames
        payload = encode_str("wire") + struct.pack(">Iqq", 1, 0, 0)
        err, _ = c.call(3, payload)
        assert err == 0, "create topic via wire protocol"

        # PRODUCE two records: payload length must be 4 + 2+len + 4 + 4 + records
        p = encode_str("wire") + struct.pack(">iI", 0, 2)
        p += encode_bytes(b"k1") + encode_bytes(b"v1")
        p += encode_bytes(None) + encode_bytes(b"v2")
        err, body = c.call(0, p)
        assert err == 0
        base, count, part = struct.unpack(">qII", body)
        assert (base, count, part) == (0, 2, 0)

        # FETCH from 0
        err, body = c.call(1, encode_str("wire") + struct.pack(">iqI", 0, 0, 4096))
        assert err == 0
        hw, ls, n = struct.unpack(">qqI", body[:20])
        assert (hw, ls, n) == (2, 0, 2)
        pos = 20
        recs = []
        for _ in range(n):
            off, ts, klen = struct.unpack(">qqi", body[pos:pos + 20])
            pos += 20
            key = None if klen == -1 else body[pos:pos + klen]
            pos += max(klen, 0)
            (vlen,) = struct.unpack(">i", body[pos:pos + 4])
            pos += 4
            val = body[pos:pos + vlen]
            pos += vlen
            recs.append((off, key, val))
        assert recs == [(0, b"k1", b"v1"), (1, None, b"v2")]

        # LIST_OFFSETS (api 14) -> log_start, high, bytes, segments
        err, body = c.call(14, encode_str("wire") + struct.pack(">i", 0))
        assert err == 0 and len(body) == 28
        ls, hw2, nbytes, segs = struct.unpack(">qqqI", body)
        assert ls == 0 and hw2 == 2 and nbytes > 0 and segs == 1

        # DELETE_TOPIC
        err, _ = c.call(4, encode_str("wire"))
        assert err == 0
        err, _ = c.call(2, encode_str("wire"))
        assert err == 1, "UNKNOWN_TOPIC after delete"
    finally:
        c.close()


def test_protocol_negative_frames(broker):
    c = RawClient(broker.addr)
    try:
        # unknown api key
        err, _ = c.call(999)
        assert err == 9  # UNSUPPORTED
        # truncated payload for produce
        err, _ = c.call(0, encode_str("x"))
        assert err == 3  # INVALID_REQUEST or UNKNOWN_TOPIC? payload parse happens first
        # invalid request then valid request on the same connection
        err, _ = c.call(15)
        assert err == 0
        # unknown topic on fetch
        err, _ = c.call(1, encode_str("nope") + struct.pack(">iqI", 0, 0, 4096))
        assert err == 1
    finally:
        c.close()
    # a frame header claiming a giant length closes the connection without crashing the broker
    host, port = broker.addr.rsplit(":", 1)
    s = socket.create_connection((host, int(port)), timeout=5)
    s.sendall(struct.pack(">IHI", 0x7FFFFFFF, 15, 1))
    try:
        s.settimeout(2)
        s.recv(16)
    except Exception:
        pass
    s.close()
    # broker still serves other clients
    assert ck("ping", broker=broker.addr).returncode == 0
    # tiny frame length (< header) closes the connection
    s2 = socket.create_connection((host, int(port)), timeout=5)
    s2.sendall(struct.pack(">I", 2) + b"\x00\x00")
    time.sleep(0.1)
    s2.close()
    assert ck("ping", broker=broker.addr).returncode == 0


def test_protocol_group_and_offsets_over_raw_wire(broker):
    c = RawClient(broker.addr)
    try:
        ck("topic", "create", "wire2", "--partitions", "2", broker=broker.addr, check=False)
        # join group with empty member id -> broker assigns one
        err, body = c.call(5, encode_str("wg") + encode_str("") + encode_str("wire2"))
        assert err == 0
        (mlen,) = struct.unpack(">H", body[:2])
        member = body[2:2 + mlen].decode()
        assert member.startswith("member-")
        pos = 2 + mlen
        gen, mc, na = struct.unpack(">III", body[pos:pos + 12])
        assert gen >= 1 and mc == 1 and na == 2
        # heartbeat with the returned generation succeeds, a bogus generation fails
        err, _ = c.call(6, encode_str("wg") + encode_str(member) + struct.pack(">i", gen))
        assert err == 0
        err, _ = c.call(6, encode_str("wg") + encode_str(member) + struct.pack(">i", gen + 5))
        assert err == 8
        # commit and fetch offset
        err, _ = c.call(8, encode_str("wg") + encode_str("wire2") + struct.pack(">iq", 1, 42) + encode_str("m"))
        assert err == 0
        err, body = c.call(9, encode_str("wg") + encode_str("wire2") + struct.pack(">i", 1))
        assert err == 0
        (off,) = struct.unpack(">q", body[:8])
        assert off == 42
        # leave
        err, _ = c.call(7, encode_str("wg") + encode_str(member))
        assert err == 0
        # delete group
        err, _ = c.call(12, encode_str("wg"))
        assert err == 0
        ck("topic", "delete", "wire2", broker=broker.addr, check=False)
    finally:
        c.close()
