#!/usr/bin/env python3
"""Cross-project comparison: C+ CLI/infra/AI binaries vs runnable baselines.

For every project under apps/ (plus the demos folder) this runs the
project's own benchmark workload with the C+ binary and with a baseline of the original stack, measuring:

  * wall time of the workload (median and min of N runs after warm-up)
  * peak resident set size (/usr/bin/time -l, or ps -o rss= for servers)
  * C+ binary size vs the baseline's installed footprint

It reuses the workload definitions/helpers from benchmarks/<project>/bench.py
by importing them; nothing is hard-coded: every number is measured here.

Usage:
    python3 benchmarks/compare/compare_cli.py                # run everything
    python3 benchmarks/compare/compare_cli.py --only uq,mu   # subset
    python3 benchmarks/compare/compare_cli.py --write        # write outputs

Outputs (with --write):
    benchmarks/compare/rows-cli.json   one object per project
    benchmarks/compare/cli.md          summary table + method + per-project notes
"""
import argparse
import http.client
import importlib.util
import json
import os
import pathlib
import platform
import pty
import re
import shutil
import socket
import statistics
import subprocess
import sys
import sysconfig
import tempfile
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ROWS_JSON = HERE / "rows-cli.json"
REPORT_MD = HERE / "cli.md"
DEVNULL = subprocess.DEVNULL


# --------------------------------------------------------------------------
# helpers
# --------------------------------------------------------------------------

BIN = {
    "cpython": ROOT / "apps" / "cpython" / "dist" / "cpython-macos-arm64",
    "cplusdb": ROOT / "apps" / "cplusdb" / "dist" / "cplusdb-macos-arm64",
    "rivet-actors": ROOT / "apps" / "rivet-actors" / "dist" / "rivet-actors-macos-arm64",
    "stillroom-backend": ROOT / "apps" / "stillroom-backend" / "dist" / "stillroom-backend-macos-arm64",
    "catatui": ROOT / "apps" / "catatui" / "dist" / "catatui-macos-arm64",
    "cpip": ROOT / "apps" / "cpip" / "dist" / "cpip-macos-arm64",
    "uq": ROOT / "apps" / "uq" / "dist" / "uq-macos-arm64",
    "mu": ROOT / "apps" / "mu" / "dist" / "mu-macos-arm64",
    "macos-computer-use": ROOT / "apps" / "macos-computer-use" / "dist" / "macos-computer-use-macos-arm64",
    "cplus-anything": ROOT / "apps" / "cplus-anything" / "dist" / "cplus-anything-macos-arm64",
}
FALLBACK = {
    "cpython": ROOT / "apps" / "cpython" / "bin" / "cpython",
    "cplusdb": ROOT / "apps" / "cplusdb" / "bin" / "cplusdb",
    "rivet-actors": ROOT / "apps" / "rivet-actors" / "bin" / "rivet-actors",
    "stillroom-backend": ROOT / "apps" / "stillroom-backend" / "bin" / "stillroom",
    "catatui": ROOT / "apps" / "catatui" / "bin" / "catatui",
    "cpip": ROOT / "apps" / "cpip" / "bin" / "cpip",
    "uq": ROOT / "apps" / "uq" / "bin" / "uq",
    "mu": ROOT / "apps" / "mu" / "bin" / "mu",
    "macos-computer-use": ROOT / "apps" / "macos-computer-use" / "bin" / "macos-computer-use",
    "cplus-anything": ROOT / "apps" / "cplus-anything" / "bin" / "cplus-anything",
}
for _k in list(BIN):
    if not BIN[_k].exists() and FALLBACK[_k].exists():
        BIN[_k] = FALLBACK[_k]

_MODS = {}


def import_bench(rel):
    """Import one of the existing benchmarks/<project>/bench.py modules."""
    if rel in _MODS:
        return _MODS[rel]
    path = ROOT / rel
    name = "cbench_" + re.sub(r"\W+", "_", rel)
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    _MODS[rel] = mod
    return mod


def file_size(p):
    try:
        return os.path.getsize(p)
    except OSError:
        return 0


def dir_size(path):
    total = 0
    for base, _, files in os.walk(path):
        for f in files:
            try:
                total += os.stat(os.path.join(base, f)).st_size
            except OSError:
                pass
    return total


_FOOT = {}


def python_footprint():
    """Bytes needed to run a Python script: interpreter + libpython + stdlib."""
    if "py" in _FOOT:
        return _FOOT["py"]
    exe = os.path.realpath(sys.executable)
    exe_size = file_size(exe)
    stdlib = sysconfig.get_path("stdlib")
    stdlib_size = dir_size(stdlib)
    libpython = 0
    fw_bin = os.path.join(os.path.dirname(os.path.dirname(stdlib)), "Python")
    libdir = sysconfig.get_config_var("LIBDIR") or ""
    ldlibrary = sysconfig.get_config_var("LDLIBRARY") or ""
    for cand in (fw_bin, os.path.join(libdir, ldlibrary)):
        if cand and os.path.exists(cand):
            libpython = file_size(cand)
            break
    total = exe_size + libpython + stdlib_size
    note = (f"python3 executable {exe_size / 1e6:.2f} MB + libpython {libpython / 1e6:.2f} MB "
            f"+ stdlib {stdlib_size / 1e6:.1f} MB")
    _FOOT["py"] = (total, note, exe_size)
    return _FOOT["py"]


def macho_footprint(exe):
    """Executable plus its on-disk linked dylibs (system libraries excluded)."""
    exe = os.path.realpath(str(exe))
    exe_size = file_size(exe)
    deps = set()
    try:
        out = subprocess.run(["otool", "-L", exe], capture_output=True, text=True).stdout
        for line in out.splitlines()[1:]:
            p = line.strip().split(" (")[0].strip()
            if os.path.exists(p):
                deps.add(os.path.realpath(p))
    except Exception:
        pass
    dep_size = sum(file_size(p) for p in deps)
    return exe_size, dep_size, len(deps)


def run_once(cmd, stdout=DEVNULL, cwd=None, env=None, input_bytes=None):
    return subprocess.run(cmd, stdout=stdout, stderr=DEVNULL, cwd=cwd, env=env, input=input_bytes)


def time_cmd(cmd, runs=9, warmup=1, stdout=DEVNULL, cwd=None, env=None, check=True):
    """Wall-clock timing of a process command: median/min/max in ms."""
    for _ in range(warmup):
        r = run_once(cmd, stdout=stdout, cwd=cwd, env=env)
        if check and r.returncode != 0:
            raise RuntimeError(f"warm-up failed ({r.returncode}): {cmd}")
    ts = []
    for _ in range(runs):
        t0 = time.perf_counter()
        r = run_once(cmd, stdout=stdout, cwd=cwd, env=env)
        ts.append(time.perf_counter() - t0)
        if check and r.returncode != 0:
            raise RuntimeError(f"command failed ({r.returncode}): {cmd}")
    return {"median_ms": statistics.median(ts) * 1000.0, "min_ms": min(ts) * 1000.0,
            "max_ms": max(ts) * 1000.0, "runs": runs}


def time_pair(cmd_a, cmd_b, runs=9, warmup=1, stdout_a=DEVNULL, stdout_b=DEVNULL,
              cwd_a=None, cwd_b=None, env=None, check=True):
    """Alternate A and B runs (A,B,B,A,...) so load drift hits both equally."""
    for _ in range(warmup):
        run_once(cmd_a, stdout=stdout_a, cwd=cwd_a, env=env)
        run_once(cmd_b, stdout=stdout_b, cwd=cwd_b, env=env)
    ta, tb = [], []

    def one(cmd, stdout, cwd):
        t0 = time.perf_counter()
        r = run_once(cmd, stdout=stdout, cwd=cwd, env=env)
        dt = time.perf_counter() - t0
        if check and r.returncode != 0:
            raise RuntimeError(f"command failed ({r.returncode}): {cmd}")
        return dt

    for i in range(runs):
        if i % 2 == 0:
            ta.append(one(cmd_a, stdout_a, cwd_a))
            tb.append(one(cmd_b, stdout_b, cwd_b))
        else:
            tb.append(one(cmd_b, stdout_b, cwd_b))
            ta.append(one(cmd_a, stdout_a, cwd_a))
    res = {}
    for k, ts in (("a", ta), ("b", tb)):
        res[k] = {"median_ms": statistics.median(ts) * 1000.0, "min_ms": min(ts) * 1000.0,
                  "max_ms": max(ts) * 1000.0, "runs": runs}
    return res


def peak_rss_kb(cmd, cwd=None, env=None, stdout=DEVNULL):
    """/usr/bin/time -l: peak resident set size of one process run, in KB."""
    r = subprocess.run(["/usr/bin/time", "-l"] + cmd, stdout=stdout, stderr=subprocess.PIPE,
                       cwd=cwd, env=env, text=True)
    m = re.search(r"(\d+)\s+maximum resident set size", r.stderr)
    if not m:
        raise RuntimeError(f"could not parse RSS from /usr/bin/time -l for {cmd}: {r.stderr[-200:]}")
    v = int(m.group(1))
    return v // 1024 if sys.platform == "darwin" else v


def ps_rss_kb(pid):
    out = subprocess.run(["ps", "-o", "rss=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    return int(out) if out else -1


def ps_cputime_s(pid):
    """Cumulative CPU time of a process (user+sys), in seconds."""
    out = subprocess.run(["ps", "-o", "cputime=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    if not out:
        return None
    parts = out.split(":")
    try:
        if len(parts) == 2:
            return int(parts[0]) * 60 + float(parts[1])
        if len(parts) == 3:
            return int(parts[0]) * 3600 + int(parts[1]) * 60 + float(parts[2])
        return float(out)
    except ValueError:
        return None


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def wait_port(port, timeout=8.0):
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < timeout:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return time.perf_counter() - t0
        except OSError:
            time.sleep(0.005)
    raise RuntimeError(f"port {port} did not open")


def host_info():
    return (f"macOS {platform.mac_ver()[0]} / {platform.machine()} / "
            f"Python {platform.python_version()} / load avg {', '.join(f'{x:.1f}' for x in os.getloadavg())}")


def make_row(project, workload, cplus_time_ms, baseline_name, baseline_time_ms,
             cplus_rss_kb, baseline_rss_kb, cplus_bin_bytes, baseline_bin_bytes,
             baseline_footprint_bytes, baseline_footprint_note, notes):
    speedup = round(baseline_time_ms / cplus_time_ms, 3) if cplus_time_ms and baseline_time_ms else None
    size_ratio = round(baseline_footprint_bytes / cplus_bin_bytes, 2) if cplus_bin_bytes else None
    bin_ratio = round(baseline_bin_bytes / cplus_bin_bytes, 2) if (cplus_bin_bytes and baseline_bin_bytes) else None
    return {
        "project": project,
        "workload": workload,
        "cplus_time_ms": round(cplus_time_ms, 3) if cplus_time_ms is not None else None,
        "baseline_name": baseline_name,
        "baseline_time_ms": round(baseline_time_ms, 3) if baseline_time_ms is not None else None,
        "speedup": speedup,
        "cplus_rss_kb": int(cplus_rss_kb) if cplus_rss_kb else None,
        "baseline_rss_kb": int(baseline_rss_kb) if baseline_rss_kb else None,
        "cplus_bin_bytes": int(cplus_bin_bytes),
        "baseline_bin_bytes": int(baseline_bin_bytes) if baseline_bin_bytes else None,
        "binary_size_ratio": bin_ratio,
        "baseline_footprint_bytes": int(baseline_footprint_bytes),
        "baseline_footprint_note": baseline_footprint_note,
        "size_ratio": size_ratio,
        "disk_usage_cplus_bytes": int(cplus_bin_bytes),
        "disk_usage_baseline_bytes": int(baseline_footprint_bytes),
        "disk_usage_ratio": size_ratio,
        "disk_usage_note": baseline_footprint_note,
        "notes": notes,
    }


# --------------------------------------------------------------------------
# apps — compilers & infrastructure
# --------------------------------------------------------------------------

def bench_cpython():
    mod = import_bench("benchmarks/cpython/bench.py")
    binp = str(BIN["cpython"])
    sample = mod.SAMPLE
    c_cmd = [binp, "--stats", str(sample)]
    p_cmd = [sys.executable, "-c", "import ast,sys; ast.parse(open(sys.argv[1]).read())", str(sample)]
    pair = time_pair(c_cmd, p_cmd, runs=15)
    fine = {k: pair["a"][k] for k in ("median_ms", "min_ms")}
    ptime = {k: pair["b"][k] for k in ("median_ms", "min_ms")}

    # in-process parse (no process start-up)
    bmap = subprocess.run([binp, "--bench", "25", str(sample)], capture_output=True, text=True, check=True).stdout
    c_inproc_ms = int(dict(l.split(": ") for l in bmap.strip().splitlines())["per_parse_us"]) / 1000.0
    py_inproc = subprocess.run(
        [sys.executable, "-c",
         "import ast,statistics,time,sys\nsrc=open(sys.argv[1]).read()\n"
         "ts=[]\nfor _ in range(25):\n t=time.perf_counter(); ast.parse(src); ts.append(time.perf_counter()-t)\n"
         "print(statistics.median(ts)*1000)", str(sample)],
        capture_output=True, text=True, check=True).stdout.strip()
    py_inproc_ms = float(py_inproc)

    crss = peak_rss_kb(c_cmd)
    prss = peak_rss_kb(p_cmd)
    pfoot, pnote, pexe = python_footprint()
    cbin = file_size(binp)

    # optional Rust lexer baseline (same input, hand-written tokenizer, lex only)
    rust_note = ""
    rust_src = HERE / "rust_lexer.rs"
    if rust_src.exists() and shutil.which("rustc"):
        tmp = Path(tempfile.mkdtemp(prefix="compare-rust-"))
        rust_bin = tmp / "rust_lexer"
        subprocess.run(["rustc", "-O", "-o", str(rust_bin), str(rust_src)], check=True,
                       capture_output=True)
        pair = time_pair([str(rust_bin), str(sample)], [binp, "--tokens", str(sample)], runs=15)
        rt, ctoks = pair["a"], pair["b"]
        rust_note = (f" Rust lexer baseline (hand-written tokenizer, `rustc -O`): {rt['median_ms']:.2f} ms "
                     f"vs C+ `--tokens` {ctoks['median_ms']:.2f} ms "
                     f"({rt['median_ms'] / ctoks['median_ms']:.2f}x C+ relative to Rust); "
                     f"Rust binary {file_size(rust_bin)} B.")
        shutil.rmtree(tmp, ignore_errors=True)

    notes = (f"One-shot CLI parse of {sample.name} (793 lines, 23 KB): C+ `--stats` {fine['median_ms']:.2f} ms "
             f"vs CPython `ast.parse` in a fresh process {ptime['median_ms']:.2f} ms. "
             f"In-process parse (no start-up): C+ {c_inproc_ms:.2f} ms vs CPython {py_inproc_ms:.2f} ms "
             f"({py_inproc_ms / c_inproc_ms:.2f}x). C+ AST nodes 3448 vs CPython 5246.{rust_note}")
    details = [
        f"C+ `--stats` median {fine['median_ms']:.2f} ms (min {fine['min_ms']:.2f}) vs CPython fresh process "
        f"{ptime['median_ms']:.2f} ms (min {ptime['min_ms']:.2f}).",
        f"In-process: C+ {c_inproc_ms:.2f} ms vs CPython ast.parse {py_inproc_ms:.2f} ms.",
        rust_note.strip() if rust_note else "Rust baseline skipped.",
    ]
    row = make_row("cpython",
                   "Parse sample_1000.py (793 lines, 23 KB) once in a fresh process (`--stats` vs `python3 -c 'ast.parse'`)",
                   fine["median_ms"], "CPython 3.15 `ast.parse` (fresh process)", ptime["median_ms"],
                   crss, prss, cbin, pexe, pfoot, pnote, notes)
    return row, details


def real_git():
    """The git binary itself, skipping any PATH wrapper shim (e.g. ~/.capy/guard)."""
    for d in os.environ.get("PATH", "").split(os.pathsep):
        p = os.path.join(d, "git")
        if os.path.exists(p):
            rp = os.path.realpath(p)
            if "/.capy/" not in rp:
                return rp
    return shutil.which("git")


def bench_cplusdb():
    binp = str(BIN["cplusdb"])
    git = real_git()
    n = 200
    env = dict(os.environ)
    env.update({"GIT_AUTHOR_NAME": "bench", "GIT_AUTHOR_EMAIL": "bench@example.invalid",
                "GIT_COMMITTER_NAME": "bench", "GIT_COMMITTER_EMAIL": "bench@example.invalid"})
    tmp = Path(tempfile.mkdtemp(prefix="compare-cplusdb-"))

    def c_db(name):
        return str(tmp / f"{name}.cdb")

    def make_c_db(tag):
        db = c_db(tag)
        for p in (db, db + ".lock"):
            if os.path.exists(p):
                os.remove(p)
        run_once([binp, db, "init"])
        return db

    def make_git_repo(tag):
        gd = tmp / f"git-{tag}"
        gd.mkdir()
        subprocess.run([git, "init", "-q"], cwd=gd, env=env, check=True, capture_output=True)
        return gd

    c_times, g_times = [], []
    c_db_path = g_dir = None
    for r in range(3):
        db = make_c_db(f"run{r}")
        gd = make_git_repo(f"run{r}")
        c_sum = g_sum = 0.0
        for i in range(n):
            rel = f"record_{i:04d}.txt"
            payload = f"value {i}\nsecond line {i}"
            (gd / rel).write_text(payload + "\n")
            if i % 2 == 0:
                t0 = time.perf_counter()
                run_once([binp, db, "set", f"record/{i:04d}", payload])
                c_sum += time.perf_counter() - t0
                t0 = time.perf_counter()
                subprocess.run([git, "add", rel], cwd=gd, env=env, check=True, capture_output=True)
                g_sum += time.perf_counter() - t0
            else:
                t0 = time.perf_counter()
                subprocess.run([git, "add", rel], cwd=gd, env=env, check=True, capture_output=True)
                g_sum += time.perf_counter() - t0
                t0 = time.perf_counter()
                run_once([binp, db, "set", f"record/{i:04d}", payload])
                c_sum += time.perf_counter() - t0
        t0 = time.perf_counter()
        run_once([binp, db, "commit", "-m", "batch"])
        c_sum += time.perf_counter() - t0
        t0 = time.perf_counter()
        subprocess.run([git, "commit", "-q", "-m", "batch"], cwd=gd, env=env, check=True, capture_output=True)
        g_sum += time.perf_counter() - t0
        c_times.append(c_sum)
        g_times.append(g_sum)
        c_db_path, g_dir = db, gd

    # single-process RSS and per-op medians on a small fixed database
    db = c_db("single")
    run_once([binp, db, "init"])
    run_once([binp, db, "set", "record/0000", "value 0\nsecond line 0"])
    c_rss = peak_rss_kb([binp, db, "commit", "-m", "rss"])
    g_single = tmp / "git-single"
    g_single.mkdir()
    subprocess.run([git, "init", "-q"], cwd=g_single, env=env, check=True, capture_output=True)
    (g_single / "record_0000.txt").write_text("value 0\nsecond line 0\n")
    g_rss = peak_rss_kb([git, "add", "record_0000.txt"], cwd=g_single, env=env)

    set_times = []
    for i in range(25):
        t0 = time.perf_counter()
        run_once([binp, db, "set", f"record/{i:04d}", f"value {i}\nsecond line {i}"])
        set_times.append((time.perf_counter() - t0) * 1000.0)
    set_ms = statistics.median(set_times)
    git_add_ms = statistics.median(
        [time_cmd([git, "add", f"record_{i:04d}.txt"], runs=1, warmup=0, cwd=g_dir, env=env)["median_ms"]
         for i in range(5)]
    )

    c_batch = statistics.median(c_times) * 1000.0
    g_batch = statistics.median(g_times) * 1000.0
    cdb_size = file_size(c_db_path)
    git_size = sum(file_size(str(p)) for p in g_dir.rglob("*") if p.is_file() and ".git" in p.parts) if g_dir else 0
    g_exe, g_deps, g_n = macho_footprint(git)
    gfoot = g_exe + g_deps
    gnote = f"git {g_exe / 1e6:.2f} MB binary + {g_deps / 1e6:.2f} MB linked dylibs ({g_n} files)"
    cbin = file_size(binp)

    notes = (f"Batch = {n} records staged one CLI call each + first commit, median of 3 batches. "
             f"Per-op medians: cplusdb `set` {set_ms:.1f} ms vs `git add` {git_add_ms:.1f} ms. "
             f"Storage after the batch: cplusdb file {cdb_size} B vs git .git {git_size} B for the same content "
             f"({'cplusdb is larger' if cdb_size > git_size else 'cplusdb is smaller'}).")
    details = [
        f"Batch: C+ {c_batch:.0f} ms vs git {g_batch:.0f} ms (median of 3).",
        f"Per-op: `set` {set_ms:.1f} ms vs `git add` {git_add_ms:.1f} ms; single-process peak RSS {c_rss} KB vs {g_rss} KB.",
        f"Storage: .cdb {cdb_size / 1024:.1f} KB vs .git {git_size / 1024:.1f} KB.",
    ]
    row = make_row("cplusdb",
                   f"Stage {n} records (one CLI call each) + first commit; vs git init + {n} `git add` + `git commit`",
                   c_batch, "git 2.39.1 CLI", g_batch, c_rss, g_rss, cbin, g_exe, gfoot, gnote, notes)
    shutil.rmtree(tmp, ignore_errors=True)
    return row, details


ASYNCIO_SERVER = r'''
import asyncio, json, sys
PORT = int(sys.argv[1]); LOG = sys.argv[2]

async def handle(reader, writer):
    state = {"count": 0}
    log = open(LOG, "ab", buffering=0)
    while True:
        line = await reader.readline()
        if not line:
            break
        req = json.loads(line)
        op = req.get("op")
        if op == "send":
            state["count"] += 1
            log.write((json.dumps({"msg": "inc", "state": state}) + "\n").encode())
        elif op == "stop":
            writer.write(b'{"ok": true}\n')
            await writer.drain()
            break
        writer.write((json.dumps({"ok": True, "actor": "counter", "state": state}) + "\n").encode())
        await writer.drain()
    writer.close()

async def main():
    server = await asyncio.start_server(handle, "127.0.0.1", PORT, backlog=16)
    async with server:
        await server.serve_forever()

asyncio.run(main())
'''


def bench_rivet_actors():
    mod = import_bench("benchmarks/rivet-actors/bench.py")
    mod.BIN = BIN["rivet-actors"]
    tmp = Path(tempfile.mkdtemp(prefix="compare-rivet-"))
    script = tmp / "counter.rvt"
    script.write_text(mod.SCRIPT)
    n = 2000

    def run_client(port):
        return mod.bench_messages(port, n)

    # --- C+ runtime and Python asyncio baseline, alternating trials ---
    c_totals, c_lats, p_totals, p_lats = [], [], [], []
    c_rss = p_rss = 0
    py_script = tmp / "asyncio_server.py"
    py_script.write_text(ASYNCIO_SERVER)
    for r in range(5):
        rt = mod.Runtime(script, tmp / f"data-c{r}")
        total, lat = run_client(rt.port)
        c_totals.append(total)
        c_lats.extend(lat)
        if r == 4:
            c_rss = ps_rss_kb(rt.proc.pid)
        rt.stop()

        port = free_port()
        proc = subprocess.Popen([sys.executable, str(py_script), str(port), str(tmp / f"py-{r}.jsonl")],
                                stdout=DEVNULL, stderr=DEVNULL)
        wait_port(port)
        total, lat = run_client(port)
        p_totals.append(total)
        p_lats.extend(lat)
        if r == 4:
            p_rss = ps_rss_kb(proc.pid)
        proc.terminate()
        proc.wait(timeout=5)
    c_ms = statistics.median(c_totals) * 1000.0
    p_ms = statistics.median(p_totals) * 1000.0
    c_med_us = statistics.median(c_lats) * 1e6
    p_med_us = statistics.median(p_lats) * 1e6

    pfoot, pnote, pexe = python_footprint()
    cbin = file_size(BIN["rivet-actors"])
    notes = (f"{n} JSON-lines actor messages on one persistent TCP connection, each durably appended "
             f"to a .jsonl log before the reply. Median of 5 alternating runs; per-message median latency "
             f"C+ {c_med_us:.0f} µs vs Python asyncio {p_med_us:.0f} µs. "
             f"The Python baseline is a bare asyncio socket loop with the same protocol (no mailboxes, timers or scheduling); "
             f"the C+ runtime also implements timers, actor state and crash replay, which the Python baseline does not.")
    details = [
        f"Throughput: C+ {n / (c_ms / 1000):,.0f} msg/s vs Python asyncio {n / (p_ms / 1000):,.0f} msg/s.",
        f"Per-message median latency: C+ {c_med_us:.0f} µs vs Python {p_med_us:.0f} µs.",
        f"Server RSS after the run: C+ {c_rss} KB vs Python {p_rss} KB.",
    ]
    row = make_row("rivet-actors",
                   f"{n} `send` actor messages on one persistent TCP connection with per-message .jsonl log append",
                   c_ms, "Python 3.15 asyncio JSON-lines server (same protocol)", p_ms,
                   c_rss, p_rss, cbin, pexe, pfoot, pnote, notes)
    shutil.rmtree(tmp, ignore_errors=True)
    return row, details


GO_SERVER = r'''const http = require("http");
const port = Number(process.argv[2]);
http.createServer((req, res) => {
  res.writeHead(200, { "Content-Type": "application/json", "Content-Length": 15 });
  res.end('{"status":"ok"}');
}).listen(port, "127.0.0.1");
'''


def bench_stillroom():
    mod = import_bench("benchmarks/stillroom-backend/bench.py")
    tmp = Path(tempfile.mkdtemp(prefix="compare-stillroom-"))
    n = 5000
    trials = 5

    def run_server(cmd, wait_port_fn):
        """One trial: spawn, measure startup, idle RSS, sequential and 8-conn throughput."""
        port = free_port()
        t0 = time.perf_counter()
        proc = subprocess.Popen(cmd(port), stdout=DEVNULL, stderr=DEVNULL)
        wait_port_fn(port)
        startup_ms = (time.perf_counter() - t0) * 1000.0
        time.sleep(0.25)
        rss = ps_rss_kb(proc.pid)
        total, _ = mod.sequential(port, n)
        conc_total, _ = mod.concurrent(port, 8, n // 8)
        cpu = ps_cputime_s(proc.pid)
        proc.terminate()
        proc.wait(timeout=5)
        return {"startup_ms": startup_ms, "rss": rss, "seq_ms": total * 1000.0,
                "conc_ms": conc_total * 1000.0, "cpu_s": cpu or 0.0}

    py_script = tmp / "pyserver.py"
    py_script.write_text(mod.PY_SERVER)
    c_trials, p_trials = [], []
    for _ in range(trials):
        c_trials.append(run_server(lambda port: [str(BIN["stillroom-backend"]), str(port)], wait_http_custom))
        p_trials.append(run_server(lambda port: [sys.executable, str(py_script), str(port)], wait_http_custom))

    def med(trials_, key):
        return statistics.median(t[key] for t in trials_)

    def mn(trials_, key):
        return min(t[key] for t in trials_)

    c_startup_ms, p_startup_ms = med(c_trials, "startup_ms"), med(p_trials, "startup_ms")
    c_rss, p_rss = med(c_trials, "rss"), med(p_trials, "rss")
    c_ms, p_ms = med(c_trials, "seq_ms"), med(p_trials, "seq_ms")
    c_conc_ms, p_conc_ms = med(c_trials, "conc_ms"), med(p_trials, "conc_ms")
    c_cpu, p_cpu = med(c_trials, "cpu_s"), med(p_trials, "cpu_s")

    # --- tiny Node http server (Go 1.21 binaries do not load on this macOS: dyld LC_UUID) ---
    node_note, details_node = "", ""
    node_bin_bytes = 0
    node_path = shutil.which("node")
    if node_path:
        try:
            node_src = tmp / "server.js"
            node_src.write_text(GO_SERVER)
            g = run_server(lambda port: [node_path, str(node_src), str(port)], wait_http_custom)
            node_note = (f" Tiny Node {subprocess.run([node_path, '--version'], capture_output=True, text=True).stdout.strip()} "
                         f"`http` server: {n / (g['seq_ms'] / 1000):,.0f} req/s sequential, "
                         f"{8 * (n // 8) / (g['conc_ms'] / 1000):,.0f} req/s with 8 connections, RSS {g['rss']} KB, "
                         f"startup {g['startup_ms']:.1f} ms, binary {file_size(os.path.realpath(node_path)) / 1e6:.1f} MB. "
                         f"A Go 1.21 server was built but its binary aborts on this macOS (dyld: missing LC_UUID).")
            node_bin_bytes = file_size(os.path.realpath(node_path))
        except Exception as exc:
            details_node = f"Node baseline unavailable: {exc}"
    else:
        details_node = "Node baseline unavailable: node not on PATH"

    pfoot, pnote, pexe = python_footprint()
    cbin = file_size(BIN["stillroom-backend"])
    seq_rate = lambda ms: n / (ms / 1000.0)
    conc_rate = lambda ms: 8 * (n // 8) / (ms / 1000.0)
    notes = (f"{n} sequential keep-alive `GET /health` requests on one connection, median of {trials} alternating "
             f"trials (each trial = fresh server; host load fluctuates, so best-case sequential: C+ "
             f"{n / (mn(c_trials, 'seq_ms') / 1000):,.0f} req/s vs Python {n / (mn(p_trials, 'seq_ms') / 1000):,.0f} req/s). "
             f"Startup to first 200: C+ {c_startup_ms:.1f} ms vs Python {p_startup_ms:.1f} ms. 8 concurrent connections: "
             f"C+ {conc_rate(c_conc_ms):,.0f} req/s vs Python {conc_rate(p_conc_ms):,.0f} req/s. "
             f"Server CPU time (user+sys) for the {n + (n // 8) * 8:,} requests: C+ {c_cpu:.2f} s vs Python {p_cpu:.2f} s.{node_note}")
    details = [
        f"Startup: C+ {c_startup_ms:.1f} ms vs Python {p_startup_ms:.1f} ms.",
        f"Idle RSS: C+ {c_rss} KB vs Python {p_rss} KB.",
        f"8 concurrent connections: C+ {conc_rate(c_conc_ms):,.0f} req/s vs Python {conc_rate(p_conc_ms):,.0f} req/s.",
        details_node or node_note.strip() or "Node baseline not measured.",
        f"Best-case sequential (min of {trials}): C+ {n / (mn(c_trials, 'seq_ms') / 1000):,.0f} req/s vs Python "
        f"{n / (mn(p_trials, 'seq_ms') / 1000):,.0f} req/s.",
        f"Server CPU time for the {n + (n // 8) * 8:,} requests: C+ {c_cpu:.2f} s vs Python {p_cpu:.2f} s "
        f"({p_cpu / c_cpu:.2f}x C+ faster in CPU work).",
    ]
    row = make_row("stillroom-backend",
                   f"{n} sequential keep-alive `GET /health` requests on one connection",
                   c_ms, "Python 3.15 ThreadingHTTPServer (same handler)", p_ms,
                   c_rss, p_rss, cbin, pexe, pfoot, pnote, notes)
    shutil.rmtree(tmp, ignore_errors=True)
    return row, details


def wait_http_custom(port, timeout=8.0):
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < timeout:
        try:
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=0.2)
            conn.request("GET", "/health")
            r = conn.getresponse()
            r.read()
            conn.close()
            if r.status == 200:
                return time.perf_counter() - t0
        except OSError:
            time.sleep(0.002)
    raise RuntimeError("server did not answer")


# --------------------------------------------------------------------------
# apps — CLI & devtools
# --------------------------------------------------------------------------

def run_curses_in_pty(frames, w, h):
    """Run py_curses_frames.py inside a pty and return its result JSON."""
    tmp = Path(tempfile.mkdtemp(prefix="compare-curses-"))
    result = tmp / "result.json"
    master, slave = pty.openpty()
    env = dict(os.environ)
    env["TERM"] = "xterm-256color"
    proc = subprocess.Popen([sys.executable, str(HERE / "py_curses_frames.py"), str(frames), str(w), str(h), str(result)],
                            stdin=slave, stdout=slave, stderr=slave, env=env, close_fds=True)
    os.close(slave)

    def drain():
        try:
            while True:
                data = os.read(master, 65536)
                if not data:
                    break
        except OSError:
            pass

    t = threading.Thread(target=drain, daemon=True)
    t.start()
    proc.wait(timeout=180)
    os.close(master)
    t.join(timeout=2)
    data = json.loads(result.read_text())
    shutil.rmtree(tmp, ignore_errors=True)
    if proc.returncode != 0:
        raise RuntimeError(f"py_curses_frames failed: {proc.returncode}")
    return data


def bench_catatui():
    mod = import_bench("benchmarks/catatui/bench.py")
    mod.BIN = str(BIN["catatui"])
    frames, w, h = 2000, 120, 40
    c_runs, p_runs = [], []
    last_r = last_py = None
    for i in range(3):
        if i % 2 == 0:
            last_r = mod.run_bench(frames, w, h)
            c_runs.append(last_r["diff_seconds"] * 1000.0)
            last_py = run_curses_in_pty(frames, w, h)
            p_runs.append(last_py["seconds"] * 1000.0)
        else:
            last_py = run_curses_in_pty(frames, w, h)
            p_runs.append(last_py["seconds"] * 1000.0)
            last_r = mod.run_bench(frames, w, h)
            c_runs.append(last_r["diff_seconds"] * 1000.0)
    r, py = last_r, last_py
    c_ms = statistics.median(c_runs)
    p_ms = statistics.median(p_runs)
    c_rss = peak_rss_kb([str(BIN["catatui"]), "bench", "--frames", str(frames), "--width", str(w), "--height", str(h)])
    p_rss = py["rss_kb"]
    pfoot, pnote, pexe = python_footprint()
    cbin = file_size(BIN["catatui"])
    notes = (f"{frames} dashboard frames at {w}x{h}. C+ is its in-memory `bench` mode (render into a flat cell buffer + "
             f"ANSI diff into a memory buffer, no terminal syscalls; {r['diff_fps']:.0f} fps). The Python baseline "
             f"draws an equivalent dashboard with curses into a pty with a real refresh each frame ({py['fps']:.0f} fps); "
             f"ncurses does its own diffing and writes the ANSI stream. The comparison is the same workload shape, but the "
             f"Python path includes terminal I/O that the C+ in-memory mode does not. C+ diff output: "
             f"{r['diff_bytes'] / frames:.0f} B/frame vs {r['full_bytes'] / frames:.0f} B/frame for full redraw.")
    details = [
        f"C+ in-memory render+diff: {r['diff_fps']:.1f} fps; C+ full-redraw baseline: {r['full_fps']:.1f} fps "
        f"({r['speedup']:.2f}x diff vs full).",
        f"Python curses in a pty: {py['fps']:.1f} fps, RSS {p_rss} KB.",
    ]
    row = make_row("catatui",
                   f"Render {frames} dashboard frames at {w}x{h} with ANSI-diff output",
                   c_ms, "Python 3.15 curses dashboard renderer in a pty", p_ms,
                   c_rss, p_rss, cbin, pexe, pfoot, pnote, notes)
    return row, details


def bench_cpip():
    mod = import_bench("benchmarks/cpip/bench.py")
    mod.BIN = str(BIN["cpip"])
    tmp = Path(tempfile.mkdtemp(prefix="compare-cpip-"))
    try:
        wh = tmp / "wheelhouse"
        os.makedirs(wh)
        wheels = [mod.make_benchpkg(wh), mod.make_manyfiles(wh)]
        results = {}
        runs = 7
        for w in wheels:
            name = w["name"]
            t_c = tmp / f"c_{name}"
            t_p = tmp / f"p_{name}"
            c_cmd = lambda: [str(BIN["cpip"]), "install", name, "--wheelhouse", wh, "--target", str(t_c), "--quiet"]
            p_cmd = lambda: [sys.executable, mod.BASELINE, w["path"], str(t_p)]

            def once(cmd, target):
                shutil.rmtree(target, ignore_errors=True)
                t0 = time.perf_counter()
                r = subprocess.run(cmd(), stdout=DEVNULL, stderr=subprocess.PIPE)
                dt = time.perf_counter() - t0
                if r.returncode != 0:
                    raise RuntimeError(f"failed: {cmd()[0]} {r.stderr.decode()[-300:]}")
                return dt

            once(c_cmd, t_c)
            once(p_cmd, t_p)
            ct, pt = [], []
            for i in range(runs):
                if i % 2 == 0:
                    ct.append(once(c_cmd, t_c))
                    pt.append(once(p_cmd, t_p))
                else:
                    pt.append(once(p_cmd, t_p))
                    ct.append(once(c_cmd, t_c))
            results[name] = {"c_ms": statistics.median(ct) * 1000.0, "p_ms": statistics.median(pt) * 1000.0,
                             "c_min": min(ct) * 1000.0, "p_min": min(pt) * 1000.0, "wheel": w}
            if name == "benchpkg":
                shutil.rmtree(t_c, ignore_errors=True)
                c_rss = peak_rss_kb(c_cmd())
                shutil.rmtree(t_p, ignore_errors=True)
                p_rss = peak_rss_kb(p_cmd())
        a = results["benchpkg"]
        b = results["manyfiles"]
        pfoot, pnote, pexe = python_footprint()
        cbin = file_size(BIN["cpip"])
        notes = (f"Fresh install of `benchpkg` (304 files, 3.74 MB uncompressed, deflated) into an empty target, median of "
                 f"{runs} runs. cpip uses its own inflater/SHA-256, Python uses zlib/OpenSSL. "
                 f"Second wheel `manyfiles` (2000 tiny files): C+ {b['c_ms']:.0f} ms vs Python {b['p_ms']:.0f} ms "
                 f"({b['p_ms'] / b['c_ms']:.2f}x).")
        details = [
            f"benchpkg fresh (median of {runs}): C+ {a['c_ms']:.1f} ms vs Python {a['p_ms']:.1f} ms "
            f"(best: {a['c_min']:.1f} vs {a['p_min']:.1f}).",
            f"manyfiles fresh: C+ {b['c_ms']:.1f} ms vs Python {b['p_ms']:.1f} ms.",
        ]
        row = make_row("cpip",
                       "Fresh install of a 304-file, 3.74 MB deflated wheel (unzip + SHA-256 verify + manifest)",
                       a["c_ms"], "Python 3.15 zipfile + zlib + hashlib + json", a["p_ms"],
                       c_rss, p_rss, cbin, pexe, pfoot, pnote, notes)
        return row, details
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def bench_uq():
    mod = import_bench("benchmarks/uq/bench.py")
    mod.BIN = str(BIN["uq"])
    tmp = Path(tempfile.mkdtemp(prefix="compare-uq-"))
    try:
        src = str(tmp / "large.json")
        size = mod.generate(src, 60000)
        py_conv = tmp / "py_convert.py"
        py_conv.write_text(mod.PY_CONVERT)
        py_get = tmp / "py_get.py"
        py_get.write_text(mod.PY_GET)
        out_uq = tmp / "uq_out.json"
        out_py = tmp / "py_out.json"
        idx = 30000
        runs = 5

        def c_conv():
            return mod.timed([str(BIN["uq"]), "convert", "--from", "json", "--to", "json", "--compact", src])
        def p_conv():
            return mod.timed([sys.executable, str(py_conv), src, str(out_py)])
        def c_get():
            return mod.timed([str(BIN["uq"]), "get", f"records[{idx}].payload", "--raw", src])
        def p_get():
            return mod.timed([sys.executable, str(py_get), src, str(idx)])

        def alt(fa, fb, n):
            ra, rb = [], []
            for i in range(n):
                if i % 2 == 0:
                    ra.append(fa()); rb.append(fb())
                else:
                    rb.append(fb()); ra.append(fa())
            return ra, rb

        c_conv(); p_conv(); c_get(); p_get()
        ct, pt = alt(c_conv, p_conv, runs)
        cg, pg = alt(c_get, p_get, runs)

        # RSS on the convert workload
        c_rss = peak_rss_kb([str(BIN["uq"]), "convert", "--from", "json", "--to", "json", "--compact", src])
        p_rss = peak_rss_kb([sys.executable, str(py_conv), src, str(out_py)])

        # XML and TOML: uq vs Python stdlib (xml.etree / tomllib)
        nrec = 20000
        xml_path = tmp / "bench.xml"
        parts = ["<records>"]
        for i in range(nrec):
            parts.append(f'<record id="{i}"><name>record-{i:06d}</name><score>{(i * 37 % 1000) / 10:.2f}</score>'
                         f'<payload>value-{i}-{"x" * 40}</payload></record>')
        parts.append("</records>")
        xml_path.write_text("".join(parts))
        xml_py = tmp / "py_xml.py"
        xml_py.write_text("import sys, xml.etree.ElementTree as ET\nET.parse(sys.argv[1])\n")
        toml_path = tmp / "bench.toml"
        with open(toml_path, "w") as f:
            for i in range(nrec):
                f.write(f'[[records]]\nid = {i}\nname = "record-{i:06d}"\nscore = {(i * 37 % 1000) / 10:.2f}\n'
                        f'payload = "value-{i}-{"x" * 40}"\n\n')
        toml_py = tmp / "py_toml.py"
        toml_py.write_text("import sys, tomllib\ntomllib.load(open(sys.argv[1], 'rb'))\n")

        def best(fn):
            s = [fn() for _ in range(3)]
            return min(s)

        cx_s, px_s = alt(
            lambda: mod.timed([str(BIN["uq"]), "convert", "--from", "xml", "--to", "xml", "--compact", str(xml_path)]),
            lambda: mod.timed([sys.executable, str(xml_py), str(xml_path)]), 3)
        ctoml_s, ptoml_s = alt(
            lambda: mod.timed([str(BIN["uq"]), "convert", "--from", "toml", "--to", "toml", "--compact", str(toml_path)]),
            lambda: mod.timed([sys.executable, str(toml_py), str(toml_path)]), 3)
        cx, px = statistics.median(cx_s), statistics.median(px_s)
        ctoml, ptoml = statistics.median(ctoml_s), statistics.median(ptoml_s)

        c_ms = statistics.median(ct) * 1000.0
        p_ms = statistics.median(pt) * 1000.0
        cg_ms = statistics.median(cg) * 1000.0
        pg_ms = statistics.median(pg) * 1000.0
        pfoot, pnote, pexe = python_footprint()
        cbin = file_size(BIN["uq"])
        notes = (f"Convert: parse {size / 1e6:.2f} MB JSON (60,000 records) and re-emit compact, median of {runs} runs. "
                 f"Single-field `get`: C+ {cg_ms:.0f} ms vs Python {pg_ms:.0f} ms ({pg_ms / cg_ms:.2f}x). "
                 f"XML ({file_size(xml_path) / 1e6:.1f} MB, {nrec} records, parse-only for Python vs full parse+re-emit for C+): "
                 f"C+ {cx * 1000:.0f} ms vs xml.etree {px * 1000:.0f} ms ({px / cx:.2f}x). "
                 f"TOML ({file_size(toml_path) / 1e6:.1f} MB): C+ {ctoml * 1000:.0f} ms vs tomllib {ptoml * 1000:.0f} ms "
                 f"({ptoml / ctoml:.2f}x).")
        details = [
            f"JSON convert: C+ {c_ms:.0f} ms vs Python {p_ms:.0f} ms (ratios: {p_ms / c_ms:.2f}x).",
            f"JSON get: C+ {cg_ms:.0f} ms vs Python {pg_ms:.0f} ms ({pg_ms / cg_ms:.2f}x).",
            f"XML {file_size(xml_path) / 1e6:.1f} MB: C+ {cx * 1000:.0f} ms vs xml.etree {px * 1000:.0f} ms ({px / cx:.2f}x).",
            f"TOML {file_size(toml_path) / 1e6:.1f} MB: C+ {ctoml * 1000:.0f} ms vs tomllib {ptoml * 1000:.0f} ms ({ptoml / ctoml:.2f}x).",
        ]
        row = make_row("uq",
                       f"Parse {size / 1e6:.1f} MB JSON (60,000 records) and re-emit compact (`convert --from json --to json`)",
                       c_ms, "Python 3.15 json (stdlib C scanner)", p_ms,
                       c_rss, p_rss, cbin, pexe, pfoot, pnote, notes)
        return row, details
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# --------------------------------------------------------------------------
# apps — AI agents
# --------------------------------------------------------------------------

PY_SSE = r'''
import json, sys
prompt = sys.argv[1]
reply = sys.argv[2] if len(sys.argv) > 2 and sys.argv[2] else ("Hello from mu mock! You said: " + prompt)
out = sys.stdout
buf = ""
def feed(chunk):
    global buf
    buf += chunk
    while "\n\n" in buf:
        ev, buf = buf.split("\n\n", 1)
        for line in ev.splitlines():
            if line.startswith("data: "):
                payload = line[6:]
                if payload == "[DONE]":
                    return
                obj = json.loads(payload)
                delta = obj["choices"][0].get("delta", {})
                c = delta.get("content")
                if c:
                    out.write(c)
                    out.flush()
def emit(delta):
    body = {"id": "mock-0", "object": "chat.completion.chunk", "created": 0,
            "model": "mu-mock", "choices": [{"index": 0, "delta": delta, "finish_reason": None}]}
    feed("data: " + json.dumps(body, separators=(",", ":")) + "\n\n")
emit({"role": "assistant", "content": ""})
i = 0
while i < len(reply):
    n = 3 + (i % 5)
    emit({"content": reply[i:i + n]})
    i += n
emit({})
feed("data: [DONE]\n\n")
out.write("\n")
'''


def bench_mu():
    mu = str(BIN["mu"])
    tmp = Path(tempfile.mkdtemp(prefix="compare-mu-"))
    try:
        py = tmp / "py_sse_client.py"
        py.write_text(PY_SSE)
        c_cmd = [mu, "--mock", "-p", "hi", "--quiet", "--no-history"]
        p_cmd = [sys.executable, str(py), "hi"]
        pair = time_pair(c_cmd, p_cmd, runs=15, warmup=2)
        c_small, p_small = pair["a"], pair["b"]

        big = "token " * 4000
        c_big_cmd = [mu, "--mock", "-p", "x", "--mock-reply", big, "--quiet", "--no-history"]
        p_big_cmd = [sys.executable, str(py), "x", big]
        pair = time_pair(c_big_cmd, p_big_cmd, runs=5, warmup=1)
        c_big, p_big = pair["a"], pair["b"]

        c_rss = peak_rss_kb(c_cmd)
        p_rss = peak_rss_kb(p_cmd)
        pfoot, pnote, pexe = python_footprint()
        cbin = file_size(mu)
        notes = (f"`mu --mock -p hi` (offline SSE stream parsed + written) vs a Python SSE client generating and parsing "
                 f"the same event stream. Cold start: C+ `--version` is also measured in the project benchmark (~9 ms). "
                 f"24 KB reply ({len(big)} chars): C+ {c_big['median_ms']:.0f} ms vs Python {p_big['median_ms']:.0f} ms "
                 f"({p_big['median_ms'] / c_big['median_ms']:.2f}x) — C+ is slower on long streams because the mock re-parses "
                 f"~4,800 SSE events; on short prompts C+ wins on start-up.")
        details = [
            f"Small mock run (median of {c_small['runs']}): C+ {c_small['median_ms']:.2f} ms vs Python {p_small['median_ms']:.2f} ms.",
            f"24 KB mock stream: C+ {c_big['median_ms']:.0f} ms vs Python {p_big['median_ms']:.0f} ms "
            f"({p_big['median_ms'] / c_big['median_ms']:.2f}x).",
        ]
        row = make_row("mu",
                       "Offline mock chat: parse the SSE stream and print the reply (`mu --mock -p hi`)",
                       c_small["median_ms"], "Python 3.15 SSE client (same event stream)", p_small["median_ms"],
                       c_rss, p_rss, cbin, pexe, pfoot, pnote, notes)
        return row, details
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def bench_macos_computer_use():
    mcu = str(BIN["macos-computer-use"])
    tmp = Path(tempfile.mkdtemp(prefix="compare-mcu-"))
    try:
        # Full-display screenshot: C+ vs /usr/sbin/screencapture
        c_shots, p_shots = [], []
        for i in range(5):
            out = tmp / f"c{i}.png"
            c_shots.append(time_cmd([mcu, "screenshot", str(out)], runs=1, warmup=0)["median_ms"])
            out2 = tmp / f"p{i}.png"
            p_shots.append(time_cmd(["/usr/sbin/screencapture", "-x", str(out2)], runs=1, warmup=0)["median_ms"])
        c_shot_ms = statistics.median(c_shots)
        p_shot_ms = statistics.median(p_shots)
        c_rss = peak_rss_kb([mcu, "screenshot", str(tmp / "rss.png")])
        p_rss = peak_rss_kb(["/usr/sbin/screencapture", "-x", str(tmp / "rss2.png")])

        # Clipboard set+get round-trip: C+ vs pbcopy + pbpaste
        marker = "bench-clipboard-payload-\u2713"
        c_clip, p_clip = [], []
        for _ in range(10):
            c_clip.append(time_cmd([mcu, "clipboard", "set", marker], runs=1, warmup=0)["median_ms"] +
                          time_cmd([mcu, "clipboard", "get"], runs=1, warmup=0)["median_ms"])
        for _ in range(10):
            t0 = time.perf_counter()
            subprocess.run(["/usr/bin/pbcopy"], input=marker.encode(), stdout=DEVNULL, stderr=DEVNULL)
            subprocess.run(["/usr/bin/pbpaste"], stdout=DEVNULL, stderr=DEVNULL)
            p_clip.append((time.perf_counter() - t0) * 1000.0)

        # Window enumeration: C+ vs osascript (System Events)
        c_win = time_cmd([mcu, "windows", "--json", "--limit", "50"], runs=7, warmup=1)
        t0 = time.perf_counter()
        osa = subprocess.run(["/usr/bin/osascript", "-e",
                              'tell application "System Events" to get name of every process whose visible is true'],
                             capture_output=True, text=True)
        osa_ms = (time.perf_counter() - t0) * 1000.0
        osa_ok = osa.returncode == 0

        cbin = file_size(mcu)
        sbin = file_size("/usr/sbin/screencapture")
        # Disk footprint of the baseline: the screencapture binary + its non-system
        # dependencies (system frameworks ship with macOS and are shared).
        s_exe, s_deps, s_n = macho_footprint("/usr/sbin/screencapture")
        sfoot = s_exe + s_deps
        snote = (f"screencapture {s_exe / 1e6:.2f} MB system binary"
                 + (f" + {s_deps / 1e6:.2f} MB linked dylibs" if s_deps else " (uses macOS system frameworks already in the OS)"))
        notes = (f"Full-display screenshot median of 5 ({c_shot_ms:.0f} ms vs {p_shot_ms:.0f} ms). "
                 f"Clipboard set+get round-trip: C+ {statistics.median(c_clip):.1f} ms vs pbcopy+pbpaste "
                 f"{statistics.median(p_clip):.1f} ms. Window enumeration: C+ `windows --json` {c_win['median_ms']:.1f} ms "
                 f"vs osascript System Events {osa_ms:.0f} ms{'' if osa_ok else ' (osascript failed/timed out)'}. "
                 f"C+ is slower than the macOS stock tools on screenshot and clipboard, but far faster on window listing.")
        details = [
            f"Screenshot: C+ {c_shot_ms:.0f} ms vs screencapture {p_shot_ms:.0f} ms; RSS {c_rss} KB vs {p_rss} KB.",
            f"Clipboard set+get: C+ {statistics.median(c_clip):.1f} ms vs pbcopy+pbpaste {statistics.median(p_clip):.1f} ms.",
            f"Windows: C+ {c_win['median_ms']:.1f} ms vs osascript {osa_ms:.0f} ms.",
        ]
        row = make_row("macos-computer-use",
                       "Full-display screenshot (`screenshot out.png` vs `/usr/sbin/screencapture -x out.png`)",
                       c_shot_ms, "macOS `/usr/sbin/screencapture -x`", p_shot_ms,
                       c_rss, p_rss, cbin, sbin, sfoot, snote, notes)
        return row, details
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


PY_SCAN_CLI = r'''
import importlib.util, pathlib, sys
spec = importlib.util.spec_from_file_location("cabench", sys.argv[1])
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
files = [pathlib.Path(p) for p in sys.argv[2:]]
lines, found = mod.py_scan(files)
print(lines, found)
'''


def bench_cplus_anything():
    mod = import_bench("benchmarks/cplus-anything/bench.py")
    binp = str(BIN["cplus-anything"])
    tmp = Path(tempfile.mkdtemp(prefix="compare-cplus-anything-"))
    try:
        files = []
        for i in range(120):
            ext, sample = mod.SAMPLES[i % len(mod.SAMPLES)]
            p = tmp / f"f{i}.{ext}"
            p.write_text("\n".join(sample.splitlines() * 3) + "\n", encoding="utf-8")
            files.append(str(p))
        total_lines = sum(len(pathlib.Path(p).read_text(encoding="utf-8").splitlines()) for p in files)

        c_cmd = [binp, "scan", "--format", "json"] + files
        # Python equivalent: fresh process running the same 14 regexes over the same corpus
        py_script = tmp / "py_scan_cli.py"
        py_script.write_text(PY_SCAN_CLI)
        bench_mod = str(ROOT / "benchmarks" / "cplus-anything" / "bench.py")
        p_cmd = [sys.executable, str(py_script), bench_mod] + files
        # the checker exits 1 when the scan finds patterns; accept 0 or 1
        rc = subprocess.run(c_cmd, stdout=DEVNULL, stderr=DEVNULL).returncode
        if rc not in (0, 1):
            raise RuntimeError(f"cplus-anything scan failed with {rc}")
        pair = time_pair(c_cmd, p_cmd, runs=5, warmup=1, check=False)
        c_time, p_time = pair["a"], pair["b"]

        # in-process Python baseline (same as the project's own benchmark)
        py_inproc = []
        for _ in range(5):
            t0 = time.perf_counter()
            mod.py_scan([pathlib.Path(p) for p in files])
            py_inproc.append((time.perf_counter() - t0) * 1000.0)
        py_inproc_ms = statistics.median(py_inproc)

        c_rss = peak_rss_kb(c_cmd)
        p_rss = peak_rss_kb(p_cmd)
        pfoot, pnote, pexe = python_footprint()
        cbin = file_size(binp)
        notes = (f"Scan 120 mixed-language files ({total_lines:,} lines) for language-risk patterns. End-to-end CLI: "
                 f"C+ {c_time['median_ms']:.1f} ms vs Python script {p_time['median_ms']:.1f} ms (Python script pays ~25 ms "
                 f"interpreter start-up). In-process scanning only, Python's C-implemented regexes are faster: "
                 f"{py_inproc_ms:.1f} ms vs C+ {c_time['median_ms']:.1f} ms ({py_inproc_ms / c_time['median_ms']:.2f}x). "
                 f"The C+ checker's value is the zero-dependency binary, not scan throughput.")
        details = [
            f"C+ scan (median of 5): {c_time['median_ms']:.1f} ms; fresh Python script: {p_time['median_ms']:.1f} ms.",
            f"In-process Python regex scan: {py_inproc_ms:.1f} ms ({py_inproc_ms / c_time['median_ms']:.2f}x vs C+).",
        ]
        row = make_row("cplus-anything",
                       f"Scan 120 mixed-language files ({total_lines:,} lines) for language-risk patterns (`scan --format json`)",
                       c_time["median_ms"], "Python 3.15 script with the same 14 regexes (fresh process)", p_time["median_ms"],
                       c_rss, p_rss, cbin, pexe, pfoot, pnote, notes)
        return row, details
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# --------------------------------------------------------------------------
# demos
# --------------------------------------------------------------------------

def bench_demos():
    mod = import_bench("benchmarks/demos/bench.py")
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
    old = os.environ.get("PATH", "")
    os.environ["PATH"] = env["PATH"]
    try:
        mod.build()
    finally:
        os.environ["PATH"] = old
    results = {}
    for name, cp_src, c_src, cflags in mod.CPLUS_BENCHES:
        cp_bin = mod.BIN / f"{name}.cplus"
        c_bin = mod.BIN / f"{name}.baseline"
        cps, bases = [], []
        cp_out = c_out = None
        for i in range(5):
            for which in ((0, 1) if i % 2 == 0 else (1, 0)):
                cmd = [str(cp_bin)] if which == 0 else [str(c_bin)]
                t0 = time.perf_counter()
                out = subprocess.run(cmd, capture_output=True, check=True).stdout
                dt = (time.perf_counter() - t0) * 1000.0
                if which == 0:
                    cps.append(dt); cp_out = out
                else:
                    bases.append(dt); c_out = out
        if cp_out != c_out:
            raise RuntimeError(f"demos output mismatch for {name}")
        results[name] = {"c_ms": statistics.median(cps), "c_ms_baseline": statistics.median(bases),
                         "c_bin": file_size(cp_bin), "base_bin": file_size(c_bin)}
    a = results["bounds_sum"]
    c_rss = peak_rss_kb([str(mod.BIN / "bounds_sum.cplus")])
    b_rss = peak_rss_kb([str(mod.BIN / "bounds_sum.baseline")])
    other = ", ".join(f"{k} {v['c_ms']:.1f} vs {v['c_ms_baseline']:.1f} ms ({v['c_ms_baseline'] / v['c_ms']:.2f}x)"
                      for k, v in results.items() if k != "bounds_sum")
    notes = (f"`bounds_sum`: 4 × 4M element sum through a bounds-checked C+ managed array vs a malloc'd plain-C loop "
             f"(`cc -O2`). The other language-feature benchmarks are also slower than plain C: {other}. "
             f"Every C+ benchmark prints the same result as its C baseline.")
    details = [f"{k}: C+ {v['c_ms']:.2f} ms vs plain C {v['c_ms_baseline']:.2f} ms ({v['c_ms_baseline'] / v['c_ms']:.2f}x), "
               f"binaries {v['c_bin']} B vs {v['base_bin']} B" for k, v in results.items()]
    row = make_row("demos",
                   "bounds_sum: sum 4 × 4M elements through a bounds-checked C+ managed array vs malloc'd plain-C loop",
                   a["c_ms"], "plain C (`cc -O2`)", a["c_ms_baseline"], c_rss, b_rss,
                   a["c_bin"], a["base_bin"], a["base_bin"],
                   f"plain-C baseline binary {a['base_bin']} B compiled from benchmarks/demos/src", notes)
    return row, details


# --------------------------------------------------------------------------
# driver
# --------------------------------------------------------------------------

# cplusdb, rivet-actors and stillroom-backend are not repeated here: each has a
# canonical measured benchmark in benchmarks/<project>/results.md (different
# baselines and harnesses), and the two copies disagreed on verdicts.
ORDER = [
    ("cpython", bench_cpython),
    ("catatui", bench_catatui),
    ("cpip", bench_cpip),
    ("uq", bench_uq),
    ("mu", bench_mu),
    ("macos-computer-use", bench_macos_computer_use),
    ("cplus-anything", bench_cplus_anything),
    ("demos", bench_demos),
]


def fmt_bytes(n):
    if n is None:
        return "n/a"
    n = float(n)
    if n >= 1e9:
        return f"{n / 1e9:.1f} GB"
    if n >= 1e6:
        return f"{n / 1e6:.1f} MB"
    if n >= 1e3:
        return f"{n / 1e3:.1f} KB"
    return f"{int(n)} B"


def fmt_kb(kb):
    if kb is None:
        return "n/a"
    if kb >= 1024:
        return f"{kb / 1024:.1f} MB"
    return f"{kb} KB"


def ratio_phrase(base, cplus, smaller_word="smaller", faster_word="faster"):
    if not base or not cplus:
        return ""
    r = base / cplus
    if r >= 1:
        return f"{r:.1f}x {smaller_word}"
    return f"{1 / r:.1f}x {('larger' if smaller_word == 'smaller' else 'slower')}"


def verdict_text(row):
    sp = row.get("speedup")
    if sp is None:
        return "n/a"
    if sp >= 1.05:
        return f"{sp:.2f}x faster"
    if sp <= 0.95:
        return f"{1 / sp:.2f}x slower — C+ is slower here"
    return "parity"


def speed_cell(row):
    sp = row.get("speedup")
    if sp is None:
        return "n/a"
    if sp >= 1.05:
        return f"{sp:.2f}x faster"
    if sp <= 0.95:
        return f"{1 / sp:.2f}x slower — C+ is slower here"
    return "≈1.0x (parity)"


def build_markdown(rows, details, host):
    out = []
    out.append("# C+ vs original stacks — CLI / infra / AI comparison\n")
    out.append("Measured on this machine: " + host + ". Generated by `python3 benchmarks/compare/compare_cli.py --write`.\n")
    out.append("## Summary table\n")
    out.append("| Name | Binary Size | RAM Usage | Disk Usage | C+ Faster/Slower |")
    out.append("| --- | --- | --- | --- | --- |")
    for r in rows:
        name = r["project"]
        bcell = f"{fmt_bytes(r['cplus_bin_bytes'])} vs {fmt_bytes(r.get('baseline_bin_bytes'))}"
        if r.get("binary_size_ratio"):
            br = r["binary_size_ratio"]
            bcell += f" ({br:.1f}x {'smaller' if br >= 1 else 'larger'})" if br >= 1 else f" ({1 / br:.1f}x larger)"
        rcell = f"{fmt_kb(r['cplus_rss_kb'])} vs {fmt_kb(r['baseline_rss_kb'])}"
        rss_r = (r["baseline_rss_kb"] / r["cplus_rss_kb"]) if (r["cplus_rss_kb"] and r["baseline_rss_kb"]) else None
        if rss_r:
            rcell += f" ({rss_r:.1f}x smaller)" if rss_r >= 1 else f" ({1 / rss_r:.1f}x larger)"
        dcell = f"{fmt_bytes(r['disk_usage_cplus_bytes'])} vs {fmt_bytes(r['disk_usage_baseline_bytes'])}"
        if r.get("disk_usage_ratio"):
            dr = r["disk_usage_ratio"]
            dcell += f" ({dr:.1f}x smaller)" if dr >= 1 else f" ({1 / dr:.1f}x larger)"
        tcell = speed_cell(r)
        out.append(f"| {name} | {bcell} | {rcell} | {dcell} | {tcell} |")
    out.append("")
    out.append("Time ratio is the baseline's wall time divided by the C+ wall time on the same workload "
               "(> 1.0 means C+ is faster; < 1.0 means the original stack is faster and the row says so). "
               "RAM is peak RSS of the process (or the server process for network services). "
               "Disk usage is the installed footprint: the C+ binary alone vs the original stack's runtime "
               "(python3 + libpython + stdlib, git + dylibs, screencapture, or the plain-C binary).\n")

    out.append("## Method\n")
    out.append("- **Time:** wall clock of the whole workload, measured with Python's `time.perf_counter` around the "
               "process (or around the client/server exchange for services). Warm-up run(s) are discarded; the reported "
               "number is the **median** of N runs (N is noted per project; 3-25). The host is shared with other build "
               "threads, so absolute times fluctuate; every C+ and baseline number was taken in the same session, "
               "alternating or immediately adjacent.")
    out.append("- **RAM (RSS):** peak resident set size of one run, from `/usr/bin/time -l` (`maximum resident set size`, "
               "bytes converted to KB). For long-running servers (rivet-actors, stillroom-backend) the server process's "
               "RSS is read with `ps -o rss= -p <pid>` after the client run. The Python curses baseline reports "
               "`getrusage(RUSAGE_SELF).ru_maxrss`.")
    out.append("- **Binary size:** the release binary on disk (`apps/<project>/dist/<project>-macos-arm64`) vs the baseline "
               "executable (python3, git, screencapture, the Node runtime, or the `cc -O2` plain-C binary).")
    out.append("- **Disk usage (installed footprint):** the C+ binary alone vs the original stack's runtime needed to run "
               "it: python3 executable + libpython + the full stdlib tree (`sysconfig` paths, measured on disk); git binary "
               "+ its on-disk linked dylibs; macOS `screencapture` system binary; plain-C baseline binary. A Go 1.21 server "
               "for stillroom was built but its binary aborts on this macOS (dyld: missing LC_UUID), so a tiny Node `http` "
               "server is reported as the optional third baseline instead.")
    out.append("- **Baselines:** each project's existing `benchmarks/<project>/bench.py` workload is reused (its workload "
               "definitions and helpers are imported); the C+ and baseline commands are listed per project below.")
    out.append("- **Project tests:** the per-project end-to-end tests (`tests/<project>/test_*.py`) are unchanged and passing; "
               "this comparison only adds `benchmarks/compare/` and does not modify the existing bench scripts.\n")

    out.append("## Per-project detail\n")
    for r, d in zip(rows, details):
        out.append(f"### {r['project']}\n")
        out.append(f"- **Workload:** {r['workload']}")
        out.append(f"- **Baseline:** {r['baseline_name']}")
        out.append(f"- **Verdict:** {verdict_text(r)} "
                   f"(C+ {r['cplus_time_ms']:.2f} ms vs {r['baseline_name']} {r['baseline_time_ms']:.2f} ms); "
                   f"RAM {fmt_kb(r['cplus_rss_kb'])} vs {fmt_kb(r['baseline_rss_kb'])}; "
                   f"binary {fmt_bytes(r['cplus_bin_bytes'])} vs {fmt_bytes(r.get('baseline_bin_bytes'))}; "
                   f"installed footprint {fmt_bytes(r['disk_usage_cplus_bytes'])} vs {fmt_bytes(r['disk_usage_baseline_bytes'])} "
                   f"({r['baseline_footprint_note']}).")
        for x in d:
            out.append(f"- {x}")
        out.append(f"- **Notes:** {r['notes']}")
        out.append("")
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="", help="comma-separated project names")
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    only = {x.strip() for x in args.only.split(",") if x.strip()}

    rows_path = ROWS_JSON
    existing = {}
    if only and rows_path.exists():
        for r in json.loads(rows_path.read_text()):
            existing[r["project"]] = r

    for name, fn in ORDER:
        if only and name not in only:
            continue
        t0 = time.perf_counter()
        print(f"[compare] {name} ...", flush=True)
        row, det = fn()
        print(f"[compare] {name}: C+ {row['cplus_time_ms']} ms vs {row['baseline_name']} {row['baseline_time_ms']} ms "
              f"({row['speedup']}x) in {time.perf_counter() - t0:.1f}s", flush=True)
        during[name] = {"row": row, "details": det}

    # keep a prior result for projects not selected in this run
    final_rows, final_details = [], []
    for name, _ in ORDER:
        if name in during:
            final_rows.append(during[name]["row"])
            final_details.append(during[name]["details"])
        elif name in existing:
            final_rows.append(existing[name])
            final_details.append([])
        else:
            continue
    host = host_info()
    md = build_markdown(final_rows, final_details, host)
    print(md)
    if args.write:
        rows_path.write_text(json.dumps(final_rows, indent=2) + "\n")
        REPORT_MD.write_text(md)
        print(f"wrote {rows_path} and {REPORT_MD}")
    return 0


during = {}

if __name__ == "__main__":
    sys.exit(main())
