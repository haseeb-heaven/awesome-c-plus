#!/usr/bin/env python3
"""Benchmark rivet-actors: RPC latency/throughput, durability cost, timer rate.

Usage:
    python3 benchmarks/rivet-actors/bench.py [--messages 2000] [--write]

--write refreshes benchmarks/rivet-actors/results.md from the measured numbers.
"""
import argparse
import json
import os
import platform
import socket
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "compilers-infra" / "rivet-actors"
BIN = PROJECT / "bin" / "rivet-actors"
RESULTS = Path(__file__).resolve().parent / "results.md"

SCRIPT = """
actor counter
    field count = 0
    field label = "counter"
    on "inc": add count 1
    on "get": reply
"""

TIMER_SCRIPT = """
actor ticker
    field ticks = 0
    on "tick": add ticks 1
    timer "tick" every 20
"""


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk/bin") + os.pathsep + env.get("PATH", "")
    subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Runtime:
    def __init__(self, script_path, data_dir):
        self.port = free_port()
        self.proc = subprocess.Popen(
            [str(BIN), "run", str(script_path), "--port", str(self.port), "--data", str(data_dir)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.ready = self.wait_ready()

    def wait_ready(self, timeout=5.0):
        t0 = time.perf_counter()
        while time.perf_counter() - t0 < timeout:
            if self.proc.poll() is not None:
                raise RuntimeError("runtime exited early")
            try:
                with socket.create_connection(("127.0.0.1", self.port), timeout=0.2) as s:
                    s.sendall(b'{"op":"stats"}\n')
                    if s.recv(4096):
                        return time.perf_counter() - t0
            except OSError:
                time.sleep(0.005)
        raise RuntimeError("runtime did not start")

    def stop(self):
        try:
            with socket.create_connection(("127.0.0.1", self.port), timeout=1) as s:
                s.sendall(b'{"op":"stop"}\n')
                s.recv(4096)
        except OSError:
            pass
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()


def bench_messages(port, n):
    with socket.create_connection(("127.0.0.1", port), timeout=10) as s:
        f = s.makefile("r")
        lat = []
        payload = b'{"op":"send","actor":"counter","msg":"inc"}\n'
        t0 = time.perf_counter()
        for _ in range(n):
            a = time.perf_counter()
            s.sendall(payload)
            f.readline()
            lat.append(time.perf_counter() - a)
        total = time.perf_counter() - t0
    return total, lat


def bench_connect_per_call(port, n):
    lat = []
    for _ in range(n):
        a = time.perf_counter()
        with socket.create_connection(("127.0.0.1", port), timeout=5) as s:
            s.sendall(b'{"op":"get","actor":"counter"}\n')
            s.recv(4096)
        lat.append(time.perf_counter() - a)
    return lat


def bench_cli_send(port, n):
    lat = []
    for _ in range(n):
        a = time.perf_counter()
        subprocess.run([str(BIN), "send", str(port), "counter", "inc"], capture_output=True, check=True)
        lat.append(time.perf_counter() - a)
    return lat


class PyBaseline:
    """A minimal Python JSON-lines server that does the same counter increment.

    It is not an actor runtime (no mailboxes, timers or durability) — it is the
    reference point for "what does the language runtime cost per message".
    """
    def __init__(self, log_path):
        self.port = free_port()
        self.stop_flag = False
        self.lat = []
        self.log_path = log_path
        self.sock = socket.socket()
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", self.port))
        self.sock.listen(8)
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def serve(self):
        state = {"count": 0}
        log = os.open(self.log_path, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o644)
        self.sock.settimeout(0.2)
        while not self.stop_flag:
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with conn:
                f = conn.makefile("r")
                for line in f:
                    req = json.loads(line)
                    if req.get("op") == "send":
                        state["count"] += 1
                        # like rivet-actors, persist the new state before replying
                        os.write(log, (json.dumps({"msg": "inc", "state": state}) + "\n").encode())
                    conn.sendall((json.dumps({"ok": True, "actor": "counter", "state": state}) + "\n").encode())

    def close(self):
        self.stop_flag = True
        try:
            self.sock.close()
        except OSError:
            pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--messages", type=int, default=2000)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    ensure_binary()

    tmp = Path(tempfile.mkdtemp(prefix="rivet-bench-"))
    script = tmp / "counter.rvt"
    script.write_text(SCRIPT)
    data = tmp / "data"

    rt = Runtime(script, data)
    cold_ready = rt.ready
    n = args.messages
    total, lat = bench_messages(rt.port, n)
    per_conn = bench_connect_per_call(rt.port, 200)
    cli_lat = bench_cli_send(rt.port, 25)
    rt.stop()

    # replay: restart with the n-entry log that was just written
    log_entries = len((data / "counter.jsonl").read_text().splitlines())
    rt2 = Runtime(script, data)
    replay_ready = rt2.ready
    got = None
    with socket.create_connection(("127.0.0.1", rt2.port), timeout=5) as s:
        s.sendall(b'{"op":"get","actor":"counter"}\n')
        got = json.loads(s.recv(4096))
    rt2.stop()

    # timer rate
    timer_script = tmp / "timer.rvt"
    timer_script.write_text(TIMER_SCRIPT)
    rt3 = Runtime(timer_script, tmp / "data-timer")
    time.sleep(0.2)
    with socket.create_connection(("127.0.0.1", rt3.port), timeout=5) as s:
        s.sendall(b'{"op":"get","actor":"ticker"}\n')
        before = json.loads(s.recv(4096))["state"]["ticks"]
    time.sleep(1.0)
    with socket.create_connection(("127.0.0.1", rt3.port), timeout=5) as s:
        s.sendall(b'{"op":"get","actor":"ticker"}\n')
        after = json.loads(s.recv(4096))["state"]["ticks"]
    rt3.stop()

    # Python baseline: same messages over one connection
    base = PyBaseline(str(tmp / "py-baseline.jsonl"))
    btotal, blat = bench_messages(base.port, n)
    base.close()

    lines = []
    lines.append("## rivet-actors benchmark\n")
    lines.append(f"- Host: {platform.machine()} / macOS {platform.mac_ver()[0]} / Python {platform.python_version()}")
    lines.append(f"- {n} `send` messages on one persistent connection, 200 connect-per-call GETs, 1.0 s timer window\n")
    lines.append("| Measurement | value |")
    lines.append("| --- | ---: |")
    lines.append(f"| Throughput (one persistent connection) | {n / total:,.0f} msg/s |")
    lines.append(f"| Per-message median latency | {statistics.median(lat) * 1e6:,.0f} µs |")
    lines.append(f"| Per-message p99 latency | {sorted(lat)[int(len(lat) * 0.99)] * 1e6:,.0f} µs |")
    lines.append(f"| GET with a fresh TCP connection (median) | {statistics.median(per_conn) * 1e6:,.0f} µs |")
    lines.append(f"| CLI `rivet-actors send` incl. process startup (median) | {statistics.median(cli_lat) * 1000:,.1f} ms |")
    lines.append(f"| Cold start: spawn -> first RPC reply | {cold_ready * 1000:,.1f} ms |")
    lines.append(f"| Restart with {log_entries:,}-entry log: spawn -> first RPC reply | {replay_ready * 1000:,.1f} ms |")
    lines.append(f"| State after replay | count = {got['state']['count']} |")
    lines.append(f"| 20 ms timer: ticks in ~1.0 s | {after - before} |")
    lines.append(f"| Baseline: Python JSON-lines server with the same per-message file append | {n / btotal:,.0f} msg/s |")
    lines.append("")
    ratio = (n / total) / (n / btotal)
    verdict = (f"C+ runtime is {ratio:.1f}x the message throughput" if ratio >= 1 else
               f"C+ runtime reaches {ratio:.1f}x the message throughput")
    lines.append(f"- {verdict} of the minimal Python server doing the same work "
                 f"(median latency {statistics.median(lat) * 1e6:,.0f} µs vs "
                 f"{statistics.median(blat) * 1e6:,.0f} µs). The Python server is a bare loop with "
                 f"no mailboxes, timers or scheduling; the gap is the price of the actor machinery.")
    lines.append("- Every message is appended to the actor's `.jsonl` log with write() before the reply is sent; "
                 "the log survives process crashes (no fsync, so a power loss can drop the tail).")
    lines.append("")
    out = "\n".join(lines)
    print(out)
    if args.write:
        header = ("# rivet-actors — measured results\n\n"
                  "Generated by `python3 benchmarks/rivet-actors/bench.py --write`.\n"
                  "Numbers are from a single run on the machine named below; re-run to refresh.\n\n")
        RESULTS.write_text(header + out)
        print(f"wrote {RESULTS}")


if __name__ == "__main__":
    main()
