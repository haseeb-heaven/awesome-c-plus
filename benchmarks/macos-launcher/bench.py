#!/usr/bin/env python3
"""Benchmarks for macos-launcher: size, query latency, startup ms, idle RSS."""
import json
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps-desktop" / "macos-launcher"
BIN = PROJECT / "bin" / "macos-launcher"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def window_present():
    if not WINID.exists():
        return False
    r = run([str(WINID), "macos-launcher"])
    return r.returncode == 0 and bool(r.stdout.strip())


def main():
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)
    out = {"binary_bytes": BIN.stat().st_size}
    count = run([str(BIN), "--count"]).stdout.strip()
    out["indexed_apps"] = int(count)

    # cold CLI query latency: process start + scan + rank (5 runs, q="chr")
    times = []
    for _ in range(5):
        t0 = time.perf_counter()
        r = run([str(BIN), "--query", "chr", "--limit", "10"])
        times.append((time.perf_counter() - t0) * 1000.0)
        assert r.returncode == 0
    out["query_chr_ms_median"] = round(statistics.median(times), 2)
    out["query_chr_ms_min"] = round(min(times), 2)
    bench = run([str(BIN), "--bench"]).stdout
    for line in bench.splitlines():
        if line.startswith("query_us_per_query="):
            out["in_process_query_us"] = float(line.split("=")[1])

    if sys.platform == "darwin":
        t0 = time.perf_counter()
        proc = subprocess.Popen([str(BIN), "--show", "chr"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        startup = None
        for _ in range(200):
            if window_present():
                startup = (time.perf_counter() - t0) * 1000.0
                break
            time.sleep(0.02)
        out["gui_startup_ms"] = round(startup, 1) if startup else None
        time.sleep(1.5)
        ps = run(["ps", "-o", "rss=,%cpu=", "-p", str(proc.pid)])
        parts = ps.stdout.split()
        if len(parts) >= 2:
            out["idle_rss_kb"] = int(parts[0])
            out["idle_cpu_percent"] = float(parts[1])
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        time.sleep(0.3)

    print(json.dumps(out, indent=2))


if __name__ == "__main__":
    main()
