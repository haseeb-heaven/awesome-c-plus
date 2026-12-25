#!/usr/bin/env python3
"""Benchmark uq (C+) against python3 json on a large generated JSON file.

Workload: generate a large array of records (~N MB), then time
  - uq:     `uq convert --from json --to json --compact file` (parse + write)
  - python: `json.load(file)` + `json.dump(..., compact)` using the stdlib C scanner
and also a single-key extraction (`uq get records[K].payload`).

Usage: python3 benchmarks/uq/bench.py [--records N] [--runs N] [--write]
"""
import argparse
import json
import os
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "cli-devtools", "uq")
BIN = os.path.join(PROJ, "bin", "uq")
RESULTS = os.path.join(HERE, "results.md")

PY_CONVERT = r"""
import json, sys
with open(sys.argv[1], 'rb') as f:
    data = json.load(f)
with open(sys.argv[2], 'w') as f:
    json.dump(data, f, separators=(',', ':'))
"""

PY_GET = r"""
import json, sys
with open(sys.argv[1], 'rb') as f:
    data = json.load(f)
print(data['records'][int(sys.argv[2])]['payload'])
"""


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def generate(path, records):
    recs = []
    for i in range(records):
        recs.append({
            "id": i,
            "name": f"record-{i:06d}",
            "active": (i % 2 == 0),
            "score": round((i * 37 % 1000) / 10.0, 2),
            "tags": ["alpha", "beta", f"t{i % 17}"],
            "payload": f"value-{i}-" + ("x" * 40),
            "nested": {"a": i, "b": [i, i + 1, i + 2], "c": {"deep": i % 7}},
        })
    with open(path, "w") as f:
        json.dump({"version": 1, "generated": True, "records": recs}, f, separators=(",", ":"))
    return os.path.getsize(path)


def timed(cmd, stdout=subprocess.DEVNULL):
    t0 = time.perf_counter()
    p = subprocess.run(cmd, stdout=stdout, stderr=subprocess.PIPE)
    dt = time.perf_counter() - t0
    if p.returncode != 0:
        raise SystemExit(f"command failed ({p.returncode}): {' '.join(cmd)}\n{p.stderr.decode()}")
    return dt


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--records", type=int, default=60000)
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    ensure_built()
    tmp = tempfile.mkdtemp(prefix="uq-bench-")
    try:
        src = os.path.join(tmp, "large.json")
        size = generate(src, args.records)
        uq_out = os.path.join(tmp, "uq_out.json")
        py_out = os.path.join(tmp, "py_out.json")
        py_conv_script = os.path.join(tmp, "py_convert.py")
        py_get_script = os.path.join(tmp, "py_get.py")
        open(py_conv_script, "w").write(PY_CONVERT)
        open(py_get_script, "w").write(PY_GET)
        idx = args.records // 2
        print(f"input: {size/1e6:.2f} MB, {args.records} records")

        def uq_convert():
            return timed([BIN, "convert", "--from", "json", "--to", "json", "--compact", src])

        def py_convert():
            return timed([sys.executable, py_conv_script, src, py_out])

        def uq_get():
            return timed([BIN, "get", f"records[{idx}].payload", "--raw", src])

        def py_get():
            return timed([sys.executable, py_get_script, src, str(idx)])

        uq_convert(); py_convert(); uq_get(); py_get()  # warm-up

        def best(fn):
            s = [fn() for _ in range(args.runs)]
            return min(s), statistics.median(s)

        uc = best(uq_convert)
        pc = best(py_convert)
        ug = best(uq_get)
        pg = best(py_get)

        # verify both converters produce equivalent documents
        with open(uq_out, "wb") as f:
            subprocess.run([BIN, "convert", "--from", "json", "--to", "json", "--compact", src],
                           stdout=f, check=True)
        with open(uq_out) as f:
            a = json.load(f)
        with open(py_out) as f:
            b = json.load(f)
        assert a == b, "uq and python produced different documents"

        print(f"convert  uq {uc[0]*1000:7.1f} ms (min) / {uc[1]*1000:7.1f} ms (median)   "
              f"python {pc[0]*1000:7.1f} / {pc[1]*1000:7.1f}   ratio {pc[0]/uc[0]:.2f}x")
        print(f"get      uq {ug[0]*1000:7.1f} ms (min) / {ug[1]*1000:7.1f} ms (median)   "
              f"python {pg[0]*1000:7.1f} / {pg[1]*1000:7.1f}   ratio {pg[0]/ug[0]:.2f}x")

        md = f"""# uq benchmark results

Measured on this machine: {platform.machine()}, macOS {platform.mac_ver()[0]}, Python {platform.python_version()}, C+ 0.3.3-alpha release build.

## Setup

- Input: generated JSON file `{size/1e6:.2f} MB` — an object with `{args.records}` records, each with
  an int, string, bool, float, a 3-element string array, a 3-element numeric array and a nested
  object. Generated deterministically by `benchmarks/uq/bench.py`.
- `convert`: `uq convert --from json --to json --compact <in>` vs a Python script that does
  `json.load(open(<in>))` and `json.dump(data, f, separators=(",", ":"))` (stdlib C scanner).
  Both parse the whole document into a tree and serialize it back; the test asserts the two
  outputs are equal JSON documents.
- `get`: `uq get records[{idx}].payload --raw <in>` (parse + one lookup) vs a Python script that
  loads the file and prints the same field.
- Each cell is the best (minimum) of {args.runs} runs after one warm-up; medians are in
  parentheses. Both processes are started fresh per run, so start-up cost is included.

## Results

| Workload | uq (C+) best | uq median | python3 json best | python3 median | Python / uq |
| --- | ---: | ---: | ---: | ---: | ---: |
| convert json → json (compact) | {uc[0]*1000:.1f} ms | {uc[1]*1000:.1f} ms | {pc[0]*1000:.1f} ms | {pc[1]*1000:.1f} ms | **{pc[0]/uc[0]:.2f}x** |
| get records[{idx}].payload | {ug[0]*1000:.1f} ms | {ug[1]*1000:.1f} ms | {pg[0]*1000:.1f} ms | {pg[1]*1000:.1f} ms | **{pg[0]/ug[0]:.2f}x** |

Interpretation: a ratio above 1.0x means uq took less time than python3 json (a speedup), below
1.0x means CPython's C-implemented `json` scanner was faster. Measured here: full-file
convert is **{pc[0]/uc[0]:.2f}x** (uq vs python) and the single-field `get` is
**{pg[0]/ug[0]:.2f}x**. uq parses into an arena-allocated node tree with a single free-less
parse pass; CPython's `json` is a C extension inside the interpreter, so performance is
comparable either way depending on the input shape. uq's value is breadth (four formats, one
tree, one dependency-free binary) more than beating CPython on its home turf.

Reproduce: `python3 benchmarks/uq/bench.py --write`
"""
        if args.write:
            with open(RESULTS, "w") as f:
                f.write(md)
            print("wrote", RESULTS)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
