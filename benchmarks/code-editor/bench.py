#!/usr/bin/env python3
"""Benchmarks for code-editor (the GTK4 editor's shared Modern C+ core).

Measures, on this machine:
  * release binary size and the WebAssembly module size
  * headless core selftest wall time
  * core latency on generated 500 KB and 5 MB documents (`--bench <kb>`):
    open (text load + line index), per-keystroke insert and erase, literal
    find / match count, replace-all on a 100 KB slice, whole-document syntax
    highlighting, line/column lookups and a 40-row render frame
  * a Python 3 reference scan of the same 5 MB document for the match-count
    baseline used in the root README table

Writes benchmarks/code-editor/results.json and prints markdown tables.
"""
import json
import platform
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "code-editor"
BIN = PROJECT / "bin" / "code-editor"
DIST = PROJECT / "dist" / "code-editor-macos-arm64"
WASM = ROOT / "web" / "wasm" / "code-editor.wasm"
OUT = Path(__file__).resolve().parent / "results.json"

NEEDLE = "the quick"
LINE = "%05d: the quick brown fox jumps over the lazy dog and keeps running %d\n"


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def make_doc(target_kb: int) -> str:
    lines = target_kb * 1024 // 58 + 1
    return "".join(LINE % (i, i) for i in range(lines))


def parse_bench(stdout: str) -> dict:
    for line in stdout.splitlines():
        if line.startswith("BENCH "):
            data = {}
            for part in line.split()[1:]:
                key, _, value = part.partition("=")
                if "." in value:
                    data[key] = float(value)
                else:
                    data[key] = int(value)
            return data
    raise SystemExit(f"no BENCH line in output:\n{stdout}")


def bench_core(kb: int, rounds: int = 3) -> dict:
    best = None
    for _ in range(rounds):
        r = run([str(BIN), "--bench", str(kb)], timeout=300)
        if r.returncode != 0:
            raise SystemExit(r.stdout + r.stderr)
        data = parse_bench(r.stdout)
        score = data["count_ms"] + data["render_frame_ms"] + data["goto_us"]
        if best is None or score < best[0]:
            best = (score, data)
    return best[1]


def python_scan_ms(text: str, rounds: int = 5) -> float:
    best = 1e9
    for _ in range(rounds):
        t0 = time.perf_counter()
        low = text.lower()
        count = low.count(NEEDLE)
        dt = (time.perf_counter() - t0) * 1000.0
        assert count > 0
        best = min(best, dt)
    return best


def main() -> int:
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)

    out = {
        "host": platform.platform(),
        "arch": platform.machine(),
        "binary_bytes": BIN.stat().st_size,
        "dist_bytes": DIST.stat().st_size if DIST.exists() else 0,
        "wasm_bytes": WASM.stat().st_size if WASM.exists() else 0,
    }

    times = []
    checks = 0
    for _ in range(5):
        t0 = time.perf_counter()
        r = run([str(BIN), "--selftest"])
        times.append((time.perf_counter() - t0) * 1000.0)
        assert r.returncode == 0 and "SELFTEST PASS" in r.stdout, r.stdout + r.stderr
        checks = int([l for l in r.stdout.splitlines() if l.startswith("SELFTEST passed=")][0]
                     .split("passed=")[1].split()[0])
    out["selftest_ms_median"] = round(sorted(times)[len(times) // 2], 1)
    out["selftest_checks"] = checks

    small = bench_core(500)
    large = bench_core(5000)
    out["small"] = small
    out["large"] = large

    py_ms = python_scan_ms(make_doc(5000))
    out["python_count_5mb_ms"] = round(py_ms, 3)
    out["cplus_count_5mb_ms"] = round(large["count_ms"], 3)
    out["count_ratio"] = round(large["count_ms"] / py_ms, 2)

    OUT.write_text(json.dumps(out, indent=2) + "\n")

    print(f"selftest: {out['selftest_ms_median']} ms ({checks} checks)")
    print(f"binary: {out['binary_bytes']} bytes, dist: {out['dist_bytes']} bytes, "
          f"wasm: {out['wasm_bytes']} bytes")
    print()
    print("| Metric | 500 KB | 5 MB |")
    print("| --- | ---: | ---: |")
    rows = [
        ("Document size (bytes)", "bytes"),
        ("Lines", "lines"),
        ("Open (text load + line index) ms", "open_ms"),
        ("Insert per keystroke (us)", "insert_us"),
        ("Erase per keystroke (us)", "erase_us"),
        ("Literal find (us)", "find_us"),
        ("Count matches (ms)", "count_ms"),
        ("Replace all, 100 KB slice (ms)", "replace_all_ms"),
        ("Syntax highlight whole document (ms)", "highlight_ms"),
        ("Line/column lookup (us)", "goto_us"),
        ("Render frame, 40 rows (ms)", "render_frame_ms"),
    ]
    for label, key in rows:
        print(f"| {label} | {small[key]} | {large[key]} |")
    print()
    print(f"5 MB match count: Python {py_ms:.3f} ms vs C+ {large['count_ms']:.3f} ms "
          f"(C+ slower {out['count_ratio']}x)" if large["count_ms"] > py_ms
          else f"5 MB match count: Python {py_ms:.3f} ms vs C+ {large['count_ms']:.3f} ms "
               f"(C+ faster {py_ms / large['count_ms']:.2f}x)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
