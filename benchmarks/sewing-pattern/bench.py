#!/usr/bin/env python3
"""Benchmarks for sewing-pattern: size, solver throughput, startup, RSS."""
import json
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "sewing-pattern"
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
    if "--write" in sys.argv:
        write_results(out)


def write_results(out):
    import platform
    g = lambda k: out.get(k)
    total_ms = g("total_ms")
    lines = [
        "# sewing-pattern benchmarks",
        "",
        "Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS %s, C+ 0.3.3-alpha." % platform.release(),
        "Default pattern: 24x16 mesh - 384 particles, 1,418 constraints (728 structural + 690 shear), 8 solver iterations, fixed 1/60 s step.",
        "Run with `python3 benchmarks/sewing-pattern/bench.py --write` (regenerates this file from one run).",
        "",
        "| Metric | Value |",
        "| --- | --- |",
        "| Release binary size (`bin/sewing-pattern`) | %s bytes |" % (f"{g('binary_bytes'):,}" if g("binary_bytes") else "n/a"),
        "| 20,000-step `--bench` wall time | %s ms |" % (f"{total_ms:,.2f}" if total_ms else "n/a"),
        "| Per-step time | %s us |" % (f"{g('us_per_step'):.2f}" if g("us_per_step") else "n/a"),
        "| Throughput | %s steps/s |" % (f"{g('steps_per_sec'):,.0f}" if g("steps_per_sec") else "n/a"),
        "| Settled max stretch ratio | %s |" % (g("max_stretch") if g("max_stretch") is not None else "n/a"),
        "| Settled average stretch deviation | %s |" % (g("avg_stretch") if g("avg_stretch") is not None else "n/a"),
        "| `--selftest` (10 checks, ~2,000 sim steps, 2 exports) | %s ms |" % (f"{g('selftest_ms'):.0f}" if g("selftest_ms") else "n/a"),
        "| SVG export (120 steps) | %s bytes |" % (f"{g('svg_bytes'):,}" if g("svg_bytes") else "n/a"),
        "| JSON export (120 steps) | %s bytes |" % (f"{g('json_bytes'):,}" if g("json_bytes") else "n/a"),
        "| GUI cold start (launch -> window visible) | %s ms |" % (g("gui_startup_ms") if g("gui_startup_ms") is not None else "n/a (no window)"),
        "| RSS while running 60 fps preview | %s KB |" % (f"{g('idle_rss_kb'):,}" if g("idle_rss_kb") else "n/a (no window)"),
        "| CPU while running 60 fps preview | %s %% |" % (g("idle_cpu_percent") if g("idle_cpu_percent") is not None else "n/a (no window)"),
        "",
        "Raw output:",
        "",
        "```json",
        json.dumps(out, indent=2),
        "```",
        "",
        "Notes:",
        "* The solver arena is fixed at 2 MiB; the default mesh uses 63,376 bytes after init and the watermark never grows during stepping (asserted in `--selftest`). There is no allocation in `sew_step`.",
        "* The CPU figure is the interactive preview redrawing the mesh at 60 fps while the simulation runs, not idle cost.",
        "* Physics is deterministic: two fresh runs of `--steps 90` produce the same checksum and stretch numbers.",
        "* The table and the embedded JSON are emitted from the same run, so they cannot drift apart.",
        "* Absolute times fluctuate with host load (this is a shared build machine); compare ratios from one run, not across runs.",
        "",
    ]
    doc = "\n".join(lines)
    (Path(__file__).resolve().parent / "results.md").write_text(doc)
    print("wrote", Path(__file__).resolve().parent / "results.md")


if __name__ == "__main__":
    main()
