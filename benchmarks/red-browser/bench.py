#!/usr/bin/env python3
"""Benchmarks for red-browser: size, startup ms, idle CPU, idle RSS."""
import json
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps-desktop" / "red-browser"
BIN = PROJECT / "bin" / "red-browser"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def window_present():
    r = run([str(WINID), "red-browser"])
    return r.returncode == 0 and bool(r.stdout.strip())


def main():
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)
    out = {"binary_bytes": BIN.stat().st_size}

    t0 = time.perf_counter()
    r = run([str(BIN), "--selftest"])
    out["selftest_ms"] = round((time.perf_counter() - t0) * 1000.0, 2)
    assert r.returncode == 0

    if sys.platform == "darwin":
        url = (PROJECT / "samples" / "home.html").as_uri()
        t0 = time.perf_counter()
        proc = subprocess.Popen([str(BIN), url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        startup = None
        for _ in range(240):
            if window_present():
                startup = (time.perf_counter() - t0) * 1000.0
                break
            time.sleep(0.05)
        out["gui_startup_ms"] = round(startup, 1) if startup else None
        # let WebKit finish loading the local page
        time.sleep(5.0)
        # measure idle CPU over a 3 s window using ps delta of cumulative CPU time
        def cpu_time():
            r = run(["ps", "-o", "time=", "-p", str(proc.pid)])
            s = r.stdout.strip()
            parts = s.split(":")
            try:
                if len(parts) == 3:
                    return int(parts[0]) * 3600 + int(parts[1]) * 60 + float(parts[2])
                return float(s)
            except ValueError:
                return None
        a = cpu_time()
        ta = time.perf_counter()
        time.sleep(3.0)
        b = cpu_time()
        tb = time.perf_counter()
        if a is not None and b is not None:
            out["idle_cpu_percent_windowed"] = round(100.0 * (b - a) / (tb - ta), 3)
        rss = run(["ps", "-o", "rss=", "-p", str(proc.pid)])
        try:
            out["idle_rss_kb"] = int(rss.stdout.strip())
        except ValueError:
            out["idle_rss_kb"] = None
        out["idle_cpu_percent_ps"] = float(run(["ps", "-o", "%cpu=", "-p", str(proc.pid)]).stdout.strip())
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        time.sleep(0.5)

    print(json.dumps(out, indent=2))


if __name__ == "__main__":
    main()
