#!/usr/bin/env python3
"""cbison benchmark: grammar -> LALR(1) tables generation and parser throughput.

Workloads
  A. Generation: a 124-rule grammar (chained expression levels plus statement
     rules) through cbison (`--check --stats`), compared with GNU bison 2.3
     generating a C parser from the same grammar.
  B. Throughput: the cbison + cflex JSON validator (examples/json.y +
     examples/json.l) parses a deterministic ~2 MB JSON document, compared
     with CPython's json.loads on the same bytes.

Run: python3 benchmarks/cbison/bench.py [--runs N] [--json PATH]
"""
import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CBISON = ROOT / "apps" / "cbison" / "bin" / "cbison"
CBISON_DIST = ROOT / "apps" / "cbison" / "dist" / "cbison-macos-arm64"
CFLEX = ROOT / "apps" / "cflex" / "bin" / "cflex"
CFLEX_DIST = ROOT / "apps" / "cflex" / "dist" / "cflex-macos-arm64"
EXAMPLES = ROOT / "apps" / "cbison" / "examples"


def find_cplus():
    env = os.environ.get("CPLUS")
    if env and os.path.isfile(env):
        return env
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+"
    if sdk.is_file():
        return str(sdk)
    return shutil.which("c+")


CPLUS = find_cplus()
BISON = shutil.which("bison")


def tool_bin(primary, dist, name):
    if primary.is_file():
        return str(primary)
    if dist.is_file():
        return str(dist)
    raise SystemExit("%s binary not found; run its build.sh first" % name)


def median_time(fn, runs):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        fn()
        times.append(time.perf_counter() - t0)
    return statistics.median(times), min(times)


def make_big_grammar():
    """A 60-level expression tower + statement rules (~124 rules)."""
    lines = ["%token NUM ID AND OR", ""]
    lines.append("%left '+' '-'")
    lines.append("%left '*' '/'")
    lines.append("%right UMINUS")
    lines.append("%start program")
    lines.append("%%")
    lines.append("program: stmts ;")
    lines.append("stmts: stmt | stmts stmt ;")
    lines.append("stmt: expr ';' | ID '=' expr ';' | '{' stmts '}' | ';' ;")
    lines.append("expr: e0 ;")
    levels = 60
    for i in range(levels):
        cur = "e%d" % i
        nxt = "e%d" % (i + 1)
        if i < levels - 1:
            if i % 3 == 0:
                lines.append("%s: %s | %s '+' %s | %s '-' %s ;" % (cur, nxt, cur, nxt, cur, nxt))
            elif i % 3 == 1:
                lines.append("%s: %s | %s '*' %s | %s '/' %s ;" % (cur, nxt, cur, nxt, cur, nxt))
            else:
                lines.append("%s: %s | %s AND %s | %s OR %s ;" % (cur, nxt, cur, nxt, cur, nxt))
        else:
            lines.append("%s: NUM | ID | '(' e0 ')' | '-' %s %%prec UMINUS ;" % (cur, cur))
    lines.append("%%")
    return "\n".join(lines) + "\n"


def make_json(path, target_bytes):
    import random
    rnd = random.Random(20261226)

    def value(depth):
        r = rnd.random()
        if depth <= 0 or r < 0.35:
            k = rnd.randrange(4)
            if k == 0:
                return str(rnd.randrange(-10000, 10000))
            if k == 1:
                return str(round(rnd.uniform(-100, 100), 3))
            if k == 2:
                return '"%s"' % ("".join(rnd.choice("abcdefghijklmnopqrstuvwxyz")
                                         for _ in range(rnd.randrange(3, 12))))
            return rnd.choice(["true", "false", "null"])
        if r < 0.68:
            return "[" + ",".join(value(depth - 1) for _ in range(rnd.randrange(1, 5))) + "]"
        keys = ["id", "name", "value", "items", "flag", "score", "tags", "meta"]
        out = []
        for _ in range(rnd.randrange(1, 5)):
            out.append('"%s":%s' % (rnd.choice(keys), value(depth - 1)))
        return "{" + ",".join(out) + "}"

    parts = ["["]
    size = 1
    first = True
    while size < target_bytes:
        item = value(3)
        if not first:
            parts.append(",")
            size += 1
        parts.append(item)
        size += len(item)
        first = False
    parts.append("]")
    path.write_text("".join(parts))


def build_json_checker(tmp):
    if CPLUS is None:
        return None
    cbison = tool_bin(CBISON, CBISON_DIST, "cbison")
    cflex = tool_bin(CFLEX, CFLEX_DIST, "cflex")
    subprocess.run([cbison, str(EXAMPLES / "json.y"), "-o", str(tmp / "json_parser.cp"),
                    "--header", str(tmp / "json_parser.hp"), "--quiet"], check=True,
                   capture_output=True)
    subprocess.run([cflex, str(EXAMPLES / "json.l"), "-o", str(tmp / "json_lexer.cp"),
                    "--header", str(tmp / "json_lexer.hp"), "--quiet"], check=True,
                   capture_output=True)
    (tmp / "json_check.cp").write_text('#include "json_parser.cp"\n#include "json_lexer.cp"\n')
    exe = tmp / "json_check"
    subprocess.run([CPLUS, "build", str(tmp / "json_check.cp"), "--release", "--default",
                    "--no-werror", "--sanitize=none", "-o", str(exe)], check=True,
                   capture_output=True, timeout=900)
    return exe


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=7)
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    results = {"tool": "cbison", "runs": args.runs}
    tmp = Path(tempfile.mkdtemp(prefix="cbison-bench-"))
    cbison = tool_bin(CBISON, CBISON_DIST, "cbison")
    try:
        big = tmp / "big.y"
        big.write_text(make_big_grammar())
        gen_t, gen_min = median_time(
            lambda: subprocess.run([cbison, "--check", "--stats", "--quiet", str(big)],
                                   capture_output=True, check=True), args.runs)
        stats = subprocess.run([cbison, "--check", "--stats", "--quiet", str(big)],
                               capture_output=True, text=True, check=True).stdout
        d = dict(line.split(": ", 1) for line in stats.splitlines()[1:] if ": " in line)
        results["generation_cbison_ms"] = round(gen_t * 1000, 2)
        results["generation_cbison_min_ms"] = round(gen_min * 1000, 2)
        results["big_grammar"] = {
            "rules": int(d["rules"]),
            "terminals": int(d["terminals"]),
            "nonterminals": int(d["nonterminals"]),
            "states": int(d["states"]),
            "shift_reduce_resolved": int(d["shift/reduce resolved"]),
            "shift_reduce_unresolved": int(d["shift/reduce unresolved"]),
            "reduce_reduce_unresolved": int(d["reduce/reduce unresolved"]),
        }
        print("Workload A: grammar -> LALR(1) tables (%d rules, %d nonterminals)" % (
            results["big_grammar"]["rules"], results["big_grammar"]["nonterminals"]))
        print("  cbison: %.2f ms median (%.2f ms min), %d states, %d resolved S/R, %d unresolved" % (
            results["generation_cbison_ms"], results["generation_cbison_min_ms"],
            results["big_grammar"]["states"],
            results["big_grammar"]["shift_reduce_resolved"],
            results["big_grammar"]["shift_reduce_unresolved"]))
        if BISON is not None:
            out_c = tmp / "bison_big.c"
            try:
                bt, bmin = median_time(
                    lambda: subprocess.run([BISON, "-o", str(out_c), str(big)],
                                           capture_output=True, check=True, timeout=120),
                    args.runs)
                ver = subprocess.run([BISON, "--version"], capture_output=True, text=True)
                results["generation_bison_ms"] = round(bt * 1000, 2)
                results["bison_version"] = ver.stdout.splitlines()[0].strip()
                print("  %s: %.2f ms median (%.2f ms min), generated C %d B" % (
                    results["bison_version"], bt * 1000, bmin * 1000, out_c.stat().st_size))
            except Exception as exc:
                results["generation_bison_ms"] = None
                print("  bison failed on the benchmark grammar:", exc)

        # ---- B. JSON parse throughput ----
        doc = tmp / "doc.json"
        make_json(doc, 2 * 1024 * 1024)
        size = doc.stat().st_size
        results["json_bytes"] = size
        print("\nWorkload B: validate %.2f MB of generated JSON" % (size / 1e6))
        exe = build_json_checker(tmp)
        if exe is None:
            raise SystemExit("C+ compiler not available; cannot build the JSON checker")
        t_cb_times = []
        out = None
        for _ in range(args.runs):
            t0 = time.perf_counter()
            with open(doc, "rb") as fh:
                p = subprocess.run([str(exe)], stdin=fh, capture_output=True)
            t_cb_times.append(time.perf_counter() - t0)
            if p.returncode != 0:
                raise SystemExit("JSON checker failed: %s" % p.stderr.decode()[-400:])
            out = p.stdout.decode().strip()
        t_cb = statistics.median(t_cb_times)
        results["json_cbison_ms"] = round(t_cb * 1000, 2)
        results["json_cbison_mbps"] = round(size / t_cb / 1e6, 1)
        results["json_cbison_result"] = out
        results["json_checker_binary_bytes"] = exe.stat().st_size
        print("  cbison+cflex checker: %.2f ms median -> %.1f MB/s, %s, %d B binary" % (
            t_cb * 1000, results["json_cbison_mbps"], out, exe.stat().st_size))

        py_times = []
        for _ in range(args.runs):
            t0 = time.perf_counter()
            p = subprocess.run([sys.executable, "-c",
                                "import json,sys; d=json.load(open(sys.argv[1])); print('ok')",
                                str(doc)], capture_output=True)
            py_times.append(time.perf_counter() - t0)
            if p.returncode != 0:
                raise SystemExit("python json failed")
        t_py = statistics.median(py_times)
        results["json_python_ms"] = round(t_py * 1000, 2)
        results["json_python_mbps"] = round(size / t_py / 1e6, 1)
        print("  CPython json.loads:   %.2f ms median -> %.1f MB/s" % (
            t_py * 1000, results["json_python_mbps"]))
        print("  ratio (cbison / CPython json.loads): %.2fx" % (t_cb / t_py))
        if args.json:
            Path(args.json).write_text(json.dumps(results, indent=2) + "\n")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
