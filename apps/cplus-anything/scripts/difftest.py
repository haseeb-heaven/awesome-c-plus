#!/usr/bin/env python3
"""Differential-test harness: original Python function vs C+ port.

Protocol between the harness and the C+ port:
  * one input case per stdin line
  * arguments inside a case are tab-separated
  * the port prints one result line per input line

The Python side calls the original function on the same cases and compares the
canonical forms of both results. Exits 0 only when every case matches.

    python3 scripts/difftest.py \
        --python examples/slugify/slugify.py --function slugify \
        --cplus-src examples/slugify/slugify.cp \
        --cases examples/slugify/cases.json

Exit codes: 0 all cases match · 1 mismatches · 2 usage / build / harness error.
"""
import argparse
import importlib.util
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
PROJECT = HERE.parent


def find_cplus():
    env = os.environ.get("CPLUS")
    if env:
        return env
    sdk = pathlib.Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+"
    if sdk.exists():
        return str(sdk)
    found = shutil.which("c+")
    if found:
        return found
    raise SystemExit("difftest: c+ compiler not found (set CPLUS=/path/to/c+)")


def load_function(py_file, func_name):
    spec = importlib.util.spec_from_file_location("difftest_target", py_file)
    if spec is None or spec.loader is None:
        raise SystemExit(f"difftest: cannot import {py_file}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    fn = getattr(mod, func_name, None)
    if fn is None or not callable(fn):
        raise SystemExit(f"difftest: {py_file} has no callable '{func_name}'")
    return fn


def canonical(value):
    if isinstance(value, str):
        return value
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, (int, float)):
        return repr(value)
    if isinstance(value, (list, tuple, dict)):
        return json.dumps(value, sort_keys=True, ensure_ascii=False)
    if value is None:
        return "null"
    return str(value)


def as_number(text):
    try:
        return float(text)
    except (TypeError, ValueError):
        return None


def values_match(a, b, tol):
    if a == b:
        return True
    na, nb = as_number(a), as_number(b)
    if na is not None and nb is not None:
        return abs(na - nb) <= tol
    return False


def build_cplus(src, out_bin, extra_flags):
    cmd = [find_cplus(), "build", str(src), "--release"] + extra_flags + ["-o", str(out_bin)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit(f"difftest: c+ build failed for {src}")
    return cmd


def main():
    ap = argparse.ArgumentParser(description="Differential-test a Python function against its C+ port.")
    ap.add_argument("--python", required=True, help="Python file defining the original function")
    ap.add_argument("--function", required=True, help="name of the Python function to port")
    ap.add_argument("--cplus-src", help="C+ source file (built with c+ for this run)")
    ap.add_argument("--cplus-bin", help="pre-built C+ port binary (skips the build)")
    ap.add_argument("--cases", help="JSON file: list of argument lists, or {'cases': [...]}")
    ap.add_argument("--tol", type=float, default=0.0, help="numeric tolerance for float comparison (default exact)")
    ap.add_argument("--json", action="store_true", help="emit a machine-readable JSON report")
    ap.add_argument("--quiet", action="store_true", help="only print the final summary line")
    ap.add_argument("--cplus-flags", nargs="*", default=[], help="extra flags passed to c+ build")
    args = ap.parse_args()

    if not args.cplus_src and not args.cplus_bin:
        ap.error("pass --cplus-src or --cplus-bin")
    if not args.cases:
        ap.error("--cases is required")

    with open(args.cases, "r", encoding="utf-8") as f:
        raw = json.load(f)
    cases = raw["cases"] if isinstance(raw, dict) else raw
    if not cases:
        ap.error("no cases in cases file")

    fn = load_function(args.python, args.function)

    tmp = tempfile.TemporaryDirectory()
    try:
        if args.cplus_bin:
            binary = pathlib.Path(args.cplus_bin)
            build_ms = 0.0
        else:
            binary = pathlib.Path(tmp.name) / "port"
            t0 = time.perf_counter()
            build_cplus(args.cplus_src, binary, args.cplus_flags)
            build_ms = (time.perf_counter() - t0) * 1000.0

        stdin_lines = []
        for case in cases:
            if not isinstance(case, list):
                case = [case]
            stdin_lines.append("\t".join(str(x) for x in case))
        t0 = time.perf_counter()
        proc = subprocess.run([str(binary)], input="\n".join(stdin_lines) + "\n",
                              capture_output=True, text=True, timeout=60)
        run_ms = (time.perf_counter() - t0) * 1000.0
        if proc.returncode != 0:
            sys.stderr.write(proc.stderr)
            print(json.dumps({"ok": False, "error": f"port exited {proc.returncode}"}) if args.json else
                  f"difftest: port exited with code {proc.returncode}\n{proc.stderr}")
            return 2
        got_lines = proc.stdout.splitlines()
        if len(got_lines) != len(cases):
            print(f"difftest: line count mismatch: {len(cases)} cases, port printed {len(got_lines)} lines")
            return 2

        rows = []
        passed = 0
        for idx, case in enumerate(cases):
            call_args = case if isinstance(case, list) else [case]
            expected = canonical(fn(*call_args))
            got = got_lines[idx]
            ok = values_match(expected, got, args.tol)
            if ok:
                passed += 1
            rows.append({
                "index": idx + 1,
                "input": stdin_lines[idx],
                "args": call_args,
                "python": expected,
                "cplus": got,
                "pass": ok,
            })
    finally:
        tmp.cleanup()

    failed = len(rows) - passed
    summary = {
        "function": args.function,
        "python": args.python,
        "cplus": args.cplus_src or args.cplus_bin,
        "cases": len(rows),
        "passed": passed,
        "failed": failed,
        "ok": failed == 0,
        "build_ms": round(build_ms, 1),
        "run_ms": round(run_ms, 1),
    }
    if args.json:
        print(json.dumps({"summary": summary, "results": rows}, ensure_ascii=False))
    else:
        if not args.quiet:
            print(f"differential test: {args.function} (Python) vs {pathlib.Path(args.cplus_src or args.cplus_bin).name} (C+)")
            print(f"  {'#':>3}  {'input':<34} {'python':<22} {'c+':<22} result")
            print(f"  {'-' * 3}  {'-' * 34} {'-' * 22} {'-' * 22} ------")
            for r in rows:
                inp = r["input"].replace("\t", "\\t")
                if len(inp) > 32:
                    inp = inp[:31] + "…"
                exp = r["python"].replace("\n", "\\n")
                got = r["cplus"].replace("\n", "\\n")
                print(f"  {r['index']:>3}  {inp:<34} {exp[:20]:<22} {got[:20]:<22} {'PASS' if r['pass'] else 'FAIL'}")
                if not r["pass"]:
                    print(f"       expected {r['python']!r} but port produced {r['cplus']!r}")
        print(f"{summary['cases']} cases · {summary['passed']} passed · {summary['failed']} failed"
              f" · build {summary['build_ms']:.0f} ms · run {summary['run_ms']:.1f} ms · {'OK' if summary['ok'] else 'MISMATCH'}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
