#!/usr/bin/env python3
"""Benchmark credis against a real redis-server with the same client tooling.

Primary measurement: the official `redis-benchmark` driving both servers with
identical flags (50 clients, 16-deep pipelining, 100k requests per workload).
Secondary measurement: a pure-Python single-connection latency probe (PING RTT
and sequential/pipelined SET throughput) that works even without redis-benchmark.

Usage:
    python3 benchmarks/credis/bench.py [--n 100000] [--clients 50] [--pipeline 16] [--json out.json]
"""
import argparse
import json
import os
import shutil
import socket
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "apps", "credis", "bin", "credis")

WORKLOADS = ["set", "get", "incr", "lpush", "lpop", "sadd", "hset", "zadd"]


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=os.path.join(ROOT, "apps", "credis"), check=True,
                       stdout=subprocess.DEVNULL)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def wait_port(port, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=0.3)
            s.close()
            return True
        except OSError:
            time.sleep(0.02)
    return False


class Proc:
    def __init__(self, args, port):
        self.proc = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.port = port
        if not wait_port(port):
            raise RuntimeError("server did not start: %r" % (args,))

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()


def start_credis():
    port = free_port()
    d = tempfile.mkdtemp(prefix="credis-bench-")
    p = Proc([BIN, "--port", str(port), "--dir", d], port)
    p.dir = d
    return p


def start_redis():
    port = free_port()
    d = tempfile.mkdtemp(prefix="redis-bench-")
    p = Proc(["redis-server", "--port", str(port), "--bind", "127.0.0.1", "--save", "", "--appendonly", "no",
              "--dir", d, "--loglevel", "warning"], port)
    p.dir = d
    return p


def redis_benchmark(port, n, clients, pipeline):
    """Run redis-benchmark -q and return {workload: ops_per_sec}."""
    args = ["redis-benchmark", "-h", "127.0.0.1", "-p", str(port), "-t", ",".join(WORKLOADS),
            "-n", str(n), "-c", str(clients), "-P", str(pipeline), "-q", "--csv"]
    r = subprocess.run(args, capture_output=True, text=True, timeout=600)
    out = {}
    for line in r.stdout.splitlines():
        parts = line.strip().strip('"').split('","')
        if len(parts) >= 2 and parts[0].lower() in WORKLOADS:
            try:
                out[parts[0].lower()] = float(parts[1])
            except ValueError:
                pass
    if not out:
        # older redis-benchmark without --csv: parse "SET: 12345.67 requests per second"
        args.remove("--csv")
        r = subprocess.run(args, capture_output=True, text=True, timeout=600)
        for line in r.stdout.splitlines():
            if ":" in line and "requests per second" in line:
                name = line.split(":")[0].strip().lower()
                try:
                    out[name] = float(line.split(":")[1].strip().split()[0])
                except (ValueError, IndexError):
                    pass
    return out


def encode(*args):
    out = [b"*%d\r\n" % len(args)]
    for a in args:
        if isinstance(a, str):
            a = a.encode()
        out.append(b"$%d\r\n%s\r\n" % (len(a), a))
    return b"".join(out)


def py_latency_probe(port, samples=2000):
    """Single-connection sequential RTT (median, microseconds) and pipelined ops/s."""
    s = socket.create_connection(("127.0.0.1", port))
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    ping = encode("PING")
    rtts = []
    buf = b""
    for _ in range(samples):
        t0 = time.perf_counter()
        s.sendall(ping)
        while b"\r\n" not in buf:
            buf += s.recv(4096)
        buf = buf.split(b"\r\n", 1)[1]
        rtts.append((time.perf_counter() - t0) * 1e6)
    # pipelined SET throughput: batches of 256 commands
    batch = b"".join(encode("SET", "bench:py:%d" % i, "value") for i in range(256))
    payload_len = len(batch) * 4  # 1024 SETs per round
    replies = 0
    target = 1024 * 20
    t0 = time.perf_counter()
    while replies < target:
        s.sendall(batch)
        replies += 256
        buf += s.recv(65536)
        while b"\r\n" in buf:
            line, buf = buf.split(b"\r\n", 1)
            if not line.startswith(b"+"):
                buf = line + b"\r\n" + buf
                break
    elapsed = time.perf_counter() - t0
    s.close()
    rtts.sort()
    return {
        "ping_median_us": round(statistics.median(rtts), 2),
        "ping_p95_us": round(rtts[int(len(rtts) * 0.95)], 2),
        "ping_mean_us": round(statistics.mean(rtts), 2),
        "pipelined_set_ops_per_sec": round(target / elapsed, 0),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--n", type=int, default=100000, help="requests per workload for redis-benchmark")
    ap.add_argument("--clients", type=int, default=50)
    ap.add_argument("--pipeline", type=int, default=16)
    ap.add_argument("--json", default=None, help="write raw numbers to this file")
    args = ap.parse_args()

    ensure_built()
    result = {"n": args.n, "clients": args.clients, "pipeline": args.pipeline,
              "have_benchmark": shutil.which("redis-benchmark") is not None,
              "have_redis": shutil.which("redis-server") is not None}
    ours = start_credis()
    ref = None
    try:
        if result["have_benchmark"] and result["have_redis"]:
            ref = start_redis()
            ours_res = redis_benchmark(ours.port, args.n, args.clients, args.pipeline)
            ref_res = redis_benchmark(ref.port, args.n, args.clients, args.pipeline)
            result["redis_benchmark"] = {"credis": ours_res, "redis": ref_res}
            print("## redis-benchmark (%d requests x workload, %d clients, pipeline %d)\n" %
                  (args.n, args.clients, args.pipeline))
            print("| Workload | credis (ops/s) | redis-server (ops/s) | credis / redis |")
            print("| --- | ---: | ---: | ---: |")
            for w in WORKLOADS:
                a = ours_res.get(w, 0.0)
                b = ref_res.get(w, 0.0)
                ratio = (a / b) if b else 0.0
                print("| %s | %.0f | %.0f | %.2fx |" % (w.upper(), a, b, ratio))
            print()
        else:
            print("(redis-benchmark or redis-server not found: skipping the comparative run)\n")

        ours_lat = py_latency_probe(ours.port)
        result["latency"] = {"credis": ours_lat}
        if ref:
            ref_lat = py_latency_probe(ref.port)
            result["latency"]["redis"] = ref_lat
            print("## Single-connection Python probe (2000 sequential PINGs, 1024-deep pipelined SET)\n")
            print("| Metric | credis | redis-server |")
            print("| --- | ---: | ---: |")
            print("| PING median latency (us) | %.2f | %.2f |" % (ours_lat["ping_median_us"], ref_lat["ping_median_us"]))
            print("| PING p95 latency (us) | %.2f | %.2f |" % (ours_lat["ping_p95_us"], ref_lat["ping_p95_us"]))
            print("| pipelined SET (ops/s) | %.0f | %.0f |" %
                  (ours_lat["pipelined_set_ops_per_sec"], ref_lat["pipelined_set_ops_per_sec"]))
        else:
            print("## Single-connection Python probe\n")
            print("credis: PING median %.2f us, p95 %.2f us, pipelined SET %.0f ops/s" %
                  (ours_lat["ping_median_us"], ours_lat["ping_p95_us"], ours_lat["pipelined_set_ops_per_sec"]))
    finally:
        ours.stop()
        shutil.rmtree(ours.dir, ignore_errors=True)
        if ref:
            ref.stop()
            shutil.rmtree(ref.dir, ignore_errors=True)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(result, f, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
