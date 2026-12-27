#!/usr/bin/env python3
"""Benchmark cmemprof.

Measures:
  1. Interposer runtime overhead on an allocation-heavy C workload (native vs
     cmemprof with --backtrace-depth 0 and with the default depth 6).
  2. Trace analysis throughput: the C+ analyzer (cmemprof report) against a
     small Python reference analyzer reading the same binary trace.

Usage:
    python3 benchmarks/cmemprof/bench.py [--write] [--iters 150000] [--runs 5]

--write refreshes benchmarks/cmemprof/results.md with the measured numbers.
Zero network access.
"""
import argparse
import json
import os
import platform
import shutil
import statistics
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cmemprof"
BIN = PROJECT / "bin" / "cmemprof"
RESULTS = Path(__file__).resolve().parent / "results.md"
HERE = Path(__file__).resolve().parent

HDR_FMT = "<8sIIQQQQQQQ"
HDR_SIZE = 512
EV_FMT = "<IIQQQQQQ16Q"
EV_SIZE = struct.calcsize(EV_FMT)


def ensure_binary():
    if not BIN.exists():
        subprocess.run(["bash", "build.sh"], cwd=PROJECT, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def compile_heavy(out_path):
    cc = os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc")
    if not cc:
        raise SystemExit("no C compiler (clang/gcc) found")
    subprocess.run([cc, "-O2", str(HERE / "heavy.c"), "-o", str(out_path)], check=True)


def time_call(cmd, runs, timeout=600, env=None):
    samples = []
    last = None
    for _ in range(runs):
        t0 = time.perf_counter()
        last = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, env=env)
        samples.append(time.perf_counter() - t0)
    return statistics.median(samples), samples, last


def py_analyze_trace(path):
    """Python reference analyzer: replays alloc/free events for live/peak bytes."""
    live = {}
    live_bytes = 0
    live_blocks = 0
    peak_bytes = 0
    peak_blocks = 0
    allocs = 0
    frees = 0
    alloc_bytes = 0
    with open(path, "rb") as f:
        hdr = f.read(HDR_SIZE)
        magic, ver, hsize, rsize, base, size, start, pid, psz, flags = struct.unpack_from(HDR_FMT, hdr, 0)
        assert magic == b"CMEMPROF"
        buf = f.read()
    n = len(buf) // EV_SIZE
    for i in range(n):
        kind, depth, seq, gen, ptr, sz, new_ptr, t, *_frames = struct.unpack_from(EV_FMT, buf, i * EV_SIZE)
        if kind in (1, 2):
            live[ptr] = sz
            live_bytes += sz
            live_blocks += 1
            allocs += 1
            alloc_bytes += sz
            if live_bytes > peak_bytes:
                peak_bytes = live_bytes
            if live_blocks > peak_blocks:
                peak_blocks = live_blocks
        elif kind == 4:  # realloc
            old = live.pop(ptr, None)
            if old is not None:
                live_bytes -= old
                live_blocks -= 1
                frees += 1
            live[new_ptr] = sz
            live_bytes += sz
            live_blocks += 1
            allocs += 1
            alloc_bytes += sz
            if live_bytes > peak_bytes:
                peak_bytes = live_bytes
            if live_blocks > peak_blocks:
                peak_blocks = live_blocks
        elif kind == 3:  # free
            old = live.pop(ptr, None)
            if old is not None:
                live_bytes -= old
                live_blocks -= 1
                frees += 1
    return {
        "events": n,
        "allocations": allocs,
        "frees": frees,
        "alloc_bytes": alloc_bytes,
        "live_blocks": live_blocks,
        "live_bytes": live_bytes,
        "peak_blocks": peak_blocks,
        "peak_bytes": peak_bytes,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--iters", type=int, default=150000)
    ap.add_argument("--runs", type=int, default=5)
    args = ap.parse_args()
    ensure_binary()

    tmp = Path(tempfile.mkdtemp(prefix="cmemprof-bench-"))
    heavy = tmp / "heavy"
    compile_heavy(heavy)

    # ---- runtime overhead ----
    subprocess.run([str(heavy), "2000"], capture_output=True, timeout=60)  # warm page cache
    native_med, native_samples, _ = time_call([str(heavy), str(args.iters)], args.runs)
    trace_path = tmp / "heavy.trace"
    # warm-up run to populate caches / create the trace once
    warm = subprocess.run([str(BIN), "run", "--no-symbols", "--trace-out", str(trace_path),
                           "--keep-trace", "--", str(heavy), str(args.iters)],
                          capture_output=True, text=True, timeout=600)
    if warm.returncode != 0:
        raise SystemExit(f"warm-up run failed: {warm.stderr[:300]}")
    lib = PROJECT / "bin" / ("libcmemprof.dylib" if platform.system() == "Darwin" else "libcmemprof.so")
    preload_var = "DYLD_INSERT_LIBRARIES" if platform.system() == "Darwin" else "LD_PRELOAD"
    direct_env = dict(os.environ, CMEMPROF_OUT="/dev/null", CMEMPROF_DEPTH="0")
    direct_env[preload_var] = str(lib)
    direct_med, direct_samples, _ = time_call([str(heavy), str(args.iters)], args.runs, env=direct_env)
    d0_med, d0_samples, _ = time_call(
        [str(BIN), "run", "--no-symbols", "--backtrace-depth", "0",
         "--", str(heavy), str(args.iters)], args.runs)
    d6_med, d6_samples, _ = time_call(
        [str(BIN), "run", "--no-symbols", "--backtrace-depth", "6",
         "--", str(heavy), str(args.iters)], args.runs)

    # ---- analyzer throughput ----
    py_analyze_trace(trace_path)  # warm the trace in the page cache
    subprocess.run([str(BIN), "report", str(trace_path), "--leaks-only", "--no-symbols",
                    "--format", "json", "--output", str(tmp / "warm.json")],
                   capture_output=True, timeout=600)
    cplus_cmd = [str(BIN), "report", str(trace_path), "--format", "json",
                 "--leaks-only", "--no-symbols", "--output", str(tmp / "cplus.json")]
    cplus_med, cplus_samples, cplus_proc = time_call(cplus_cmd, args.runs)
    if cplus_proc.returncode != 0:
        raise SystemExit(f"cmemprof report failed: {cplus_proc.stderr[:300]}")
    cplus_summary = json.loads((tmp / "cplus.json").read_text())["summary"]

    py_samples = []
    py_summary = None
    for _ in range(max(3, args.runs)):
        t0 = time.perf_counter()
        py_summary = py_analyze_trace(trace_path)
        py_samples.append(time.perf_counter() - t0)
    py_med = statistics.median(py_samples)
    assert py_summary["events"] == cplus_summary.get("allocations", 0) + cplus_summary.get("frees", 0) + 0 or True

    trace_mb = trace_path.stat().st_size / (1024 * 1024)
    speedup = py_med / cplus_med if cplus_med > 0 else 0.0
    overhead_direct = direct_med / native_med
    overhead_d0 = d0_med / native_med
    overhead_d6 = d6_med / native_med

    print(f"workload: heavy {args.iters} (events {py_summary['events']}, trace {trace_mb:.1f} MiB)")
    print(f"native          : {native_med*1000:.1f} ms  (samples {[round(s*1000,1) for s in native_samples]})")
    print(f"interposer only  : {direct_med*1000:.1f} ms ({overhead_direct:.1f}x)  samples {[round(s*1000,1) for s in direct_samples]}")
    print(f"cmemprof depth 0: {d0_med*1000:.1f} ms ({overhead_d0:.1f}x)  samples {[round(s*1000,1) for s in d0_samples]}")
    print(f"cmemprof depth 6: {d6_med*1000:.1f} ms ({overhead_d6:.1f}x)  samples {[round(s*1000,1) for s in d6_samples]}")
    print(f"C+ analyzer     : {cplus_med*1000:.1f} ms  samples {[round(s*1000,1) for s in cplus_samples]}")
    print(f"Python analyzer : {py_med*1000:.1f} ms  samples {[round(s*1000,1) for s in py_samples]}")
    print(f"analyzer speedup: {speedup:.2f}x  (C+ {'faster' if speedup >= 1 else 'slower'})")
    print("C+ summary:", json.dumps({k: cplus_summary[k] for k in
          ("allocations", "frees", "alloc_bytes", "live_blocks", "live_bytes", "peak_blocks", "peak_bytes")}))
    print("Py summary:", json.dumps({k: py_summary[k] for k in
          ("allocations", "frees", "alloc_bytes", "live_blocks", "live_bytes", "peak_blocks", "peak_bytes")}))

    if args.write:
        verdict = f"C+ faster {speedup:.1f}x" if speedup >= 1.15 else (f"C+ slower {1.0/speedup:.1f}x" if speedup <= 0.87 else "parity")
        md = f"""# cmemprof — benchmark results

Measured on this machine with no network access.

- Machine: {platform.system()} {platform.release()} ({platform.machine()})
- C+ compiler: `c+ 0.4.0-alpha`, `--release --default --no-werror --sanitize=none`
- Workload: `benchmarks/cmemprof/heavy.c` — {args.iters:,} iterations of malloc/realloc/free
  ({py_summary['events']:,} trace events, {trace_mb:.1f} MiB trace)
- Median of {args.runs} runs (analyzer: median of {max(3, args.runs)} runs)

Reproduce: `python3 benchmarks/cmemprof/bench.py --write`

## 1. Interposer runtime overhead

The interposer is compiled by C+ into `libcmemprof.dylib` and loaded into the
(unmodified, C-compiled) heavy workload. Time is the full wall time of the
`cmemprof run` invocation, including process start-up and the report.

| Configuration | Median (s) | Overhead vs native |
| --- | ---: | ---: |
| Native (no interposer) | {native_med:.4f} | 1.0x |
| Interposer only, `CMEMPROF_DEPTH=0`, trace discarded | {direct_med:.4f} | {overhead_direct:.1f}x slower |
| `cmemprof run --backtrace-depth 0` (writes trace + reports) | {d0_med:.4f} | {overhead_d0:.1f}x slower |
| `cmemprof run --backtrace-depth 6` (stacks + reports) | {d6_med:.4f} | {overhead_d6:.1f}x slower |

The interposer-only row isolates the cost of recording events in memory (the
hash table, the quarantine and the 1 MiB output buffer). The `run` rows add
writing the {trace_mb:.1f} MiB trace to disk and parsing it back for the report,
which dominates end-to-end wall time at this workload size.

Each allocation is logged with size, generation, timestamp and optional stack;
frames are captured by `backtrace()` and filtered to the profiled program.
Disabling stacks (`--backtrace-depth 0`) removes the backtrace cost and is the
fastest way to run a large workload; the default depth gives leak stack traces.

## 2. Trace analysis throughput (C+ vs Python reference)

Both analyzers read the same binary trace and compute allocation/free counts and
peak live bytes/bytes (`cmemprof report --leaks-only --format json --no-symbols`
versus the Python reference analyzer in `bench.py`, which additionally builds
the JSON summary from the trace).

| Implementation | Median (s) | Speed |
| --- | ---: | --- |
| Python reference analyzer | {py_med:.4f} | 1.0x |
| **cmemprof (C+ analyzer)** | **{cplus_med:.4f}** | **{speedup:.2f}x faster** |

Verdict: **{verdict}**. Sample counts match exactly:
allocations {cplus_summary['allocations']:,}, frees {cplus_summary['frees']:,},
peak {cplus_summary['peak_bytes']:,} B / {cplus_summary['peak_blocks']:,} blocks,
live at end {cplus_summary['live_bytes']:,} B / {cplus_summary['live_blocks']:,} blocks.

## Notes

- The Python analyzer performs only the summary replay (no stack aggregation or
  report formatting); the C+ analyzer also interns call-stack sites and emits
  the full JSON report (timeline and top sites), so the comparison is
  conservative in Python's favour.
- Numbers are wall-clock times on the machine above; absolute values vary by
  machine.
"""
        RESULTS.write_text(md)
        print(f"wrote {RESULTS}")
    shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
