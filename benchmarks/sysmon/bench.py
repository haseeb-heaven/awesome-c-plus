#!/usr/bin/env python3
"""Benchmark the C+ sysmon port against the Goose sysmon original.

Workloads: `--once` (full telemetry sample + summary), `--ansi-dump`
(96x28 truecolor frame with cell diffing), and `--test`. Medians over 10
end-to-end process runs; peak RSS is measured with `/usr/bin/time -l`.
"""
import os
import re
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CPLUS = os.environ.get("SYSMON_BIN", os.path.join(ROOT, "apps", "sysmon", "bin", "sysmon"))
GOOSE = os.environ.get("SYSMON_GOOSE", os.path.expanduser("~/.capy/work/goose-bins/sysmon-macos-arm64"))
RUNS = 10


def ensure_binaries():
    if not os.path.isfile(CPLUS):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "sysmon", "build.sh")], check=True)
    if not os.path.isfile(GOOSE):
        sys.exit("Goose sysmon original not found: " + GOOSE)


def median_wall(cmd, runs=RUNS):
    samples = []
    for _ in range(runs):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        samples.append((time.perf_counter() - t0) * 1000.0)
        if p.returncode != 0:
            raise SystemExit("command failed: " + " ".join(cmd))
    return statistics.median(samples)


def peak_rss_kib(binary, args):
    p = subprocess.run(["/usr/bin/time", "-l", binary, *args], capture_output=True, text=True)
    m = re.search(r"(\d+)\s+maximum resident set size", p.stderr)
    return int(m.group(1)) if m else 0


def main():
    ensure_binaries()
    workloads = [
        ("--once", ["--once"]),
        ("--ansi-dump", ["--ansi-dump"]),
        ("--test", ["--test"]),
    ]
    print(f"sysmon benchmark ({os.uname().sysname} {os.uname().machine}), median of {RUNS} runs")
    print(f"{'workload':<16} {'Goose (ms)':>12} {'C+ (ms)':>10} {'C+/Goose':>10}")
    for name, args in workloads:
        g = median_wall([GOOSE, *args])
        c = median_wall([CPLUS, *args])
        ratio = c / g if g > 0 else float("nan")
        print(f"{name:<16} {g:>12.2f} {c:>10.2f} {ratio:>9.2f}x")
    grss = peak_rss_kib(GOOSE, ["--once"])
    crss = peak_rss_kib(CPLUS, ["--once"])
    print(f"\npeak RSS (--once): Goose {grss} KiB, C+ {crss} KiB")
    gsize = os.path.getsize(GOOSE)
    csize = os.path.getsize(CPLUS)
    print(f"binary size: Goose {gsize} bytes, C+ {csize} bytes ({csize / gsize:.2f}x)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
