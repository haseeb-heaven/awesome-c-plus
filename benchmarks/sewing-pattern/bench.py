#!/usr/bin/env python3
"""Benchmarks for sewing-pattern: size, solver throughput, startup, RSS."""
import json
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps-desktop" / "sewing-pattern"
BIN = PROJECT / "bin" / "sewing-pattern"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def window_present():
    if not WINID.exists():
        return False
    r = run([str(WINID), "sewing-pattern"])
    return r.returncode == 0 and bool(r.stdout.strip())


def parse_kv(text):
    out = {}
    for tok in text.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def main():
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)
    out = {"binary_bytes": BIN.stat().st_size}

    t0 = time.perf_counter()
    r = run([str(BIN), "--selftest"])
    out["selftest_ms"] = round((time.perf_counter() - t0) * 1000.0, 2)
    assert r.returncode == 0, r.stdout + r.stderr

    bench = run([str(BIN), "--bench", "20000"])
    kv = parse_kv(bench.stdout)
    out["bench_steps"] = int(kv.get("steps", 0))
    out["total_ms"] = float(kv.get("total_ms", 0))
    out["us_per_step"] = float(kv.get("us_per_step", 0))
    out["steps_per_sec"] = float(kv.get("steps_per_sec", 0))
    out["max_stretch"] = float(kv.get("max_stretch", 0))
    out["avg_stretch"] = float(kv.get("avg_stretch", 0))

    svg = Path("/tmp") / "sew_bench.svg"
    js = Path("/tmp") / "sew_bench.json"
    run([str(BIN), "--steps", "120", "--export-svg", str(svg), "--export-json", str(js)])
    out["svg_bytes"] = svg.stat().st_size if svg.exists() else None
    out["json_bytes"] = js.stat().st_size if js.exists() else None
    svg.unlink(missing_ok=True)
    js.unlink(missing_ok=True)

    if sys.platform == "darwin":
        t0 = time.perf_counter()
        proc = subprocess.Popen([str(BIN), "--warm", "60"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        startup = None
        for _ in range(200):
            if window_present():
                startup = (time.perf_counter() - t0) * 1000.0
                break
            time.sleep(0.02)
        out["gui_startup_ms"] = round(startup, 1) if startup else None
        time.sleep(2.0)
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
