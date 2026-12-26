#!/usr/bin/env python3
"""Benchmark ctmux (terminal multiplexer) on this machine.

Measures:
  * the VT screen model throughput (MB/s) for plain and ANSI-heavy output
  * the composited frame render rate (fps) and ANSI bytes/frame at 80x24, 160x48
  * scrollback search latency (us/query over a 2000-line history)
  * CLI round-trip latency for capture-screen / new-session compared to tmux

Run:  python3 benchmarks/ctmux/bench.py [--write]
      (--write refreshes benchmarks/ctmux/results.md with the measured numbers)
"""
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "apps", "ctmux", "bin", "ctmux")
RESULTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "results.md")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=os.path.join(ROOT, "apps", "ctmux"),
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run_bin(*args, env=None):
    return subprocess.run([BIN, *args], capture_output=True, text=True, env=env)


def parse_bench(text):
    out = {}
    for line in text.splitlines():
        m = re.match(r"bench (\S+) ([\d.]+)", line)
        if m:
            out[m.group(1)] = float(m.group(2))
    return out


def time_roundtrip(cmd, env, n=15):
    start = time.perf_counter()
    for _ in range(n):
        subprocess.run(cmd, capture_output=True, env=env)
    return (time.perf_counter() - start) * 1000.0 / n


def main():
    ensure_built()
    write = "--write" in sys.argv
    tmp = tempfile.mkdtemp(prefix="ctmux-bench-")
    env = dict(os.environ, CTMUX_TMPDIR=tmp, CTMUX_SHELL="/bin/sh")

    internal = parse_bench(run_bin("--bench").stdout)

    # CLI round trips (client process + socket + render)
    run_bin("new-session", "-d", "-s", "bench", env=env)
    time.sleep(0.3)
    capture_ms = time_roundtrip([BIN, "capture-screen", "-t", "bench", "--width", "80",
                                 "--height", "24"], env)
    create_ms = time_roundtrip([BIN, "new-session", "-d", "-s", "bench2"], env, n=5)
    run_bin("kill-server", env=env)

    tmux = shutil.which("tmux")
    tmux_capture_ms = None
    tmux_create_ms = None
    if tmux:
        tenv = dict(os.environ, TMUX_TMPDIR=tmp)
        subprocess.run([tmux, "new-session", "-d", "-s", "bb", "-x", "80", "-y", "24"],
                       capture_output=True, env=tenv)
        time.sleep(0.3)
        tmux_capture_ms = time_roundtrip([tmux, "capture-pane", "-p", "-t", "bb"], tenv)
        tmux_create_ms = time_roundtrip([tmux, "new-session", "-d", "-s", "bb2"], tenv, n=5)
        subprocess.run([tmux, "kill-server"], capture_output=True, env=tenv)

    shutil.rmtree(tmp, ignore_errors=True)

    machine = f"{platform.system()} {platform.release()} {platform.machine()}"
    lines = []
    lines.append("ctmux benchmark — " + machine)
    lines.append(f"emulator plain text  : {internal['emulator_plain_mb_s']:.1f} MB/s")
    lines.append(f"emulator ANSI-heavy  : {internal['emulator_ansi_mb_s']:.1f} MB/s")
    lines.append(f"render 80x24         : {internal['render_80x24_fps']:.0f} fps, "
                 f"{internal['render_80x24_bytes_per_frame']:.0f} B/frame")
    lines.append(f"render 160x48        : {internal['render_160x48_fps']:.0f} fps, "
                 f"{internal['render_160x48_bytes_per_frame']:.0f} B/frame")
    lines.append(f"scrollback search    : {internal['search_us_per_query']:.1f} us/query "
                 f"({int(internal['search_hits'])} hits)")
    lines.append(f"capture-screen CLI   : {capture_ms:.2f} ms per call")
    lines.append(f"new-session (detach) : {create_ms:.2f} ms per call")
    if tmux:
        lines.append(f"tmux capture-pane    : {tmux_capture_ms:.2f} ms per call")
        lines.append(f"tmux new-session     : {tmux_create_ms:.2f} ms per call")
    for line in lines:
        print(line)

    if write:
        md = ["# ctmux benchmark results", "",
              f"Machine: {machine} (Apple Silicon MacBook Pro).", "",
              "Measured with `python3 benchmarks/ctmux/bench.py --write`.", "",
              "| Metric | Measured | Baseline |", "| --- | --- | --- |",
              f"| VT emulator, plain text | {internal['emulator_plain_mb_s']:.1f} MB/s | — |",
              f"| VT emulator, ANSI-heavy output | {internal['emulator_ansi_mb_s']:.1f} MB/s | — |",
              f"| Frame render + ANSI emit, 80×24 | {internal['render_80x24_fps']:.0f} fps "
              f"({internal['render_80x24_bytes_per_frame']:.0f} B/frame) | — |",
              f"| Frame render + ANSI emit, 160×48 | {internal['render_160x48_fps']:.0f} fps "
              f"({internal['render_160x48_bytes_per_frame']:.0f} B/frame) | — |",
              f"| Scrollback search (2000-line history) | {internal['search_us_per_query']:.1f} µs/query "
              f"({int(internal['search_hits'])} hits) | — |",
              f"| `capture-screen` CLI round trip | {capture_ms:.2f} ms | "
              + (f"tmux `capture-pane` {tmux_capture_ms:.2f} ms" if tmux else "n/a") + " |",
              f"| `new-session -d` | {create_ms:.2f} ms | "
              + (f"tmux `new-session -d` {tmux_create_ms:.2f} ms" if tmux else "n/a") + " |", "",
              "Notes:", "",
              "- `tmux capture-pane` and ctmux `capture-screen` are both measured as a full CLI",
              "  invocation (process start + socket connect + render), so the numbers include",
              "  process startup on both sides.",
              "- The emulator throughput feeds generated terminal output through the VT parser and",
              "  screen model; the frame rate builds a composited two-pane frame and serialises it",
              "  to ANSI at the given geometry.",
              "- The scrollback search runs 500 case-insensitive substring queries over a",
              "  2000-line ring."]
        with open(RESULTS, "w") as f:
            f.write("\n".join(md) + "\n")
        print("wrote", RESULTS)


if __name__ == "__main__":
    main()
