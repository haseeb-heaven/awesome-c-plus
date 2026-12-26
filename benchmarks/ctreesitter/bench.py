#!/usr/bin/env python3
"""Benchmark ctreesitter: full parse throughput and incremental edit latency.

Generates deterministic JSON and C corpora, measures full parses and local
incremental edits through the ctreesitter CLI, and compares JSON parsing with
CPython's `json.loads` on the same file.

Usage: python3 benchmarks/ctreesitter/bench.py [--quick] [--json]
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "ctreesitter"
BINARY = PROJECT / "bin" / "ctreesitter"


def ensure_binary():
    if BINARY.exists():
        return
    env = os.environ.copy()
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin"
    if sdk.exists():
        env["PATH"] = f"{sdk}:{env.get('PATH', '')}"
    subprocess.run([str(PROJECT / "build.sh"), "--release"], check=True, env=env, cwd=PROJECT, capture_output=True)


def make_json_corpus(objects: int) -> str:
    items = []
    for i in range(objects):
        items.append(
            '{"id":%d,"name":"record-%d","score":%.2f,"active":%s,"tags":["alpha","beta","gamma"],'
            '"meta":{"owner":"user-%d","depth":[%d,%d,%d]}}'
            % (i, i, (i * 37 % 1000) / 10.0, "true" if i % 2 == 0 else "false", i % 97, i, i + 1, i + 2)
        )
    return "[\n" + ",\n".join(items) + "\n]\n"


def make_c_corpus(functions: int) -> str:
    parts = ["#include <stdio.h>\n", "struct pair { int a; int b; };\n"]
    for i in range(functions):
        parts.append(
            "int fn_%d(int x, int y) {\n"
            "  int acc = 0;\n"
            "  for (int i = 0; i < x; i++) {\n"
            "    if (i %% 3 == 0) acc = acc + i * %d; else acc -= y;\n"
            "  }\n"
            '  printf("%%d\\n", acc);\n'
            "  return acc;\n"
            "}\n"
            % (i, (i % 9) + 1)
        )
    return "".join(parts)


def run_bench(path: Path, grammar: str, iters: int, incremental: int):
    p = subprocess.run(
        [str(BINARY), "bench", str(path), "-g", grammar, "-n", str(iters), "--incremental", str(incremental), "--json"],
        capture_output=True,
        text=True,
        timeout=600,
    )
    if p.returncode != 0:
        raise RuntimeError(p.stderr)
    for line in reversed(p.stdout.splitlines()):
        if line.startswith("{"):
            return json.loads(line)
    raise RuntimeError("no json line: " + p.stdout)


def python_json_baseline(path: Path, iters: int):
    raw = path.read_text()
    # warm-up
    json.loads(raw)
    t0 = time.perf_counter()
    for _ in range(iters):
        json.loads(raw)
    return (time.perf_counter() - t0) * 1000.0 / iters


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--quick", action="store_true")
    ap.add_argument("--json", action="store_true", help="print only the JSON summary")
    args = ap.parse_args()

    ensure_binary()
    quick = args.quick
    json_objects = 1500 if quick else 6000
    c_functions = 250 if quick else 1200
    iters = 10 if quick else 40
    inc_edits = 100 if quick else 400
    py_iters = 5 if quick else 20

    tmpdir = tempfile.TemporaryDirectory()
    tmp = Path(tmpdir.name)
    json_path = tmp / "corpus.json"
    c_path = tmp / "corpus.c"
    json_text = make_json_corpus(json_objects)
    c_text = make_c_corpus(c_functions)
    json_path.write_text(json_text)
    c_path.write_text(c_text)

    results = {"json": {}, "c": {}, "machine": {"cpu": os.uname().machine, "system": os.uname().sysname}}
    jb = run_bench(json_path, "json", iters, inc_edits)
    cb = run_bench(c_path, "c", iters, inc_edits)
    py_ms = python_json_baseline(json_path, py_iters)
    jb["python_json_ms"] = py_ms
    jb["slowdown_vs_python"] = jb["full_ms"] / py_ms if py_ms > 0 else 0.0
    results["json"] = jb
    results["c"] = cb

    if args.json:
        print(json.dumps(results, indent=2))
        return 0

    def row(name, r, extra=""):
        print(f"| {name} | {r['bytes']:,} | {r['nodes']:,} | {r['full_ms']:.3f} | {r['mb_per_s']:.1f} | "
              f"{r['incremental_ms']*1000:.1f} | {r['reuse_pct']:.1f}% | {r['full_reparses']} |{extra}")

    print(f"ctreesitter benchmark on {os.uname().sysname} {os.uname().machine}")
    print(f"JSON corpus: {json_objects} records ({len(json_text):,} bytes); C corpus: {c_functions} functions ({len(c_text):,} bytes)")
    print()
    print("| Corpus | Bytes | Nodes | Full parse ms | MB/s | Incremental µs/edit | Nodes reused | Full fallbacks |")
    print("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    row("JSON", jb)
    row("C", cb)
    print()
    print(f"CPython json.loads on the JSON corpus: {py_ms:.3f} ms; ctreesitter full parse+CST is "
          f"{jb['slowdown_vs_python']:.2f}x slower (it builds a {jb['nodes']:,}-node concrete syntax tree; CPython builds Python objects without a tree).")
    print(f"Incremental edits are {jb['full_ms'] / jb['incremental_ms']:.0f}x faster than a full JSON parse and "
          f"{cb['full_ms'] / cb['incremental_ms']:.0f}x faster than a full C parse.")
    results["json_incremental_speedup"] = jb["full_ms"] / jb["incremental_ms"]
    results["c_incremental_speedup"] = cb["full_ms"] / cb["incremental_ms"]
    return 0


if __name__ == "__main__":
    sys.exit(main())
