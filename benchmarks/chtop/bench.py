#!/usr/bin/env python3
"""Benchmark chtop (process monitor) on this machine.

Measures:
  * full process scan latency (scan + /proc or libproc walk)
  * visible-list build (filter + sort) latency
  * frame render throughput at 120x40
  * thread-list scan latency for the current process
  * snapshot end-to-end CLI latency compared to `ps` and `top` (if present)

Run:  python3 benchmarks/chtop/bench.py [--write]
      (--write refreshes benchmarks/chtop/results.md with the measured numbers)
"""
import os
import platform
import re
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "apps", "chtop", "bin", "chtop")
RESULTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "results.md")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=os.path.join(ROOT, "apps", "chtop"),
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def parse_bench(text):
    out = {}
    for line in text.splitlines():
        m = re.match(r"bench (\S+) ([\d.]+)", line)
        if m:
            out[m.group(1)] = float(m.group(2))
    return out


def time_cmd(cmd, n=10):
    start = time.perf_counter()
    for _ in range(n):
        subprocess.run(cmd, capture_output=True)
    return (time.perf_counter() - start) * 1000.0 / n


def main():
    ensure_built()
    write = "--write" in sys.argv
    internal = parse_bench(subprocess.run([BIN, "--bench"], capture_output=True, text=True).stdout)

    snap_ms = time_cmd([BIN, "--snapshot", "--width", "120", "--height", "40"], n=10)
    json_ms = time_cmd([BIN, "--json", "--limit", "5"], n=10)
    ps_ms = None
    top_ms = None
    if shutil.which("ps"):
        ps_ms = time_cmd(["ps", "-axo", "pid,ppid,user,%cpu,rss,nlwp,stat,comm"], n=10)
    if shutil.which("top"):
        top_ms = time_cmd(["top", "-l", "1", "-n", "0", "-stats", "pid,command"], n=5)

    machine = f"{platform.system()} {platform.release()} {platform.machine()}"
    lines = [
        "chtop benchmark — " + machine,
        f"processes scanned    : {int(internal['procs'])} ({int(internal['threads'])} threads)",
        f"full scan            : {internal['scan_ms']:.3f} ms",
        f"visible list build   : {internal['build_visible_ms']:.3f} ms",
        f"render 120x40        : {internal['render_120x40_fps']:.0f} fps",
        f"thread list scan     : {internal['threads_scan_ms']:.3f} ms "
        f"({int(internal['scanned_threads'])} threads)",
        f"snapshot CLI 120x40  : {snap_ms:.2f} ms",
        f"json CLI             : {json_ms:.2f} ms",
    ]
    if ps_ms is not None:
        lines.append(f"ps -axo (baseline)   : {ps_ms:.2f} ms")
    if top_ms is not None:
        lines.append(f"top -l 1 (baseline)  : {top_ms:.2f} ms")
    for line in lines:
        print(line)

    if write:
        md = ["# chtop benchmark results", "",
              f"Machine: {machine} (Apple Silicon MacBook Pro).", "",
              "Measured with `python3 benchmarks/chtop/bench.py --write`.", "",
              "| Metric | Measured | Baseline |", "| --- | --- | --- |",
              f"| Full process scan ({int(internal['procs'])} processes, {int(internal['threads'])} threads) "
              f"| {internal['scan_ms']:.3f} ms | — |",
              f"| Visible list build (filter + sort) | {internal['build_visible_ms']:.3f} ms | — |",
              f"| Frame render, 120×40 | {internal['render_120x40_fps']:.0f} fps | — |",
              f"| Thread list scan | {internal['threads_scan_ms']:.3f} ms "
              f"({int(internal['scanned_threads'])} threads) | — |",
              f"| `chtop --snapshot` (120×40, end to end) | {snap_ms:.2f} ms | "
              + (f"`ps -axo` {ps_ms:.2f} ms" if ps_ms is not None else "n/a") + " |",
              f"| `chtop --json` (end to end) | {json_ms:.2f} ms | "
              + (f"`top -l 1` {top_ms:.2f} ms" if top_ms is not None else "n/a") + " |", "",
              "Notes:", "",
              "- `chtop --snapshot` and `chtop --json` include process start, one scan and the",
              "  render/serialise; the `ps` and `top` columns are full CLI invocations as well.",
              "- The internal scan figure is the cost of walking libproc (macOS) or /proc (Linux)",
              "  for every process with no rendering.",
              "- Absolute timings on this shared MacBook Pro drift with system load; the",
              "  paired measurements in a single invocation are the meaningful comparison."]
        with open(RESULTS, "w") as f:
            f.write("\n".join(md) + "\n")
        print("wrote", RESULTS)


if __name__ == "__main__":
    main()
