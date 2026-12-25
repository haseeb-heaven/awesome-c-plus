#!/usr/bin/env python3
"""Benchmark cwireshark on a synthetic 200k-packet capture.

Measures end-to-end wall time for:
  * table   — dissect every packet and format the packet list
  * filter  — dissect every packet and evaluate a display filter
  * fields  — dissect and export selected fields
  * json    — dissect and serialise JSON (50k packets)
and compares raw read throughput with tcpdump (when installed).
"""
from __future__ import annotations

import argparse
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
BIN = os.path.join(ROOT, "apps", "cwireshark", "bin", "cwireshark")
GEN_DIR = os.path.join(ROOT, "tests", "cwireshark")
sys.path.insert(0, GEN_DIR)
import pcapgen  # noqa: E402


def time_cmd(cmd, runs=3, stdout=subprocess.DEVNULL):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        rc = subprocess.run(cmd, stdout=stdout, stderr=subprocess.DEVNULL)
        times.append(time.perf_counter() - t0)
        if rc.returncode != 0:
            raise SystemExit(f"command failed ({rc.returncode}): {' '.join(cmd)}")
    return statistics.median(times), min(times)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--packets", type=int, default=200_000)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    if not os.path.exists(BIN):
        subprocess.run([os.path.join(ROOT, "apps", "cwireshark", "build.sh")], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)

    tmp = tempfile.mkdtemp(prefix="cwireshark-bench-")
    big = os.path.join(tmp, "big.pcap")
    try:
        t0 = time.perf_counter()
        pcapgen.build_large_capture(big, args.packets)
        gen_s = time.perf_counter() - t0
        size = os.path.getsize(big)
        # count average packet size from the first 1000 packets in the generator set
        sample = pcapgen.build_large_capture and None
        del sample
        results = []

        def report(name, med, best, packets):
            pps = packets / med
            mbps = (size / 1e6) / med
            results.append({"name": name, "median_s": med, "best_s": best, "packets_per_s": pps, "mb_per_s": mbps})
            print(f"{name:<34} {med:8.3f} s {pps:14,.0f} pkt/s {mbps:8.1f} MB/s")

        print(f"capture: {args.packets:,} packets, {size / 1e6:.1f} MB, generated in {gen_s:.2f}s")
        print(f"{'benchmark':<34} {'time':>10} {'throughput':>20} {'bytes/s':>14}")
        med, best = time_cmd([BIN, "-r", big, "-q"], args.runs)
        report("dissect + table (-q)", med, best, args.packets)
        med, best = time_cmd([BIN, "-r", big, "-Y", "tcp.port == 80", "-q"], args.runs)
        report("dissect + filter", med, best, args.packets)
        med, best = time_cmd([BIN, "-r", big, "-T", "fields", "-e", "frame.number", "-e", "ip.src",
                              "-e", "protocol", "-e", "frame.len"], args.runs)
        report("dissect + fields export", med, best, args.packets)
        small = os.path.join(tmp, "small.pcap")
        small_n = min(50_000, args.packets)
        pcapgen.build_large_capture(small, small_n)
        med, best = time_cmd([BIN, "-r", small, "-T", "json"], args.runs)
        results.append({"name": "dissect + json (50k)", "median_s": med, "best_s": best,
                        "packets_per_s": small_n / med, "mb_per_s": (os.path.getsize(small) / 1e6) / med})
        print(f"{'dissect + json (' + str(small_n // 1000) + 'k)':<34} {med:8.3f} s {small_n / med:14,.0f} pkt/s {(os.path.getsize(small) / 1e6) / med:8.1f} MB/s")
        # baseline: tcpdump raw read (no text formatting)
        tcpdump = shutil.which("tcpdump")
        if tcpdump:
            med, best = time_cmd([tcpdump, "-r", big, "-nn", "-w", os.devnull], args.runs)
            report("tcpdump -r -nn -w /dev/null", med, best, args.packets)
        tshark = shutil.which("tshark")
        print("tshark:", "present" if tshark else "not installed on this machine")
        if args.json:
            import json
            print(json.dumps(results, indent=2))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
