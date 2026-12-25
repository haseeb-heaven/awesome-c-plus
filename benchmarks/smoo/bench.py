#!/usr/bin/env python3
"""Benchmarks for smoo (binary size, selftest ms, GUI startup ms, idle RSS)."""
import json
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps-desktop" / "smoo"
BIN = PROJECT / "bin" / "smoo"


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def bench():
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)
    out = {"binary_bytes": BIN.stat().st_size}

    times = []
    for _ in range(5):
        t0 = time.perf_counter()
        r = run([str(BIN), "--selftest"])
        times.append((time.perf_counter() - t0) * 1000.0)
        assert r.returncode == 0 and "SELFTEST PASS" in r.stdout, r.stdout + r.stderr
    out["selftest_ms_median"] = round(sorted(times)[len(times) // 2], 2)
    out["selftest_ms_min"] = round(min(times), 2)

    if sys.platform == "darwin":
        sample = PROJECT / "samples" / "welcome.txt"
        # Cold startup: launch GUI and poll for its window title.
        t0 = time.perf_counter()
        proc = subprocess.Popen([str(BIN), str(sample)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        startup = None
        for _ in range(100):
            script = (
                'tell application "System Events" to tell (first process whose unix id is '
                f'{proc.pid}) to get name of window 1'
            )
            r = run(["osascript", "-e", script])
            if r.returncode == 0 and r.stdout.strip():
                startup = (time.perf_counter() - t0) * 1000.0
                break
            time.sleep(0.05)
        out["gui_startup_ms"] = round(startup, 1) if startup else None
        time.sleep(2.5)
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

    # piece-table throughput: time 200 selftest-equivalents in-process is not
    # exposed, so measure the selftest's big-insert path via repeated runs.
    print(json.dumps(out, indent=2))
    return out


if __name__ == "__main__":
    res = bench()
    if len(sys.argv) > 1 and sys.argv[1] == "--json":
        Path(sys.argv[2]).write_text(json.dumps(res, indent=2))
