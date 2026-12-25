#!/usr/bin/env python3
"""Benchmark python-parser (C+) against CPython's own ast.parse.

Usage:
    python3 benchmarks/python-parser/bench.py [--runs 15] [--write]

--write updates benchmarks/python-parser/results.md with the measured numbers.
All numbers come from this machine; nothing is hard-coded.
"""
import argparse
import ast
import json
import os
import platform
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "compilers-infra" / "python-parser"
BIN = PROJECT / "bin" / "python-parser"
SAMPLE = ROOT / "tests" / "python-parser" / "corpus" / "sample_1000.py"
RESULTS = Path(__file__).resolve().parent / "results.md"


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk/bin") + os.pathsep + env.get("PATH", "")
    subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)


def time_cmd(cmd, runs):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        times.append(time.perf_counter() - t0)
    return times


def time_python_parse(src, runs):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        ast.parse(src)
        times.append(time.perf_counter() - t0)
    return times


def time_python_parse_subprocess(src_path, runs):
    cmd = [sys.executable, "-c",
           "import ast,sys; ast.parse(open(sys.argv[1]).read())", str(src_path)]
    return time_cmd(cmd, runs)


def time_node_count(runs):
    """Parse + walk the CPython AST (comparable to our --stats node count)."""
    src = SAMPLE.read_text()
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        tree = ast.parse(src)
        sum(1 for _ in ast.walk(tree))
        times.append(time.perf_counter() - t0)
    return times


def summarize(times):
    return {
        "median_ms": statistics.median(times) * 1000.0,
        "min_ms": min(times) * 1000.0,
        "mean_ms": statistics.mean(times) * 1000.0,
        "stdev_ms": statistics.pstdev(times) * 1000.0 if len(times) > 1 else 0.0,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=15)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    ensure_binary()

    src_path = SAMPLE
    text = src_path.read_text()
    n_lines = text.count("\n") + 1
    n_bytes = len(text.encode())
    n_nodes_py = sum(1 for _ in ast.walk(ast.parse(text)))

    # node count from the C+ parser (also validates it parses the same input)
    stats = subprocess.run([str(BIN), "--stats", str(src_path)], check=True,
                           capture_output=True, text=True).stdout
    stats_map = dict(line.split(": ") for line in stats.strip().splitlines())
    n_tokens = int(stats_map["tokens"])
    n_nodes = int(stats_map["nodes"])

    # warm the page cache
    subprocess.run([str(BIN), str(src_path)], check=True, stdout=subprocess.DEVNULL)

    r_c = time_cmd([str(BIN), "--stats", str(src_path)], args.runs)
    bench_n = 25
    bp = subprocess.run([str(BIN), "--bench", str(bench_n), str(src_path)], check=True,
                        capture_output=True, text=True).stdout
    bmap = dict(line.split(": ") for line in bp.strip().splitlines())
    r_c_inproc = [int(bmap["per_parse_us"]) / 1e6]
    r_c_json = time_cmd([str(BIN), str(src_path)], args.runs)
    r_c_tokens = time_cmd([str(BIN), "--tokens", str(src_path)], args.runs)
    r_py = time_python_parse(text, args.runs)
    r_py_sub = time_python_parse_subprocess(src_path, args.runs)
    r_py_walk = time_node_count(args.runs)

    rows = [
        ("C+ `python-parser --bench 25` (in-process: lex + parse + build AST, per parse)",
         summarize(r_c_inproc)),
        ("C+ `python-parser --stats` (subprocess: lex + parse + build AST)",
         summarize(r_c)),
        ("C+ `python-parser` (subprocess: lex + parse + JSON encode + write)",
         summarize(r_c_json)),
        ("C+ `python-parser --tokens` (subprocess: lex only)", summarize(r_c_tokens)),
        ("CPython 3.15 `ast.parse` (in-process)", summarize(r_py)),
        ("CPython 3.15 `ast.parse` (fresh subprocess, CLI equivalent)",
         summarize(r_py_sub)),
        ("CPython 3.15 `ast.parse` + `ast.walk` (in-process)", summarize(r_py_walk)),
    ]

    def rate(ms):
        return f"{n_bytes / 1e6 / (ms / 1000.0):.1f} MB/s"

    lines = []
    lines.append("## python-parser benchmark\n")
    lines.append(f"- Input: `tests/python-parser/corpus/sample_1000.py` — {n_lines} lines, "
                 f"{n_bytes} bytes, {n_tokens} tokens, {n_nodes} C+ AST nodes "
                 f"({n_nodes_py} CPython AST nodes)")
    lines.append(f"- Host: {platform.processor() or 'arm64'} / {platform.machine()} / macOS "
                 f"{platform.mac_ver()[0]} / Python {platform.python_version()}")
    lines.append(f"- {args.runs} runs each, median reported (wall clock per invocation)\n")
    lines.append("| Measurement | median ms | min ms | mean ms | stdev ms | throughput |")
    lines.append("| --- | ---: | ---: | ---: | ---: | ---: |")
    for label, s in rows:
        lines.append(f"| {label} | {s['median_ms']:.3f} | {s['min_ms']:.3f} | {s['mean_ms']:.3f} | "
                     f"{s['stdev_ms']:.3f} | {rate(s['median_ms'])} |")
    lines.append("")
    c_ms = summarize(r_c_inproc)["median_ms"]
    py_ms = summarize(r_py)["median_ms"]
    py_sub_ms = summarize(r_py_sub)["median_ms"]
    verdict = (f"C+ is {py_ms / c_ms:.2f}x faster" if py_ms > c_ms
               else f"CPython is {c_ms / py_ms:.2f}x faster")
    lines.append(f"- In-process parse: C+ {c_ms:.3f} ms vs CPython `ast.parse` {py_ms:.3f} ms — "
                 f"{verdict} on this input.")
    walk_ms = summarize(r_py_walk)["median_ms"]
    lines.append(f"- C+ in-process parse vs CPython `ast.parse` + `ast.walk`: "
                 f"{walk_ms / c_ms:.2f}x.")
    lines.append(f"- C+ full JSON AST invocation vs CPython subprocess `ast.parse`: "
                 f"{py_sub_ms / summarize(r_c_json)['median_ms']:.2f}x.")
    lines.append("")
    out = "\n".join(lines)
    print(out)

    if args.write:
        header = ("# python-parser — measured results\n\n"
                  "Generated by `python3 benchmarks/python-parser/bench.py --write`.\n"
                  "Numbers are from a single run on the machine named below; re-run to refresh.\n\n")
        RESULTS.write_text(header + out)
        print(f"wrote {RESULTS}")


if __name__ == "__main__":
    main()
