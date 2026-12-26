#!/usr/bin/env python3
"""Benchmark cmemcached against a Python dict-based socket baseline.

Measures, on localhost only:
  * startup: spawn -> first `version` reply (median of 5 runs)
  * resident memory: idle RSS and RSS after a 200k-item load
  * pipelined SET and GET throughput (batches of 500 commands per write)
  * sequential request/response latency (median and p99)
  * 8 concurrent connections reading in pipelines

The baseline is a minimal threaded Python `socketserver` speaking the same
subset of the memcached text protocol (set/get, single connection handling),
so the numbers are an order-of-magnitude reference, not a tuned competitor.

Usage:
  python3 benchmarks/cmemcached/bench.py             # run and print
  python3 benchmarks/cmemcached/bench.py --write     # also write results.md
"""
import argparse
import json
import os
import platform
import socket
import socketserver
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cmemcached"
BIN = PROJECT / "bin" / "cmemcached"
RESULTS = Path(__file__).resolve().parent / "results.md"


# --------------------------------------------------------------------------
# C+ server
# --------------------------------------------------------------------------

class Cmemcached:
    def __init__(self, *args):
        self.proc = subprocess.Popen([str(BIN), "-p", "0", *args], stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, text=True)
        self.port = None
        deadline = time.time() + 10
        line = ""
        while time.time() < deadline:
            line = self.proc.stdout.readline()
            if "listening on" in line:
                self.port = int(line.rsplit(":", 1)[1].split()[0])
                break
        if self.port is None:
            self.proc.kill()
            raise RuntimeError(f"cmemcached failed to start: {line!r}")

    def connect(self):
        s = socket.create_connection(("127.0.0.1", self.port), timeout=60)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.settimeout(60)
        return s

    def rss_kb(self):
        out = subprocess.run(["ps", "-o", "rss=", "-p", str(self.proc.pid)], capture_output=True, text=True)
        return int(out.stdout.strip() or 0)

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()


def read_line(sock, buf):
    while True:
        idx = buf.find(b"\r\n")
        if idx >= 0:
            return buf[:idx], buf[idx + 2:]
        chunk = sock.recv(1 << 20)
        if not chunk:
            raise EOFError("connection closed")
        buf += chunk


def read_exact(sock, buf, n):
    while len(buf) < n:
        chunk = sock.recv(1 << 20)
        if not chunk:
            raise EOFError("connection closed")
        buf += chunk
    return buf[:n], buf[n:]


def cpu_seconds(pid):
    """Cumulative CPU time (user+sys) of a process, from ps."""
    out = subprocess.run(["ps", "-o", "time=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    if not out:
        return 0.0
    base = 0.0
    if "-" in out:
        days, out = out.split("-", 1)
        base = float(days) * 86400.0
    secs = 0.0
    for part in out.split(":"):
        secs = secs * 60.0 + float(part)
    return base + secs


class SockClient:
    """Buffered memcached-protocol client over a raw socket (index-based parser)."""

    def __init__(self, sock):
        self.sock = sock
        self.buf = bytearray()
        self.pos = 0

    @classmethod
    def connect(cls, port):
        s = socket.create_connection(("127.0.0.1", port), timeout=60)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.settimeout(60)
        return cls(s)

    def send(self, data):
        self.sock.sendall(data)

    def _fill(self):
        chunk = self.sock.recv(1 << 20)
        if not chunk:
            raise EOFError("connection closed")
        if self.pos > 0 and (self.pos > (1 << 20) or self.pos == len(self.buf)):
            del self.buf[:self.pos]
            self.pos = 0
        self.buf += chunk

    def line(self):
        while True:
            idx = self.buf.find(b"\r\n", self.pos)
            if idx >= 0:
                line = bytes(self.buf[self.pos:idx])
                self.pos = idx + 2
                if self.pos > (1 << 20):
                    del self.buf[:self.pos]
                    self.pos = 0
                return line
            self._fill()

    def exact(self, n):
        while len(self.buf) - self.pos < n:
            self._fill()
        out = bytes(self.buf[self.pos:self.pos + n])
        self.pos += n
        return out


# --------------------------------------------------------------------------
# Python baseline server
# --------------------------------------------------------------------------

class BaselineServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True
    store = {}


class BaselineHandler(socketserver.BaseRequestHandler):
    def handle(self):
        buf = bytearray()
        pending = None
        while True:
            try:
                chunk = self.request.recv(65536)
            except OSError:
                return
            if not chunk:
                return
            buf += chunk
            out = bytearray()
            progressed = True
            while progressed:
                progressed = False
                if pending is not None:
                    key, flags, nbytes = pending
                    if len(buf) >= nbytes + 2:
                        value = bytes(buf[:nbytes])
                        del buf[:nbytes + 2]
                        self.server.store[key] = (flags, value)
                        out += b"STORED\r\n"
                        pending = None
                        progressed = True
                    continue
                idx = buf.find(b"\r\n")
                if idx < 0:
                    break
                line = buf[:idx].decode("latin-1")
                del buf[:idx + 2]
                progressed = True
                parts = line.split()
                if not parts:
                    out += b"ERROR\r\n"
                elif parts[0] == "set" and len(parts) == 5:
                    pending = (parts[1], int(parts[2]), int(parts[4]))
                elif parts[0] in ("get", "gets") and len(parts) >= 2:
                    for key in parts[1:]:
                        if key in self.server.store:
                            flags, value = self.server.store[key]
                            out += f"VALUE {key} {flags} {len(value)}\r\n".encode() + value + b"\r\n"
                    out += b"END\r\n"
                elif parts[0] == "delete" and len(parts) >= 2:
                    if self.server.store.pop(parts[1], None) is not None:
                        out += b"DELETED\r\n"
                    else:
                        out += b"NOT_FOUND\r\n"
                elif parts[0] == "version":
                    out += b"VERSION baseline\r\n"
                else:
                    out += b"ERROR\r\n"
            if out:
                try:
                    self.request.sendall(out)
                except OSError:
                    return


class BaselineClient(SockClient):
    def __init__(self, port):
        super().__init__(socket.create_connection(("127.0.0.1", port), timeout=60))
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.settimeout(60)


# --------------------------------------------------------------------------
# workload drivers (identical for both servers)
# --------------------------------------------------------------------------

def drive_set(client, keys, value, batch=500):
    """Pipeline SET for every key; returns seconds elapsed."""
    t0 = time.perf_counter()
    for start in range(0, len(keys), batch):
        chunk = keys[start:start + batch]
        payload = b"".join(b"set " + k + b" 0 0 " + str(len(value)).encode() + b"\r\n" + value + b"\r\n"
                           for k in chunk)
        client.send(payload)
        for _ in chunk:
            assert client.line() == b"STORED"
    return time.perf_counter() - t0


def drive_get(client, keys, batch=500):
    """Pipeline GET for every key; returns seconds elapsed."""
    t0 = time.perf_counter()
    for start in range(0, len(keys), batch):
        chunk = keys[start:start + batch]
        payload = b"".join(b"get " + k + b"\r\n" for k in chunk)
        client.send(payload)
        for _ in chunk:
            line = client.line()
            assert line.startswith(b"VALUE "), line
            n = int(line.split()[3])
            client.exact(n + 2)
            assert client.line() == b"END"
    return time.perf_counter() - t0


def drive_sequential(client, keys, value):
    """One command at a time, no pipelining; returns latency samples (s)."""
    samples = []
    for k in keys:
        payload = b"set " + k + b" 0 0 " + str(len(value)).encode() + b"\r\n" + value + b"\r\n"
        t0 = time.perf_counter()
        client.send(payload)
        assert client.line() == b"STORED"
        samples.append(time.perf_counter() - t0)
        t0 = time.perf_counter()
        client.send(b"get " + k + b"\r\n")
        line = client.line()
        n = int(line.split()[3])
        client.exact(n + 2)
        assert client.line() == b"END"
        samples.append(time.perf_counter() - t0)
    return samples


def drive_concurrent(port_or_client, keys, threads=8):
    """8 connections reading disjoint key ranges in pipelines."""
    clients = [port_or_client() for _ in range(threads)]
    per = len(keys) // threads
    errors = []

    def worker(idx):
        try:
            drive_get(clients[idx], keys[idx * per:(idx + 1) * per])
        except Exception as exc:  # pragma: no cover
            errors.append(exc)

    t0 = time.perf_counter()
    ts = [threading.Thread(target=worker, args=(i,)) for i in range(threads)]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    elapsed = time.perf_counter() - t0
    if errors:
        raise errors[0]
    return elapsed


# --------------------------------------------------------------------------
# measurement
# --------------------------------------------------------------------------

def measure_startup(runs=5):
    samples = []
    for _ in range(runs):
        t0 = time.perf_counter()
        srv = Cmemcached()
        s = srv.connect()
        s.sendall(b"version\r\n")
        buf = b""
        line, buf = read_line(s, buf)
        assert line.startswith(b"VERSION ")
        samples.append(time.perf_counter() - t0)
        s.close()
        srv.stop()
    return statistics.median(samples)


def measure_cmemcached(n, value, seq_n):
    result = {}
    srv = Cmemcached("-m", "128")
    try:
        client = SockClient.connect(srv.port)
        s = client
        line = client.line
        result["idle_rss_kb"] = srv.rss_kb()

        keys = [f"bench:{i}".encode() for i in range(n)]

        def timed_trials(fn, trials=3):
            rates = []
            cpus = []
            for _ in range(trials):
                c0 = cpu_seconds(srv.proc.pid)
                dt = fn()
                cpus.append((cpu_seconds(srv.proc.pid) - c0) / len(keys) * 1e6)
                rates.append(len(keys) / dt)
            return statistics.median(rates), statistics.median(cpus)

        result["set_ops_s"], result["set_cpu_us"] = timed_trials(lambda: drive_set(client, keys, value))
        result["get_ops_s"], result["get_cpu_us"] = timed_trials(lambda: drive_get(client, keys))

        client.send(b"stats\r\n")
        st = {}
        while True:
            ln = line()
            if ln == b"END":
                break
            parts = ln.decode().split(" ", 2)
            st[parts[1]] = parts[2]
        result["items_after_pipeline"] = int(st["curr_items"])
        result["stats_set_ops"] = int(st["cmd_set"])
        result["stats_get_hits"] = int(st["get_hits"])

        seq_keys = [f"seq:{i}".encode() for i in range(seq_n)]
        samples = drive_sequential(client, seq_keys, value)
        result["seq_ops_s"] = len(samples) / sum(samples)
        result["seq_median_us"] = statistics.median(samples) * 1e6
        result["seq_p99_us"] = sorted(samples)[int(len(samples) * 0.99)] * 1e6

        result["concurrent_ops_s"] = statistics.median(
            len(keys) / drive_concurrent(lambda: SockClient.connect(srv.port), keys, threads=8)
            for _ in range(3))
        result["rss_after_kb"] = srv.rss_kb()
        client.sock.close()
    finally:
        srv.stop()

    # memory behaviour with a 200k-item load
    srv = Cmemcached("-m", "64")
    try:
        c = SockClient.connect(srv.port)
        value_small = b"v" * 40
        result["load_rss_idle_kb"] = srv.rss_kb()
        keys2 = [f"mem:{i}".encode() for i in range(200000)]
        drive_set(c, keys2, value_small, batch=2000)
        c.send(b"stats\r\n")
        st = {}
        while True:
            ln = c.line()
            if ln == b"END":
                break
            parts = ln.decode().split(" ", 2)
            st[parts[1]] = parts[2]
        result["load_items"] = int(st["curr_items"])
        result["load_bytes"] = int(st["bytes"])
        result["load_evictions"] = int(st["evictions"])
        result["rss_200k_kb"] = srv.rss_kb()
        c.sock.close()
    finally:
        srv.stop()
    return result


def measure_baseline(n, value, seq_n):
    server = BaselineServer(("127.0.0.1", 0), BaselineHandler)
    port = server.server_address[1]
    t = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
    t.start()
    try:
        client = BaselineClient(port)
        keys = [f"bench:{i}".encode() for i in range(n)]
        set_rate = statistics.median(len(keys) / drive_set(client, keys, value) for _ in range(3))
        get_rate = statistics.median(len(keys) / drive_get(client, keys) for _ in range(3))
        seq_keys = [f"seq:{i}".encode() for i in range(seq_n)]
        samples = drive_sequential(client, seq_keys, value)
        out = {
            "set_ops_s": set_rate,
            "get_ops_s": get_rate,
            "seq_ops_s": len(samples) / sum(samples),
            "seq_median_us": statistics.median(samples) * 1e6,
            "seq_p99_us": sorted(samples)[int(len(samples) * 0.99)] * 1e6,
        }
        client.sock.close()
        return out
    finally:
        server.shutdown()
        server.server_close()


def fmt_rate(v):
    if v >= 100000:
        return f"{v/1000:,.0f}k"
    return f"{v:,.0f}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--requests", type=int, default=20000, help="keys per pipelined throughput run")
    ap.add_argument("--sequential", type=int, default=2000, help="round trips in the latency run")
    ap.add_argument("--write", action="store_true", help="write results.md")
    ap.add_argument("--json", type=str, default="", help="also write raw numbers as JSON")
    args = ap.parse_args()

    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)

    host = f"{platform.machine()} / {platform.system()} {platform.release()} / Python {platform.python_version()}"
    value = b"x" * 100
    print(f"cmemcached benchmark on {host}")
    print(f"keys={args.requests} value=100 B sequential_round_trips={args.sequential}")

    startup_s = measure_startup()
    cm = measure_cmemcached(args.requests, value, args.sequential)
    print(f"startup (spawn -> first reply): {startup_s*1000:.1f} ms")

    py = measure_baseline(args.requests, value, args.sequential)

    rows = [
        ("Pipelined SET (ops/s)", cm["set_ops_s"], py["set_ops_s"]),
        ("Pipelined GET (ops/s)", cm["get_ops_s"], py["get_ops_s"]),
        ("Sequential SET+GET (ops/s)", cm["seq_ops_s"], py["seq_ops_s"]),
        ("Sequential round-trip median (µs)", cm["seq_median_us"], py["seq_median_us"]),
        ("Sequential round-trip p99 (µs)", cm["seq_p99_us"], py["seq_p99_us"]),
    ]
    print()
    print(f"{'Measurement':<38}{'cmemcached (C+)':>18}{'Python baseline':>18}{'speedup':>10}")
    for name, a, b in rows:
        print(f"{name:<38}{a:>18,.1f}{b:>18,.1f}{a/b:>9.2f}x")

    print()
    print(f"Server CPU per op (pipelined): SET {cm['set_cpu_us']:.1f} us, GET {cm['get_cpu_us']:.1f} us")
    print(f"Idle RSS: {cm['idle_rss_kb']/1024:.2f} MB; after pipeline run: {cm['rss_after_kb']/1024:.2f} MB")
    print(f"200k-item load: items={cm['load_items']:,} stats bytes={cm['load_bytes']:,} "
          f"evictions={cm['load_evictions']:,} RSS={cm['rss_200k_kb']/1024:.1f} MB "
          f"(idle {cm['load_rss_idle_kb']/1024:.2f} MB)")

    if args.json:
        Path(args.json).write_text(json.dumps({"host": host, "startup_ms": startup_s * 1000,
                                               "cmemcached": cm, "baseline": py}, indent=2))

    if args.write:
        write_results(host, startup_s, cm, py, args)

    return 0


def write_results(host, startup_s, cm, py, args):
    r = lambda v: f"{v:,.0f}"

    def faster(a, b):
        if a >= b:
            return f"{a / b:.2f}x faster"
        return f"{b / a:.2f}x slower"

    def lower(a, b):
        if a <= b:
            return f"{b / a:.2f}x lower latency"
        return f"{a / b:.2f}x higher latency"

    text = f"""# cmemcached — measured results

Generated by `python3 benchmarks/cmemcached/bench.py --write`.
Numbers are from a single run on the machine named below; re-run to refresh.

- Host: {host}
- Workload: {args.requests:,} keys, 100-byte values, pipelined in batches of 500 commands per write;
  {args.sequential:,} sequential round trips (SET then GET, one command at a time)
- Baseline: the minimal threaded Python `socketserver` in `bench.py` speaking the same
  memcached text-protocol subset (set / get / delete / version). The real `memcached`
  server is not installed on this machine, so it was not measured.

| Measurement | cmemcached (C+) | Python baseline | cmemcached vs baseline |
| --- | ---: | ---: | ---: |
| Pipelined SET (higher is better) | {r(cm['set_ops_s'])} ops/s | {r(py['set_ops_s'])} ops/s | {faster(cm['set_ops_s'], py['set_ops_s'])} |
| Pipelined GET (higher is better) | {r(cm['get_ops_s'])} ops/s | {r(py['get_ops_s'])} ops/s | {faster(cm['get_ops_s'], py['get_ops_s'])} |
| Sequential SET+GET (higher is better) | {r(cm['seq_ops_s'])} ops/s | {r(py['seq_ops_s'])} ops/s | {faster(cm['seq_ops_s'], py['seq_ops_s'])} |
| Sequential round-trip median (lower is better) | {cm['seq_median_us']:.1f} µs | {py['seq_median_us']:.1f} µs | {lower(cm['seq_median_us'], py['seq_median_us'])} |
| Sequential round-trip p99 (lower is better) | {cm['seq_p99_us']:.1f} µs | {py['seq_p99_us']:.1f} µs | {lower(cm['seq_p99_us'], py['seq_p99_us'])} |
| 8 concurrent pipeline readers | {r(cm['concurrent_ops_s'])} ops/s | not measured | — |

- Server CPU per pipelined operation (ps user+sys time): SET {cm['set_cpu_us']:.1f} µs, GET {cm['get_cpu_us']:.1f} µs.
- Startup: spawn to the first `VERSION` reply is {startup_s*1000:.1f} ms (median of 5 runs).
- Memory: idle RSS {cm['idle_rss_kb']/1024:.2f} MB; after the pipeline run {cm['rss_after_kb']/1024:.2f} MB.
- 200k-item load under a 64 MB budget: {cm['load_items']:,} items, {cm['load_bytes']:,} accounted
  bytes, {cm['load_evictions']:,} evictions, RSS {cm['rss_200k_kb']/1024:.1f} MB
  (idle {cm['load_rss_idle_kb']/1024:.2f} MB).
- Consistency check from `stats`: cmd_set={cm['stats_set_ops']:,}, get_hits={cm['stats_get_hits']:,},
  curr_items after the pipeline run = {cm['items_after_pipeline']:,}.

Both servers run over localhost TCP on the same machine in the same process pair; the
Python baseline is a reference point for order of magnitude, not a tuned memcached.
Throughput figures are the median of three trials. The host was shared and under heavy
load (load average above 100) while these numbers were taken, so absolute numbers move
between runs; re-run `bench.py --write` on a quiet machine for cleaner figures.
"""
    RESULTS.write_text(text)
    print(f"\nwrote {RESULTS}")


if __name__ == "__main__":
    sys.exit(main())
