#!/usr/bin/env python3
"""Benchmarks for Fleam IDE (Modern C+ port of anartz/Blood-Ide).

Measures the headless engine (same App the SDL3 window runs) and the window:
  * cold start of the CLI/headless binary and of the selftest
  * editing throughput (insert / delete / undo round trips through the protocol)
  * find and replace throughput on a 20k-line file
  * project index (completion readiness) on a 200-file project
  * compiler diagnostic latency (`c+ check` behind F7)
  * GUI idle RSS and binary size

Usage: python3 benchmarks/fleam-ide/bench.py [--runs N] [--json out.json]
"""
import argparse
import json
import os
import pathlib
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "fleam-ide" / "bin" / "fleam-ide"
DEMO = ROOT / "apps" / "fleam-ide" / "examples" / "fleam-demo"
SDK = pathlib.Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0"


def env():
    e = dict(os.environ)
    e["PATH"] = str(SDK / "bin") + ":" + e.get("PATH", "")
    return e


class Session:
    def __init__(self):
        self.p = subprocess.Popen([str(BIN), "--headless"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=env())

    def cmd(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return json.loads(self.p.stdout.readline())

    def close(self):
        try:
            self.p.stdin.write("quit\n")
            self.p.stdin.flush()
            self.p.wait(timeout=5)
        except Exception:
            self.p.kill()


def bench_start(runs):
    t = []
    for _ in range(runs):
        t0 = time.perf_counter()
        subprocess.run([str(BIN), "--exec", "commands"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env(), check=True)
        t.append(time.perf_counter() - t0)
    return {"cold_start_ms": statistics.median(t) * 1000, "runs": runs}


def bench_selftest(runs):
    t = []
    for _ in range(max(3, runs // 2)):
        t0 = time.perf_counter()
        subprocess.run([str(BIN), "--selftest"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env(), check=True)
        t.append(time.perf_counter() - t0)
    return {"selftest_ms": statistics.median(t) * 1000}


def bench_editing(n=2000):
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="fleam-bench-"))
    (tmp / "big.cp").write_text("int main(void) {\n}\n")
    s = Session()
    s.cmd("root " + str(tmp))
    s.cmd("open big.cp")
    s.cmd("goto 2:1")
    t0 = time.perf_counter()
    for i in range(n):
        s.cmd("type    int v%d = %d;" % (i, i))
        s.cmd("enter")
    ins = time.perf_counter() - t0
    t0 = time.perf_counter()
    for _ in range(n):
        s.cmd("key ctrl+z")
    und = time.perf_counter() - t0
    st = s.cmd("state")
    s.close()
    shutil.rmtree(tmp, ignore_errors=True)
    return {
        "insert_enter_ops": n,
        "insert_enter_us_per_op": ins / n * 1e6,
        "undo_ops": n,
        "undo_us_per_op": und / n * 1e6,
        "lines_after": st["lines"],
    }


def bench_find(n=200, lines=20000):
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="fleam-bench-"))
    body = "".join("int value_%d = %d; /* needle_%d */\n" % (i, i, i % 50) for i in range(lines))
    (tmp / "big.cp").write_text(body)
    s = Session()
    t0 = time.perf_counter()
    s.cmd("root " + str(tmp))
    idx_ms = (time.perf_counter() - t0) * 1000
    s.cmd("open big.cp")
    t0 = time.perf_counter()
    for _ in range(n):
        s.cmd("find needle_7")
        s.cmd("find_next")
    find_s = time.perf_counter() - t0
    t0 = time.perf_counter()
    r = s.cmd("find_replace needle_7 needle_X")
    rep_ms = (time.perf_counter() - t0) * 1000
    s.close()
    shutil.rmtree(tmp, ignore_errors=True)
    return {
        "file_lines": lines,
        "file_kb": len(body) // 1024,
        "index_ms": idx_ms,
        "find_pairs": n,
        "find_us_per_call": find_s / (2 * n) * 1e6,
        "replace_all_ms": rep_ms,
        "replaced": r.get("replaced", 0),
    }


def bench_project_index():
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="fleam-bench-"))
    for i in range(200):
        d = tmp / ("mod%02d" % (i // 20))
        d.mkdir(parents=True, exist_ok=True)
        (d / ("file%03d.hp" % i)).write_text(
            "/* helper %d */\nstatic int helper_%d(int a, int b) {\n    return a + b + %d;\n}\nstruct T%d { int x; int y; };\n" % (i, i, i, i)
        )
    s = Session()
    t0 = time.perf_counter()
    s.cmd("root " + str(tmp))
    root_ms = (time.perf_counter() - t0) * 1000
    s.cmd("open mod00/file000.hp")
    s.cmd("goto 3:15")
    t0 = time.perf_counter()
    for _ in range(50):
        s.cmd("complete")
    comp_ms = (time.perf_counter() - t0) / 50 * 1000
    syms = len(s.cmd("symbols")["syms"])
    s.close()
    shutil.rmtree(tmp, ignore_errors=True)
    return {"files": 200, "symbols": syms, "index_root_ms": root_ms, "completion_ms": comp_ms}


def bench_check():
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="fleam-bench-"))
    for f in DEMO.iterdir():
        if f.is_file() and f.suffix in (".cp", ".hp", ".json"):
            shutil.copy(f, tmp / f.name)
    (tmp / "bad.cp").write_text("int main(void) {\n    return missing_name;\n}\n")
    s = Session()
    s.cmd("root " + str(tmp))
    s.cmd("open bad.cp")
    t0 = time.perf_counter()
    s.cmd("action check")
    s.cmd("waitidle 20000")
    ms = (time.perf_counter() - t0) * 1000
    d = s.cmd("diags")["diags"]
    s.close()
    shutil.rmtree(tmp, ignore_errors=True)
    return {"check_ms": ms, "diagnostics": len(d)}


def bench_gui_rss():
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="fleam-bench-"))
    for f in DEMO.iterdir():
        if f.is_file() and f.suffix in (".cp", ".hp", ".json"):
            shutil.copy(f, tmp / f.name)
    if sys.platform != "darwin" and not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        shutil.rmtree(tmp, ignore_errors=True)
        return {"gui_rss_kb": None}
    p = subprocess.Popen([str(BIN), str(tmp)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env())
    time.sleep(2.5)
    rss = None
    try:
        out = subprocess.run(["ps", "-o", "rss=", "-p", str(p.pid)], capture_output=True, text=True).stdout.strip()
        rss = int(out) if out else None
    finally:
        p.terminate()
        try:
            p.wait(timeout=5)
        except Exception:
            p.kill()
        shutil.rmtree(tmp, ignore_errors=True)
    return {"gui_rss_kb": rss}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--json", default="")
    a = ap.parse_args()
    if not BIN.exists():
        print("build first: apps/fleam-ide/build.sh", file=sys.stderr)
        return 1
    res = {}
    res.update(bench_start(a.runs))
    res.update(bench_selftest(a.runs))
    res.update(bench_editing())
    res.update(bench_find())
    res.update(bench_project_index())
    res.update(bench_check())
    res.update(bench_gui_rss())
    dist = ROOT / "apps" / "fleam-ide" / "dist" / "fleam-ide-macos-arm64"
    res["binary_bytes"] = dist.stat().st_size if dist.exists() else BIN.stat().st_size
    print(json.dumps(res, indent=2))
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps(res, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
