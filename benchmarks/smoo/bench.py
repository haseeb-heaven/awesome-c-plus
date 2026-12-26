#!/usr/bin/env python3
"""Benchmarks for smoo.

Measures, on this machine:
  * release binary size
  * headless core selftest wall time
  * piece-table buffer latency on a generated 5 MB / 90k-line document
    (open, per-keystroke insert and delete, find, undo-all, line lookup,
    memory footprint)
  * the same for a 500 KB document for scale comparison

Writes benchmarks/smoo/results.json and prints a markdown table.
"""
import json
import os
import platform
import random
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "smoo"
BIN = PROJECT / "bin" / "smoo"
OUT = Path(__file__).resolve().parent / "results.json"

WORDS = ["alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu"]


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def make_doc(path: Path, approx_bytes: int) -> None:
    random.seed(7)
    lines = []
    total = 0
    i = 0
    while total < approx_bytes:
        n = random.randint(6, 14)
        line = " ".join(random.choice(WORDS) for _ in range(n)) + ("" if i % 7 else " the piece")
        lines.append(line)
        total += len(line) + 1
        i += 1
    path.write_text("\n".join(lines) + "\n")
    return i


def bench_one(path: Path, iterations: int, rounds: int = 3) -> dict:
    best = None
    for _ in range(rounds):
        r = run([str(BIN), "--bench", str(path), str(iterations)], timeout=300)
        if r.returncode != 0:
            raise SystemExit(r.stderr)
        data = json.loads(r.stdout)
        if best is None or data["insert_us_avg"] + data["delete_us_avg"] < best["insert_us_avg"] + best["delete_us_avg"]:
            best = data
    return best


def ui_launch_ms(path: Path) -> float:
    """Time from spawning the GUI binary to its window appearing (macOS)."""
    if sys.platform != "darwin":
        return -1.0
    t0 = time.perf_counter()
    proc = subprocess.Popen([str(BIN), str(path)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    script = (
        'tell application "System Events" to tell (first process whose unix id is '
        f'{proc.pid}) to get name of window 1'
    )
    ms = -1.0
    for _ in range(200):
        r = subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            ms = (time.perf_counter() - t0) * 1000.0
            break
        time.sleep(0.02)
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
    return round(ms, 1)


def main() -> int:
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)

    out = {
        "host": platform.platform(),
        "arch": platform.machine(),
        "binary_bytes": BIN.stat().st_size,
    }

    times = []
    for _ in range(5):
        t0 = time.perf_counter()
        r = run([str(BIN), "--selftest"])
        times.append((time.perf_counter() - t0) * 1000.0)
        assert r.returncode == 0 and "SELFTEST PASS" in r.stdout, r.stdout + r.stderr
    out["selftest_ms_median"] = round(sorted(times)[len(times) // 2], 1)
    out["selftest_tests"] = r.stdout.strip().splitlines()[-1].split()[-1]

    tmpdir = Path(os.environ.get("TMPDIR", "/tmp"))
    small = tmpdir / "smoo_bench_small.txt"
    big = tmpdir / "smoo_bench_5mb.txt"
    make_doc(small, 500_000)
    make_doc(big, 5_000_000)
    out["small"] = bench_one(small, 500)
    out["large"] = bench_one(big, 300)
    out["gui_launch_ms_5mb"] = ui_launch_ms(big)
    small.unlink(missing_ok=True)
    big.unlink(missing_ok=True)

    OUT.write_text(json.dumps(out, indent=2) + "\n")
    l = out["large"]
    s = out["small"]
    print(f"binary:        {out['binary_bytes'] / 1024:.0f} KiB")
    print(f"selftest:      {out['selftest_ms_median']} ms ({out['selftest_tests']})")
    print(f"GUI launch (5 MB): {out['gui_launch_ms_5mb']} ms")
    print()
    print("| Metric | 500 KB | 5 MB |")
    print("| --- | ---: | ---: |")
    rows = [
        ("Document size (bytes)", "bytes", None),
        ("Lines", "lines", None),
        ("Open (load + piece table) ms", "open_ms", None),
        ("Insert per keystroke (us)", "insert_us_avg", None),
        ("Delete per keystroke (us)", "delete_us_avg", None),
        ("Find (count + first hit) us", "find_us_avg", None),
        ("Undo all ms", "undo_all_ms", None),
        ("200 line lookups ms", "line_of_200_ms", None),
        ("Resident memory KB", "rss_end_kb", None),
    ]
    for label, key, _ in rows:
        print(f"| {label} | {s[key]} | {l[key]} |")
    return 0


if __name__ == "__main__":
    sys.exit(main())
