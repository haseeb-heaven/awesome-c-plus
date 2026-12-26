#!/usr/bin/env python3
"""Benchmarks for ckafka (broker + CLI + wire protocol).

Measured on this machine (Apple M2, macOS arm64) against a broker running on
127.0.0.1 with a temp data directory. Zero network, no dependencies.

Usage:
    python3 benchmarks/ckafka/bench.py [--messages N] [--value-size S] [--json]
"""
import argparse
import json
import os
import shutil
import socket
import statistics
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "ckafka"
BIN = PROJECT / "bin" / "ckafka"


def ensure_binary():
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    return BIN


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def ck(*args, broker=None, input=None, stdout=subprocess.PIPE, timeout=600):
    argv = [str(BIN)] + [str(a) for a in args]
    if broker:
        argv += ["--broker", broker]
    return subprocess.run(argv, stdout=stdout, stderr=subprocess.PIPE, text=True, input=input, timeout=timeout)


class RawClient:
    """Minimal synchronous protocol client for latency measurements."""

    def __init__(self, addr):
        host, port = addr.rsplit(":", 1)
        self.sock = socket.create_connection((host, int(port)), timeout=10)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.corr = 0

    def call(self, api, payload=b""):
        self.corr += 1
        self.sock.sendall(struct.pack(">IHI", 6 + len(payload), api, self.corr) + payload)
        head = self._read(4)
        (length,) = struct.unpack(">I", head)
        body = self._read(length)
        corr, err = struct.unpack(">Ih", body[:6])
        assert corr == self.corr and err == 0, f"corr={corr} err={err}"
        return body[6:]

    def _read(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("closed")
            buf += chunk
        return buf

    def produce_one(self, topic, value):
        t = topic.encode()
        payload = struct.pack(">H", len(t)) + t + struct.pack(">iI", 0, 1)
        payload += struct.pack(">i", -1) + struct.pack(">i", len(value)) + value
        return self.call(0, payload)

    def fetch(self, topic, offset, max_bytes=64):
        t = topic.encode()
        payload = struct.pack(">H", len(t)) + t + struct.pack(">iqI", 0, offset, max_bytes)
        return self.call(1, payload)

    def close(self):
        self.sock.close()


def percentile(values, p):
    if not values:
        return 0.0
    values = sorted(values)
    k = min(len(values) - 1, max(0, int(round((p / 100.0) * (len(values) - 1)))))
    return values[k]


def start_broker(data_dir, port):
    proc = subprocess.Popen(
        [str(BIN), "serve", "--data", str(data_dir), "--port", str(port), "--host", "127.0.0.1",
         "--segment-bytes", str(64 * 1024 * 1024)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    addr = f"127.0.0.1:{port}"
    deadline = time.time() + 8
    while time.time() < deadline:
        r = subprocess.run([str(BIN), "ping", "--broker", addr], capture_output=True, text=True)
        if r.returncode == 0:
            return proc, addr
        time.sleep(0.05)
    raise RuntimeError("broker did not start")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--messages", type=int, default=100000)
    ap.add_argument("--value-size", type=int, default=256)
    ap.add_argument("--batch", type=int, default=500)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    ensure_binary()

    tmp = Path(tempfile.mkdtemp(prefix="ckafka-bench-"))
    port = free_port()
    proc, addr = start_broker(tmp, port)
    results = {}
    try:
        subprocess.run([str(BIN), "topic", "create", "bench", "--partitions", "1", "--broker", addr],
                       check=True, capture_output=True)
        total_bytes = args.messages * args.value_size

        # 1. batched produce throughput (CLI, end to end)
        t0 = time.perf_counter()
        r = ck("produce", "bench", "--count", args.messages, "--value-size", args.value_size,
               "--batch", args.batch, "--quiet", broker=addr)
        t_prod = time.perf_counter() - t0
        assert r.returncode == 0, r.stderr
        results["produce"] = {
            "messages": args.messages, "value_size": args.value_size, "batch": args.batch,
            "seconds": t_prod, "msg_per_sec": args.messages / t_prod,
            "mib_per_sec": total_bytes / t_prod / (1024 * 1024),
        }

        # 2. consume throughput (CLI, end to end, output discarded)
        t0 = time.perf_counter()
        r = ck("consume", "bench", "--quiet", broker=addr, stdout=subprocess.DEVNULL)
        t_cons = time.perf_counter() - t0
        assert r.returncode == 0, r.stderr
        results["consume"] = {
            "messages": args.messages, "seconds": t_cons,
            "msg_per_sec": args.messages / t_cons,
            "mib_per_sec": total_bytes / t_cons / (1024 * 1024),
        }

        # 3. consumer-group consume throughput (join + commit + leave)
        r = ck("produce", "bench", "--count", args.messages, "--value-size", args.value_size,
               "--batch", args.batch, "--quiet", broker=addr)
        t0 = time.perf_counter()
        r = ck("consume", "bench", "--group", "bench-group", "--quiet", broker=addr, stdout=subprocess.DEVNULL)
        t_grp = time.perf_counter() - t0
        assert r.returncode == 0, r.stderr
        results["group_consume"] = {
            "messages": args.messages, "seconds": t_grp,
            "msg_per_sec": args.messages / t_grp,
        }

        # 4. single-record produce latency (wire protocol, persistent connection)
        client = RawClient(addr)
        lat = []
        value = b"x" * args.value_size
        for _ in range(300):
            t0 = time.perf_counter()
            client.produce_one("bench", value)
            lat.append((time.perf_counter() - t0) * 1e6)
        results["produce_latency_us"] = {
            "samples": len(lat), "p50": statistics.median(lat),
            "p95": percentile(lat, 95), "p99": percentile(lat, 99), "max": max(lat),
        }

        # 5. fetch latency for a single-record read (wire protocol, max_bytes=64 forces one record)
        hw = args.messages * 2
        flat = []
        for i in range(300):
            off = (hw - 1) - i
            t0 = time.perf_counter()
            client.fetch("bench", off)
            flat.append((time.perf_counter() - t0) * 1e6)
        results["fetch_latency_us"] = {
            "samples": len(flat), "max_bytes": 64, "p50": statistics.median(flat),
            "p95": percentile(flat, 95), "p99": percentile(flat, 99), "max": max(flat),
        }
        client.close()

        # 6. raw file-append baseline: same payload bytes written to a plain local file
        raw_path = tmp / "raw-append.bin"
        payload = b"y" * args.value_size
        t0 = time.perf_counter()
        with open(raw_path, "wb") as f:
            for _ in range(args.messages):
                f.write(payload)
        t_raw = time.perf_counter() - t0
        results["raw_file_append_baseline"] = {
            "messages": args.messages, "seconds": t_raw,
            "msg_per_sec": args.messages / t_raw,
            "mib_per_sec": total_bytes / t_raw / (1024 * 1024),
        }
        results["ratio_vs_raw_append"] = results["produce"]["msg_per_sec"] / results["raw_file_append_baseline"]["msg_per_sec"]

        # disk footprint of the log for this data set
        part_dir = tmp / "topics" / "bench" / "0"
        log_bytes = sum(p.stat().st_size for p in part_dir.glob("*.log"))
        idx_bytes = sum(p.stat().st_size for p in part_dir.glob("*.index"))
        results["storage"] = {"log_bytes": log_bytes, "index_bytes": idx_bytes, "payload_bytes": total_bytes}
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        shutil.rmtree(tmp, ignore_errors=True)

    if args.json:
        print(json.dumps(results, indent=2))
        return
    p = results["produce"]
    c = results["consume"]
    g = results["group_consume"]
    raw = results["raw_file_append_baseline"]
    pl = results["produce_latency_us"]
    fl = results["fetch_latency_us"]
    print(f"ckafka benchmark: {args.messages} messages x {args.value_size} bytes, batch {args.batch}")
    print(f"  produce (CLI, batched)   : {p['seconds']:.3f} s  {p['msg_per_sec']:,.0f} msg/s  {p['mib_per_sec']:.1f} MiB/s")
    print(f"  consume (CLI)            : {c['seconds']:.3f} s  {c['msg_per_sec']:,.0f} msg/s  {c['mib_per_sec']:.1f} MiB/s")
    print(f"  consume (consumer group) : {g['seconds']:.3f} s  {g['msg_per_sec']:,.0f} msg/s")
    print(f"  produce latency (1 msg)  : p50 {pl['p50']:.0f} us  p95 {pl['p95']:.0f} us  p99 {pl['p99']:.0f} us")
    print(f"  fetch latency (1 record) : p50 {fl['p50']:.0f} us  p95 {fl['p95']:.0f} us  p99 {fl['p99']:.0f} us  (max_bytes=64)")
    print(f"  raw file append baseline : {raw['msg_per_sec']:,.0f} msg/s  {raw['mib_per_sec']:.1f} MiB/s")
    print(f"  produce vs raw append    : {results['ratio_vs_raw_append'] * 100:.1f}%")
    print(f"  storage                  : {results['storage']['log_bytes']:,} B log + {results['storage']['index_bytes']:,} B index "
          f"for {results['storage']['payload_bytes']:,} B payload")


if __name__ == "__main__":
    main()
