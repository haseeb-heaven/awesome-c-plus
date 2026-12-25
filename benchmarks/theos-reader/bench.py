#!/usr/bin/env python3
"""Benchmarks for theos-reader: size, startup, scroll layout frame times, RSS."""
import json
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps-desktop" / "theos-reader"
BIN = PROJECT / "bin" / "theos-reader"
SAMPLE = PROJECT / "samples" / "sample.txt"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def window_present():
    if not WINID.exists():
        return False
    r = run([str(WINID), "theos-reader"])
    return r.returncode == 0 and bool(r.stdout.strip())


def main():
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)
    out = {"binary_bytes": BIN.stat().st_size}
    stats = run([str(BIN), str(SAMPLE), "--stats"]).stdout
    for line in stats.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            if k in ("bytes", "lines", "chapters"):
                out[k] = int(v)
    bench = run([str(BIN), str(SAMPLE), "--bench-scroll", "20000"]).stdout.strip()
    out["bench_scroll_raw"] = bench
    m = re.search(r"avg_us=([\d.]+) p50_us=([\d.]+) p95_us=([\d.]+) max_us=([\d.]+) rows_per_sec=([\d.]+)", bench)
    if m:
        out["frame_avg_us"] = float(m.group(1))
        out["frame_p50_us"] = float(m.group(2))
        out["frame_p95_us"] = float(m.group(3))
        out["frame_max_us"] = float(m.group(4))
        out["rows_per_sec"] = float(m.group(5))

    # cold CLI stats timing (open + mmap + build 1.4k line index)
    times = []
    for _ in range(5):
        t0 = time.perf_counter()
        run([str(BIN), str(SAMPLE), "--stats"])
        times.append((time.perf_counter() - t0) * 1000.0)
    out["open_index_ms_median"] = round(sorted(times)[2], 2)

    if sys.platform == "darwin":
        t0 = time.perf_counter()
        proc = subprocess.Popen([str(BIN), str(SAMPLE)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
