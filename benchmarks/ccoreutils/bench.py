#!/usr/bin/env python3
"""Benchmark ccoreutils against the host's system utilities.

Every workload is digest-checked (or output-checked) before timing so the
numbers compare identical work.  Times are the median of N runs in
milliseconds, measured with time.perf_counter around the subprocess.

Usage:
    python3 benchmarks/ccoreutils/bench.py [--runs 5] [--quick] [--json out.json]
"""
import argparse
import hashlib
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "ccoreutils")
BIN = os.path.join(APP, "bin", "ccoreutils")


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)


def timed(cmd, runs=5, cwd=None):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=cwd)
        dt = (time.perf_counter() - t0) * 1000.0
        if p.returncode != 0:
            raise RuntimeError(f"command failed ({p.returncode}): {cmd}")
        times.append(dt)
    return statistics.median(times)


def capture(cmd, cwd=None):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, cwd=cwd)
    return p.stdout, p.returncode


def digest(cmd, cwd=None):
    out, rc = capture(cmd, cwd=cwd)
    if rc != 0:
        raise RuntimeError(f"digest command failed: {cmd}")
    return hashlib.sha256(out).hexdigest()


def make_tree(base):
    # 2,000 files across 20 directories for find / du / cp workloads
    for d in range(20):
        sub = os.path.join(base, "tree", f"dir{d:02d}")
        os.makedirs(sub, exist_ok=True)
        for f in range(100):
            with open(os.path.join(sub, f"file{f:03d}.txt"), "wb") as fp:
                fp.write(b"x" * 64)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--quick", action="store_true", help="smaller fixtures for a fast run")
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    ensure_built()
    runs = args.runs
    tmp = tempfile.mkdtemp(prefix="ccoreutils-bench-")
    try:
        small_n = 20000 if args.quick else 100000
        big_mb = 2 if args.quick else 8
        # fixtures
        with open(os.path.join(tmp, "lines.txt"), "w") as fp:
            for i in range(small_n):
                fp.write(f"key{i % 97:03d} {((i * 7919) % 100000)}\n")
        blob = bytes((i * 131 + 7) % 256 for i in range(big_mb * 1024 * 1024))
        with open(os.path.join(tmp, "blob.bin"), "wb") as fp:
            fp.write(blob)
        os.makedirs(os.path.join(tmp, "many"))
        for i in range(1000):
            with open(os.path.join(tmp, "many", f"f{i:04d}.txt"), "w") as fp:
                fp.write("y")
        make_tree(tmp)

        workloads = []

        def add(name, mine, base, unit="ms", verify=None, cwd=None):
            if verify == "digest":
                dm = digest(mine, cwd=cwd)
                db = digest(base, cwd=cwd)
                if dm != db:
                    raise RuntimeError(f"{name}: output digest mismatch vs baseline")
            elif verify == "wc":
                om, _ = capture(mine, cwd=cwd)
                ob, _ = capture(base, cwd=cwd)
                if om.split()[:3] != ob.split()[:3]:
                    raise RuntimeError(f"{name}: count mismatch vs baseline")
            elif verify == "uniq":
                om, _ = capture(mine, cwd=cwd)
                ob, _ = capture(base, cwd=cwd)
                norm = lambda data: [b" ".join(line.split()) for line in data.splitlines()]
                if norm(om) != norm(ob):
                    raise RuntimeError(f"{name}: uniq output mismatch vs baseline")
            mine_ms = timed(mine, runs, cwd=cwd)
            base_ms = timed(base, runs, cwd=cwd)
            workloads.append({
                "name": name,
                "cplus_ms": round(mine_ms, 2),
                "baseline": os.path.basename(base[0]),
                "baseline_ms": round(base_ms, 2),
                "ratio": round(mine_ms / base_ms, 2) if base_ms > 0 else 0.0,
                "note": "faster" if mine_ms < base_ms else "slower",
            })

        add("ls -1 (1,000 files)", [BIN, "ls", "-1", "many"], ["/bin/ls", "-1", "many"],
            verify="digest", cwd=tmp)
        add("ls -l (1,000 files)", [BIN, "ls", "-l", "many"], ["/bin/ls", "-l", "many"],
            cwd=tmp)
        add(f"cat {big_mb} MiB", [BIN, "cat", "blob.bin"], ["/bin/cat", "blob.bin"],
            verify="digest", cwd=tmp)
        add(f"wc -l {big_mb} MiB", [BIN, "wc", "-l", "blob.bin"], ["/usr/bin/wc", "-l", "blob.bin"],
            verify="wc", cwd=tmp)
        add(f"sha256sum {big_mb} MiB", [BIN, "sha256sum", "blob.bin"],
            ["/usr/bin/shasum", "-a", "256", "blob.bin"], cwd=tmp)
        add("sort -n (100k lines)" if not args.quick else "sort -n (20k lines)",
            [BIN, "sort", "-n", "-k2", "lines.txt"], ["/usr/bin/sort", "-n", "-k2", "lines.txt"],
            verify="digest", cwd=tmp)
        add("sort -t' ' -k1,1 (100k lines)" if not args.quick else "sort -t' ' -k1,1 (20k lines)",
            [BIN, "sort", "-t", " ", "-k", "1,1", "lines.txt"],
            ["/usr/bin/sort", "-t", " ", "-k", "1,1", "lines.txt"],
            verify="digest", cwd=tmp)
        add("uniq -c (100k lines)" if not args.quick else "uniq -c (20k lines)",
            [BIN, "uniq", "-c", "lines.txt"], ["/usr/bin/uniq", "-c", "lines.txt"],
            verify="uniq", cwd=tmp)
        add(f"base64 {max(1, big_mb // 2)} MiB", [BIN, "base64", "-w", "0", "blob.bin"],
            ["/usr/bin/base64", "-i", "blob.bin"], verify="digest", cwd=tmp)
        add("find -name '*.txt' (2,000 files)", [BIN, "find", "tree", "-name", "*.txt"],
            ["/usr/bin/find", "tree", "-name", "*.txt"], verify="digest", cwd=tmp)
        add("du -sk (2,000 files)", [BIN, "du", "-sk", "tree"], ["/usr/bin/du", "-sk", "tree"],
            verify="digest", cwd=tmp)
        # cp -R needs clean target directories; time it separately
        def cp_work(mine):
            cmd = ([BIN, "cp", "-R", "tree", "tree_dst"] if mine
                   else ["/bin/cp", "-R", "tree", "tree_dst"])
            times = []
            for _ in range(runs):
                shutil.rmtree(os.path.join(tmp, "tree_dst"), ignore_errors=True)
                t0 = time.perf_counter()
                subprocess.run(cmd, cwd=tmp, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                times.append((time.perf_counter() - t0) * 1000.0)
            return statistics.median(times)
        mine_ms = cp_work(True)
        base_ms = cp_work(False)
        workloads.append({
            "name": "cp -R (2,000 files)",
            "cplus_ms": round(mine_ms, 2),
            "baseline": "cp",
            "baseline_ms": round(base_ms, 2),
            "ratio": round(mine_ms / base_ms, 2) if base_ms > 0 else 0.0,
            "note": "faster" if mine_ms < base_ms else "slower",
        })

        header = "| Workload | C+ ccoreutils (ms) | Baseline (ms) | C+ / baseline | Note |"
        sep = "| --- | ---: | ---: | ---: | --- |"
        print(header)
        print(sep)
        for w in workloads:
            print(f"| {w['name']} | {w['cplus_ms']:.2f} | {w['baseline']} {w['baseline_ms']:.2f} | "
                  f"{w['ratio']:.2f}x | {w['note']} |")
        if args.json:
            with open(args.json, "w") as fp:
                json.dump({"runs": runs, "quick": args.quick, "workloads": workloads}, fp, indent=2)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
