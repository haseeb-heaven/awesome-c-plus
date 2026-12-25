#!/usr/bin/env python3
"""Benchmarks for cplus-anything (checker CLI + differential harness).

Measures on this machine:
  * checker binary size and cold start
  * checker scan throughput over a generated mixed-language corpus (files/s, lines/s)
  * Python regex-scanner baseline over the same corpus
  * differential harness time on the slugify example (build + run, and run only)

Usage:
    python3 benchmarks/cplus-anything/bench.py
    python3 benchmarks/cplus-anything/bench.py --write
"""
import pathlib
import platform
import re
import statistics
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJECT = ROOT / "ai-agents" / "cplus-anything"
CANDIDATES = [
    ROOT / "dist" / "cplus-anything" / "cplus-anything-macos-arm64",
    PROJECT / "bin" / "cplus-anything",
]
BIN = next((p for p in CANDIDATES if p.exists()), None)
DIFFTEST = PROJECT / "scripts" / "difftest.py"
EXAMPLE = PROJECT / "examples" / "slugify"

PY_SAMPLE = '''def process(items, cache={}):
    out = [x.strip() for x in items[1:]]
    try:
        for x in out:
            if x not in cache:
                cache[x] = len(x)
    except KeyError:
        pass
    return dict(cache)
'''
JS_SAMPLE = '''async function load(obj) {
  const v = obj["key"];
  if (v === undefined || v === null) return null;
  const all = [...v, this.value];
  return parseInt(all[0], 10);
}
'''
GO_SAMPLE = '''package main
func work(m map[string]int, items []int) (int, error) {
    defer cleanup()
    go func() { ch <- 1 }()
    out := append(items, 1)
    if err != nil { return 0, err }
    return len(out), nil
}
'''
RS_SAMPLE = '''fn pick<'a>(v: &'a [i32]) -> Result<i32, String> {
    let x = v.iter().map(|n| n.clone()).collect::<Vec<_>>();
    println!("{}", x[0]);
    Ok(x[0])
}
'''
SAMPLES = [("py", PY_SAMPLE), ("js", JS_SAMPLE), ("go", GO_SAMPLE), ("rs", RS_SAMPLE)]

PY_PATTERNS = [
    re.compile(r"\[[^][]*:[^][]*\]"),
    re.compile(r"(try|except|finally)\s*:"),
    re.compile(r"(lambda|yield)"),
    re.compile(r"def\s+\w+\([^)]*=\s*(\[\]|\{\}|set\(\))"),
    re.compile(r"(dict|defaultdict|Counter)\s*[(\[]|\{[^}:]*:[^}]*\}"),
    re.compile(r"(open|io\.open)\s*\("),
    re.compile(r"(undefined|null)"),
    re.compile(r"(async|await|Promise)"),
    re.compile(r"\.\.\."),
    re.compile(r"\[\"['\"]?[A-Za-z_$][^\]]*[\"']\]"),
    re.compile(r"(parseFloat|parseInt|Number\(|toFixed\()"),
    re.compile(r"(defer\s|go\s+func|chan\s|<-|sync\.)"),
    re.compile(r"(append\(|\[[^][]*:[^][]*\])"),
    re.compile(r"(Result<|Option<|\.unwrap\(|\.expect\(|unsafe\s|\.clone\(\)|\.iter\(\)|trait\s|impl\s)"),
]


def timed(cmd, repeat):
    ts = []
    out = None
    for _ in range(repeat):
        t0 = time.perf_counter()
        r = subprocess.run(cmd, capture_output=True, text=True)
        ts.append(time.perf_counter() - t0)
        out = r
    ts.sort()
    return {"min": ts[0] * 1000, "median": statistics.median(ts) * 1000, "p95": ts[int(len(ts) * 0.95) - 1] * 1000, "rc": out.returncode}


def py_scan(files):
    found = 0
    lines = 0
    for path in files:
        for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
            lines += 1
            for pat in PY_PATTERNS:
                if pat.search(line):
                    found += 1
                    break
    return lines, found


def main():
    if BIN is None:
        print("cplus-anything binary not found; run its build.sh first", file=sys.stderr)
        return 1
    size = BIN.stat().st_size
    ver = timed([str(BIN), "version"], 30)

    with tempfile.TemporaryDirectory() as td:
        tdp = pathlib.Path(td)
        files = []
        # 120 files x 80 lines = 9,600 lines of mixed-language code
        for i in range(120):
            ext, sample = SAMPLES[i % len(SAMPLES)]
            p = tdp / f"f{i}.{ext}"
            p.write_text("\n".join(sample.splitlines() * 3) + "\n", encoding="utf-8")
            files.append(p)
        total_lines = sum(len(p.read_text(encoding="utf-8").splitlines()) for p in files)

        runs = []
        out_len = 0
        for _ in range(5):
            t0 = time.perf_counter()
            r = subprocess.run([str(BIN), "scan", "--format", "json"] + [str(p) for p in files], capture_output=True, text=True)
            runs.append(time.perf_counter() - t0)
            out_len = len(r.stdout)
            assert r.returncode in (0, 1), r.stderr
        scan_med = statistics.median(runs)

        py_runs = []
        for _ in range(5):
            t0 = time.perf_counter()
            ln, found = py_scan(files)
            py_runs.append(time.perf_counter() - t0)
        py_med = statistics.median(py_runs)

        # Single small file (startup-dominated)
        one = tdp / "one.py"
        one.write_text(PY_SAMPLE, encoding="utf-8")
        one_med = statistics.median([
            (lambda t0: (subprocess.run([str(BIN), "scan", str(one)], capture_output=True), time.perf_counter() - t0)[1])(time.perf_counter())
            for _ in range(10)
        ])

        # difftest: full (build + run) and prebuilt
        diff_full = []
        for _ in range(3):
            t0 = time.perf_counter()
            r = subprocess.run([sys.executable, str(DIFFTEST), "--python", str(EXAMPLE / "slugify.py"), "--function", "slugify",
                                "--cplus-src", str(EXAMPLE / "slugify.cp"), "--cases", str(EXAMPLE / "cases.json"), "--quiet"],
                               capture_output=True, text=True)
            diff_full.append(time.perf_counter() - t0)
            assert r.returncode == 0, r.stdout + r.stderr
        prebuilt = PROJECT / "bin" / "slugify-port"
        diff_run = None
        if prebuilt.exists():
            diff_run = []
            for _ in range(10):
                t0 = time.perf_counter()
                r = subprocess.run([sys.executable, str(DIFFTEST), "--python", str(EXAMPLE / "slugify.py"), "--function", "slugify",
                                    "--cplus-bin", str(prebuilt), "--cases", str(EXAMPLE / "cases.json"), "--quiet"],
                                   capture_output=True, text=True)
                diff_run.append(time.perf_counter() - t0)
                assert r.returncode == 0, r.stdout + r.stderr

    rows = [
        ("Binary size", f"{size:,} B ({size/1024:.1f} KiB)", "—"),
        ("Cold start `version` (median of 30)", f"{ver['median']:.2f} ms", "—"),
        ("Scan one 8-line Python file (incl. process start, median of 10)", f"{one_med*1000:.1f} ms", "—"),
        (f"Scan {len(files)} files / {total_lines:,} lines (median of 5)", f"{scan_med*1000:.0f} ms · {total_lines/scan_med:,.0f} lines/s · {len(files)/scan_med:.0f} files/s", f"Python regex baseline: {py_med*1000:.0f} ms · {total_lines/py_med:,.0f} lines/s"),
        ("JSON report size for the corpus", f"{out_len:,} B", "—"),
    ]
    if diff_run:
        rows.append(("difftest 16 cases (prebuilt port, median of 10)", f"{statistics.median(diff_run)*1000:.0f} ms", "—"))
    rows.append(("difftest 16 cases (c+ build + run, median of 3)", f"{statistics.median(diff_full)*1000:.0f} ms", "—"))

    md = ["| Operation | cplus-anything (C+ release) | Baseline |", "| --- | ---: | ---: |"]
    md += [f"| {a} | {b} | {c} |" for a, b, c in rows]
    body = "\n".join(md) + "\n"
    info = (f"Measured with `python3 benchmarks/cplus-anything/bench.py` on {platform.system()} {platform.machine()} "
            f"({platform.release()}), Python {platform.python_version()}.")
    print(body)
    print(info)
    if "--write" in sys.argv:
        doc = (
            "# cplus-anything benchmark results\n\n"
            "Binary: `dist/cplus-anything/cplus-anything-macos-arm64`; example port `ai-agents/cplus-anything/bin/slugify-port`.\n\n"
            + body + "\n" + info + "\n\n"
            "Notes:\n\n"
            f"- The corpus is {len(files)} generated files of Python, JS, Go and Rust source, {total_lines:,} lines total.\n"
            "- The Python baseline runs 14 compiled regexes per line and stops at the first hit — the same short-circuit shape as the C+ checker.\n"
            "- `difftest` (build + run) includes one `c+ build --release` of the slugify port; the prebuilt row is harness overhead only.\n"
        )
        (HERE / "results.md").write_text(doc)
        print("wrote", HERE / "results.md")
    return 0


if __name__ == "__main__":
    sys.exit(main())
