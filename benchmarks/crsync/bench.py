#!/usr/bin/env python3
"""Reproducible benchmark for crsync against the system rsync (openrsync).

Measures:
  1. 64 MiB file, 64-byte in-place mutation (same size)    -> delta efficiency + latency
  2. 64 MiB file, 64 KiB insertion at the front (shift)    -> rolling-match recovery
  3. 64 MiB file, second identical sync (no change)        -> quick-check rescan
  4. 64 MiB file, first full sync                           -> throughput vs rsync/cp
  5. 300 small files tree: fresh sync, no-op rescan, 1 changed file

Usage:  python3 benchmarks/crsync/bench.py [--runs N] [--json OUT]
Requires: apps/crsync/bin/crsync (run apps/crsync/build.sh first), /usr/bin/rsync.
"""
import argparse
import hashlib
import json
import os
import random
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CRSYNC = ROOT / "apps" / "crsync" / "bin" / "crsync"
RSYNC = shutil.which("rsync") or "/usr/bin/rsync"
MIB = 1024 * 1024


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def dir_digest(root: Path) -> dict:
    out = {}
    for p in sorted(root.rglob("*")):
        if p.is_file():
            out[str(p.relative_to(root))] = sha256_file(p)
    return out


def run_timed(cmd, cwd=None):
    t0 = time.perf_counter()
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    dt = time.perf_counter() - t0
    if r.returncode != 0:
        raise RuntimeError(f"command failed: {cmd}\n{r.stdout}\n{r.stderr}")
    return dt, r.stdout + r.stderr


def parse_crsync_sent(out: str):
    sent = 0
    literal = 0
    matched_bytes = 0
    for line in out.splitlines():
        if line.startswith("sent "):
            sent = int(line.split()[1])
        if line.startswith("total size"):
            literal = int(line.split("literal ")[1].split(" ")[0])
            matched_bytes = int(line.split("matched ")[1].split("(")[1].split(" ")[0])
    return sent, literal, matched_bytes


def parse_rsync(out: str):
    sent = 0
    literal = 0
    matched = 0
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("Total sent:"):
            sent = int(s.split(":")[1].strip().split()[0])
        if s.startswith("Unmatched data:"):
            literal = int(s.split(":")[1].strip().split()[0])
        if s.startswith("Matched data:"):
            matched = int(s.split(":")[1].strip().split()[0])
    return sent, literal, matched


def median_ms(fn, runs):
    times = []
    last = None
    for _ in range(runs):
        dt, last = fn()
        times.append(dt * 1000.0)
    return statistics.median(times), last


def bench_big_file(tmp: Path, runs: int, results: list):
    size = 64 * MIB
    rng = random.Random(20261226)
    base = rng.randbytes(size)
    mutated = bytearray(base)
    mutated[32 * MIB:32 * MIB + 64] = rng.randbytes(64)
    mutated = bytes(mutated)
    inserted = base[:4096] + rng.randbytes(64 * 1024) + base[4096:]

    src = tmp / "src"
    dst = tmp / "dst"
    src.mkdir()
    dst.mkdir()
    src_file = src / "huge.bin"
    dst_file = dst / "huge.bin"

    def reset(content_src: bytes, content_dst: bytes, mtime_src: float, mtime_dst: float):
        src_file.write_bytes(content_src)
        dst_file.write_bytes(content_dst)
        os.utime(src_file, (mtime_src, mtime_src))
        os.utime(dst_file, (mtime_dst, mtime_dst))

    # 1. in-place mutation
    for tool in ("crsync", "rsync"):
        def op(tool=tool):
            reset(mutated, base, 1_700_000_100, 1_700_000_000)
            if tool == "crsync":
                return run_timed([str(CRSYNC), "-a", "--stats", f"{src}/", str(dst)])
            return run_timed([RSYNC, "-a", "--stats", f"{src}/", str(dst)])
        ms, out = median_ms(op, runs)
        if tool == "crsync":
            sent, literal, matched = parse_crsync_sent(out)
        else:
            sent, literal, matched = parse_rsync(out)
        assert sha256_file(dst_file) == hashlib.sha256(mutated).hexdigest()
        results.append(dict(workload="64 MiB, 64-byte in-place mutation", tool=tool,
                            median_ms=round(ms, 1), sent_bytes=sent, literal_bytes=literal,
                            matched_bytes=matched))

    # 2. 64 KiB insertion at the front
    for tool in ("crsync", "rsync"):
        def op(tool=tool):
            reset(inserted, base, 1_700_000_100, 1_700_000_000)
            if tool == "crsync":
                return run_timed([str(CRSYNC), "-a", "--stats", f"{src}/", str(dst)])
            return run_timed([RSYNC, "-a", "--stats", f"{src}/", str(dst)])
        ms, out = median_ms(op, runs)
        if tool == "crsync":
            sent, literal, matched = parse_crsync_sent(out)
        else:
            sent, literal, matched = parse_rsync(out)
        assert sha256_file(dst_file) == hashlib.sha256(inserted).hexdigest()
        results.append(dict(workload="64 MiB, 64 KiB inserted at front", tool=tool,
                            median_ms=round(ms, 1), sent_bytes=sent, literal_bytes=literal,
                            matched_bytes=matched))

    # 3. no-op rescan
    for tool in ("crsync", "rsync"):
        reset(base, base, 1_700_000_000, 1_700_000_000)

        def op(tool=tool):
            if tool == "crsync":
                return run_timed([str(CRSYNC), "-a", "--stats", f"{src}/", str(dst)])
            return run_timed([RSYNC, "-a", "--stats", f"{src}/", str(dst)])
        ms, out = median_ms(op, runs)
        if tool == "crsync":
            sent, literal, matched = parse_crsync_sent(out)
        else:
            sent, literal, matched = parse_rsync(out)
        results.append(dict(workload="64 MiB, unchanged (no-op rescan)", tool=tool,
                            median_ms=round(ms, 1), sent_bytes=sent, literal_bytes=literal,
                            matched_bytes=matched))

    # 4. first full sync (fresh destination each run)
    full_dst = tmp / "full_dst"
    for tool in ("crsync", "rsync"):
        def op(tool=tool):
            if full_dst.exists():
                shutil.rmtree(full_dst)
            full_dst.mkdir()
            if tool == "crsync":
                return run_timed([str(CRSYNC), "-a", "--stats", f"{src}/", str(full_dst)])
            return run_timed([RSYNC, "-a", "--stats", f"{src}/", str(full_dst)])
        ms, out = median_ms(op, runs)
        if tool == "crsync":
            sent, literal, matched = parse_crsync_sent(out)
        else:
            sent, literal, matched = parse_rsync(out)
        results.append(dict(workload="64 MiB, first full sync", tool=tool,
                            median_ms=round(ms, 1), sent_bytes=sent, literal_bytes=literal,
                            matched_bytes=matched))


def bench_small_files(tmp: Path, runs: int, results: list):
    rng = random.Random(7)
    src = tmp / "small_src"
    src.mkdir()
    for i in range(300):
        d = src / f"dir{i % 12:02d}"
        d.mkdir(exist_ok=True)
        (d / f"file{i:03d}.dat").write_bytes(rng.randbytes(512 + (i * 37) % 8000))
    total = sum(p.stat().st_size for p in src.rglob("*") if p.is_file())

    for tool in ("crsync", "rsync"):
        dst = tmp / f"small_dst_{tool}"

        def op(tool=tool, dst=dst):
            if dst.exists():
                shutil.rmtree(dst)
            dst.mkdir()
            if tool == "crsync":
                return run_timed([str(CRSYNC), "-a", f"{src}/", str(dst)])
            return run_timed([RSYNC, "-a", f"{src}/", str(dst)])
        ms, _ = median_ms(op, runs)
        assert dir_digest(src) == dir_digest(dst)
        results.append(dict(workload=f"300 small files ({total} B), fresh sync", tool=tool,
                            median_ms=round(ms, 1), sent_bytes=None, literal_bytes=None,
                            matched_bytes=None))

        # no-op rescan
        def rescan(tool=tool, dst=dst):
            if tool == "crsync":
                return run_timed([str(CRSYNC), "-a", f"{src}/", str(dst)])
            return run_timed([RSYNC, "-a", f"{src}/", str(dst)])
        ms, _ = median_ms(rescan, runs)
        results.append(dict(workload=f"300 small files ({total} B), no-op rescan", tool=tool,
                            median_ms=round(ms, 1), sent_bytes=None, literal_bytes=None,
                            matched_bytes=None))

        # one changed file
        target = src / "dir00" / "file000.dat"
        original = target.read_bytes()
        changed = original + b"one more line\n"

        def one_changed(tool=tool, dst=dst):
            target.write_bytes(changed)
            os.utime(target, (time.time() + 5, time.time() + 5))
            if tool == "crsync":
                return run_timed([str(CRSYNC), "-a", f"{src}/", str(dst)])
            return run_timed([RSYNC, "-a", f"{src}/", str(dst)])
        ms, _ = median_ms(one_changed, runs)
        assert (dst / "dir00" / "file000.dat").read_bytes() == changed
        target.write_bytes(original)
        os.utime(target, (time.time() - 5, time.time() - 5))
        results.append(dict(workload=f"300 small files ({total} B), 1 file changed", tool=tool,
                            median_ms=round(ms, 1), sent_bytes=None, literal_bytes=None,
                            matched_bytes=None))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--json", default=str(Path(__file__).with_name("results.json")))
    args = ap.parse_args()

    if not CRSYNC.exists():
        sys.exit(f"crsync binary not found at {CRSYNC}; run apps/crsync/build.sh first")
    if not Path(RSYNC).exists():
        sys.exit("system rsync not found")

    results = []
    with tempfile.TemporaryDirectory(prefix="crsync-bench-") as td:
        tmp = Path(td)
        bench_big_file(tmp, args.runs, results)
        bench_small_files(tmp, args.runs, results)

    rsync_version = subprocess.run([RSYNC, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    crsync_version = subprocess.run([str(CRSYNC), "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    payload = dict(date=time.strftime("%Y-%m-%d"), runs=args.runs, crsync=crsync_version,
                   rsync=rsync_version, results=results)

    print(f"crsync benchmark ({crsync_version}; baseline {rsync_version}; median of {args.runs})")
    print(f"{'workload':44s} {'tool':7s} {'median ms':>10s} {'sent B':>12s} {'literal B':>12s} {'matched B':>12s}")
    for r in results:
        def fmt(v):
            return "-" if v is None else f"{v:,}"
        print(f"{r['workload']:44s} {r['tool']:7s} {r['median_ms']:10.1f} "
              f"{fmt(r['sent_bytes']):>12s} {fmt(r['literal_bytes']):>12s} {fmt(r['matched_bytes']):>12s}")

    with open(args.json, "w") as f:
        json.dump(payload, f, indent=2)
    print(f"\nwrote {args.json}")


if __name__ == "__main__":
    main()
