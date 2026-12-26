#!/usr/bin/env python3
"""Benchmark celf on a real Linux ELF64 binary and on files it writes itself.

Measures end-to-end process wall time (median of repeated runs), parse
throughput, peak RSS, binary size, and compares section listing against the
system `objdump -h` baseline.  Prints every number it measured; nothing is
estimated.
"""
import os
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJECT = ROOT / "apps" / "celf"
BIN = PROJECT / "bin" / "celf"
FIXTURE = ROOT / "tests" / "celf" / "fixtures" / "uq-linux-x86_64"
RUNS = 21


def ensure_binary():
    if not BIN.exists():
        subprocess.run(["bash", str(PROJECT / "build.sh")], cwd=PROJECT, check=True)


def time_median(cmd, runs=RUNS):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        t1 = time.perf_counter()
        if r.returncode not in (0, 1):
            raise SystemExit(f"command failed: {' '.join(map(str, cmd))} rc={r.returncode}")
        times.append((t1 - t0) * 1000.0)
    return statistics.median(times), min(times), max(times)


def peak_rss_kb(cmd):
    """Peak resident set size of one child process in KiB (via wait4 rusage)."""
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    _, status, ru = os.wait4(proc.pid, 0)
    proc.returncode = os.waitstatus_to_exitcode(status)
    rss = ru.ru_maxrss
    if sys.platform == "darwin":
        return rss // 1024  # macOS reports bytes
    return rss  # Linux reports KiB


def main():
    ensure_binary()
    if not FIXTURE.exists():
        raise SystemExit(f"missing fixture {FIXTURE}")
    size = FIXTURE.stat().st_size
    print(f"machine: {platform.machine()} {platform.platform()}")
    print(f"binary:  {BIN} ({BIN.stat().st_size} bytes)")
    print(f"fixture: {FIXTURE.name} ({size} bytes, real x86-64 Linux PIE)")
    print(f"runs:    {RUNS} per command (median wall time)")
    print()

    cases = [
        ("header", [str(BIN), "header", str(FIXTURE)]),
        ("info", [str(BIN), "info", str(FIXTURE)]),
        ("sections", [str(BIN), "sections", str(FIXTURE)]),
        ("segments", [str(BIN), "segments", str(FIXTURE)]),
        ("symbols", [str(BIN), "symbols", str(FIXTURE)]),
        ("symbols --dyn", [str(BIN), "symbols", str(FIXTURE), "--dyn"]),
        ("relocs", [str(BIN), "relocs", str(FIXTURE)]),
        ("relocs --dyn", [str(BIN), "relocs", str(FIXTURE), "--dyn"]),
        ("dynamic", [str(BIN), "dynamic", str(FIXTURE)]),
        ("notes", [str(BIN), "notes", str(FIXTURE)]),
        ("strings", [str(BIN), "strings", str(FIXTURE), "--min", "8"]),
        ("dump .text 4 KiB", [str(BIN), "dump", str(FIXTURE), "--section", ".text", "--offset", "0", "--length", "4096"]),
        ("lookup main", [str(BIN), "lookup", str(FIXTURE), "main"]),
        ("check", [str(BIN), "check", str(FIXTURE)]),
    ]
    results = []
    print(f"{'command':<20} {'median ms':>10} {'min ms':>8} {'max ms':>8} {'throughput':>14}")
    for name, cmd in cases:
        med, lo, hi = time_median(cmd)
        thr = f"{size / (med / 1000.0) / 1e6:.1f} MB/s" if med > 0 else "-"
        results.append((name, med, lo, hi, thr))
        print(f"{name:<20} {med:>10.2f} {lo:>8.2f} {hi:>8.2f} {thr:>14}")

    print()
    # Baseline: system objdump -h on the same file (section header listing)
    if shutil.which("objdump"):
        med, lo, hi = time_median(["objdump", "-h", str(FIXTURE)])
        print(f"baseline objdump -h    median {med:.2f} ms (min {lo:.2f}, max {hi:.2f})")
        ours = [r for r in results if r[0] == "sections"][0][1]
        print(f"celf sections          median {ours:.2f} ms  ->  {ours / med:.2f}x of objdump -h")
    if shutil.which("file"):
        med, lo, hi = time_median(["file", str(FIXTURE)])
        print(f"baseline file          median {med:.2f} ms (min {lo:.2f}, max {hi:.2f})")
    print()

    rss_cases = [
        ("header", [str(BIN), "header", str(FIXTURE)]),
        ("symbols", [str(BIN), "symbols", str(FIXTURE)]),
        ("relocs", [str(BIN), "relocs", str(FIXTURE)]),
        ("check", [str(BIN), "check", str(FIXTURE)]),
    ]
    print("peak RSS (KiB, wait4 rusage):")
    for name, cmd in rss_cases:
        rss = peak_rss_kb(cmd)
        print(f"  {name:<10} {rss if rss is not None else 'n/a'}")
    if shutil.which("objdump"):
        rss = peak_rss_kb(["objdump", "-h", str(FIXTURE)])
        print(f"  {'objdump -h':<10} {rss if rss is not None else 'n/a'}")

    # Writer throughput: create an executable and an object in a temp dir
    with tempfile.TemporaryDirectory(prefix="celf-bench-") as td:
        exe = os.path.join(td, "hello")
        obj = os.path.join(td, "obj.o")
        med_exec, _, _ = time_median([str(BIN), "write", "exec", "--arch", "x86_64", "-o", exe], runs=11)
        med_obj, _, _ = time_median([str(BIN), "write", "obj", "--arch", "x86_64", "-o", obj], runs=11)
        print()
        print(f"write exec: {med_exec:.2f} ms  ({os.path.getsize(exe)} bytes)")
        print(f"write obj:  {med_obj:.2f} ms  ({os.path.getsize(obj)} bytes)")
        med_self, _, _ = time_median([str(BIN), "--selftest"], runs=11)
        print(f"--selftest: {med_self:.2f} ms")
    print()
    print("binary size comparison:")
    print(f"  celf       {BIN.stat().st_size} bytes")
    if shutil.which("objdump"):
        od = Path(shutil.which("objdump"))
        try:
            print(f"  objdump    {od.stat().st_size} bytes")
        except OSError:
            pass


if __name__ == "__main__":
    sys.exit(main())
