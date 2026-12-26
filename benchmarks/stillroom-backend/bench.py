#!/usr/bin/env python3
"""Benchmark stillroom: startup latency, RSS, throughput and a Python baseline.

Usage:
    python3 benchmarks/stillroom-backend/bench.py [--requests 5000] [--write]

--write refreshes benchmarks/stillroom-backend/results.md with measured numbers.
"""
import argparse
import http.client
import json
import os
import platform
import socket
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "stillroom-backend"
BIN = PROJECT / "bin" / "stillroom"
RESULTS = Path(__file__).resolve().parent / "results.md"

PY_SERVER = r"""
import json, sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a):
        pass
    def do_GET(self):
        body = b'{"status":"ok"}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
"""


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
    subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def rss_kb(pid):
    out = subprocess.run(["ps", "-o", "rss=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    return int(out) if out else -1


def wait_http(port, timeout=5.0):
    """Return the wall time from now until the first /health 200 arrives."""
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < timeout:
        try:
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=0.2)
            conn.request("GET", "/health")
            r = conn.getresponse()
            r.read()
            conn.close()
            if r.status == 200:
                return time.perf_counter() - t0
        except OSError:
            time.sleep(0.002)
    raise RuntimeError("server did not answer")


def sequential(port, n):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    lat = []
    t0 = time.perf_counter()
    for _ in range(n):
        a = time.perf_counter()
        conn.request("GET", "/health")
        r = conn.getresponse()
        r.read()
        lat.append(time.perf_counter() - a)
    total = time.perf_counter() - t0
    conn.close()
    return total, lat


def concurrent(port, n_threads, per_thread):
    lats = [[] for _ in range(n_threads)]

    def worker(idx):
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        for _ in range(per_thread):
            a = time.perf_counter()
            conn.request("GET", "/health")
            r = conn.getresponse()
            r.read()
            lats[idx].append(time.perf_counter() - a)
        conn.close()

    t0 = time.perf_counter()
    threads = [threading.Thread(target=worker, args=(i,)) for i in range(n_threads)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    total = time.perf_counter() - t0
    flat = [x for sub in lats for x in sub]
    return total, flat


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--requests", type=int, default=5000)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    ensure_binary()
    n = args.requests

    # --- stillroom ---
    port = free_port()
    data_dir = Path(tempfile.mkdtemp(prefix="stillroom-bench-data-"))
    t_spawn = time.perf_counter()
    proc = subprocess.Popen([str(BIN), str(port), f"--data={data_dir}"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    first = wait_http(port)
    spawn_to_response = time.perf_counter() - t_spawn
    time.sleep(0.3)                      # let the dynamic loader finish settling
    rss = rss_kb(proc.pid)
    total, lat = sequential(port, n)
    ctotal, clat = concurrent(port, 8, n // 8)
    rss_after = rss_kb(proc.pid)
    # RSS after a burst of state reads (planner + arena reuse)
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    for i in range(200):
        conn.request("GET", "/api/state")
        conn.getresponse().read()
    rss_loaded = rss_kb(proc.pid)
    conn.close()
    proc.terminate()
    proc.wait(timeout=5)
    shutil.rmtree(data_dir, ignore_errors=True)

    # --- Python baseline ---
    tmp = Path(tempfile.mkdtemp(prefix="stillroom-bench-"))
    script = tmp / "pyserver.py"
    script.write_text(PY_SERVER)
    pport = free_port()
    t_spawn2 = time.perf_counter()
    pproc = subprocess.Popen([sys.executable, str(script), str(pport)],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    pfirst = wait_http(pport, timeout=10.0)
    pspawn = time.perf_counter() - t_spawn2
    time.sleep(0.3)
    prss = rss_kb(pproc.pid)
    ptotal, plat = sequential(pport, n)
    pc_total, pc_lat = concurrent(pport, 8, n // 8)
    prss_after = rss_kb(pproc.pid)
    pproc.terminate()
    pproc.wait(timeout=5)

    def row(name, total_s, count):
        return f"| {name} | {count / total_s:,.0f} req/s | {total_s / count * 1e6:,.0f} µs |"

    lines = []
    lines.append("## stillroom benchmark\n")
    lines.append(f"- Host: {platform.machine()} / macOS {platform.mac_ver()[0]} / Python {platform.python_version()}")
    lines.append(f"- {n} sequential keep-alive `GET /health` requests on one connection, "
                 f"then {n // 8 * 8} requests across 8 connections\n")
    lines.append("| Measurement | stillroom (C+) | Python ThreadingHTTPServer |")
    lines.append("| --- | ---: | ---: |")
    lines.append(f"| Spawn -> first HTTP 200 (`/health`) | {spawn_to_response * 1000:.1f} ms | {pspawn * 1000:.1f} ms |")
    lines.append(f"| Resident set when idle (after first response) | {rss / 1024:.2f} MB | {prss / 1024:.1f} MB |")
    lines.append(f"| Resident set after the run | {rss_after / 1024:.1f} MB | {prss_after / 1024:.1f} MB |")
    lines.append(f"| Resident set after 200 GET /api/state | {rss_loaded / 1024:.1f} MB | n/a |")
    lines.append(f"| Sequential throughput (1 connection) | {n / total:,.0f} req/s | {n / ptotal:,.0f} req/s |")
    lines.append(f"| Sequential median latency | {statistics.median(lat) * 1e6:,.0f} µs | {statistics.median(plat) * 1e6:,.0f} µs |")
    lines.append(f"| Sequential p99 latency | {sorted(lat)[int(len(lat) * 0.99)] * 1e6:,.0f} µs | {sorted(plat)[int(len(plat) * 0.99)] * 1e6:,.0f} µs |")
    lines.append(f"| 8 concurrent connections | {8 * (n // 8) / ctotal:,.0f} req/s | {8 * (n // 8) / pc_total:,.0f} req/s |")
    lines.append("")
    lines.append(f"- Startup to first response: stillroom {spawn_to_response * 1000:.1f} ms vs Python "
                 f"{pspawn * 1000:.1f} ms ({pspawn / spawn_to_response:.1f}x).")
    lines.append(f"- Idle RSS: {rss} KB vs {prss} KB ({prss / max(rss, 1):.1f}x smaller); the C+ process "
                 "allocates one 256 KB request arena plus static buffers.")
    lines.append(f"- Throughput: {n / total:,.0f} vs {n / ptotal:,.0f} req/s sequential "
                 f"({(n / total) / (n / ptotal):.1f}x), {8 * (n // 8) / ctotal:,.0f} vs "
                 f"{8 * (n // 8) / pc_total:,.0f} req/s with 8 connections.")
    lines.append("")
    out = "\n".join(lines)
    print(out)
    if args.write:
        header = ("# stillroom-backend — measured results\n\n"
                  "Generated by `python3 benchmarks/stillroom-backend/bench.py --write`.\n"
                  "Numbers are from a single run on the machine named below; re-run to refresh.\n\n")
        RESULTS.write_text(header + out)
        print(f"wrote {RESULTS}")


if __name__ == "__main__":
    main()
