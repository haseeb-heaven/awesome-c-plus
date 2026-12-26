#!/usr/bin/env python3
"""cvi benchmarks — measured on this machine, no estimates.

Runs the editor's own micro-benchmark cases (``cvi --bench <case>``) and a
couple of process-level start-up timings, then compares start-up against Vim
when a ``vim`` binary is available.

Usage:  python3 bench.py [--quick]
"""

from __future__ import annotations

import os
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cvi"
BIN = PROJECT / "bin" / "cvi"

CASES = [
    # name, iterations, description
    ("open", 200, "ed_init + load a 10,000-line file"),
    ("motion", 2000, "200 j/k motions per iteration on 10,000 lines"),
    ("insert", 300, "insert 40 characters + Esc at line start"),
    ("render", 500, "full 120x40 frame render with C-like syntax highlighting"),
    ("search", 300, "'n' next-match after /value_9999 on 10,000 lines"),
    ("substitute", 20, ":%s/line/LINE/g on 2,000 lines (+undo, reverse, undo)"),
    ("save", 100, "write a 10,000-line file to disk"),
]


def ensure_built() -> None:
    if BIN.exists():
        return
    env = os.environ.copy()
    sdk_bin = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin"
    if sdk_bin.is_dir():
        env.setdefault("CPLUS", str(sdk_bin / "c+"))
        env["PATH"] = str(sdk_bin) + os.pathsep + env.get("PATH", "")
    subprocess.run([str(PROJECT / "build.sh"), "--release"], cwd=str(PROJECT), env=env, check=True)


def run_case(name: str, iters: int, repeats: int = 3) -> str:
    """Run a case several times and keep its fastest run (least noisy)."""
    best = None
    best_val = None
    for _ in range(repeats):
        out = subprocess.run(
            [str(BIN), "--bench", name, "--iters", str(iters)],
            capture_output=True,
            text=True,
            check=True,
        ).stdout.strip()
        val = None
        for tok in out.split():
            if tok.startswith("per_us="):
                val = float(tok.split("=", 1)[1])
        if val is not None and (best_val is None or val < best_val):
            best_val = val
            best = out
    return best if best is not None else ""


def time_process(args, runs=15):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        times.append((time.perf_counter() - t0) * 1000.0)
    return min(times), statistics.median(times)


def main() -> int:
    quick = "--quick" in sys.argv
    ensure_built()
    print(f"cvi benchmarks — {platform.system()} {platform.release()} {platform.machine()}")
    print(f"python {platform.python_version()} · binary {BIN.relative_to(ROOT)} "
          f"({BIN.stat().st_size} bytes)")
    print()

    for name, iters, description in CASES:
        n = max(1, iters // 4) if quick else iters
        line = run_case(name, n)
        print(f"{name:11s} {line}   # {description}")

    print()
    with tempfile.TemporaryDirectory() as td:
        big = Path(td) / "bench_10k.txt"
        big.write_text("".join(f"line {i} some words here\n" for i in range(10000)))

        # cvi start-up: spawn process, load the 10k-line file, quit
        cvi_min, cvi_med = time_process([str(BIN), "--keys", ":q\\n", str(big)], runs=15)
        print(f"startup cvi (load 10k lines, quit):      min {cvi_min:.2f} ms  median {cvi_med:.2f} ms")

        vim = shutil.which("vim")
        if vim:
            vim_min, vim_med = time_process([vim, "-u", "NONE", "-es", "-c", "q", str(big)], runs=15)
            print(f"startup vim -u NONE -es (same file, quit): min {vim_min:.2f} ms  median {vim_med:.2f} ms")
            print(f"ratio (cvi median / vim median): {cvi_med / vim_med:.2f}x")
        else:
            print("vim not found; baselines skipped")

        # edit round-trip: open, append a line at the end, save
        cvi_big = Path(td) / "cvi_rt.txt"
        vim_big = Path(td) / "vim_rt.txt"
        shutil.copy(big, cvi_big)
        shutil.copy(big, vim_big)
        t0 = time.perf_counter()
        for _ in range(10):
            subprocess.run([str(BIN), "--keys", "Goappended line\\x1b:wq\\n", str(cvi_big)], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        cvi_rt = (time.perf_counter() - t0) * 1000.0 / 10
        print(f"edit+save cvi (10k lines, append line, :wq): {cvi_rt:.2f} ms")
        if vim:
            t0 = time.perf_counter()
            for _ in range(10):
                subprocess.run([vim, "-u", "NONE", "-es", "-c", "normal! Goappended line", "-c", "wq", str(vim_big)],
                               check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            vim_rt = (time.perf_counter() - t0) * 1000.0 / 10
            print(f"edit+save vim (same edit, -es):              {vim_rt:.2f} ms")
            print(f"ratio: {cvi_rt / vim_rt:.2f}x")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
