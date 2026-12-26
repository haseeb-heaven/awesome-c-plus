#!/usr/bin/env python3
"""Benchmark cgdb against direct LLDB batch runs.

Measures (on this machine, release build):
  - start-up latency: wall time for a session that sets one breakpoint and runs
  - backend round-trip cost: locals / registers / memory queries per operation
  - stepping throughput: `next` steps per second through a tight loop
  - frontend-only `list` rendering throughput (no LLDB round trip)

The baseline is the same work driven by LLDB's own `-b -s <script>` batch
mode, which is the fastest way to use LLDB without a human at the prompt.

Usage: python3 benchmarks/cgdb/bench.py [--repeat N] [--write]
"""
import argparse
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "apps", "cgdb", "bin", "cgdb")
CC = shutil.which("cc") or shutil.which("clang") or "/usr/bin/cc"
LLDB = shutil.which("lldb") or "/usr/bin/lldb"

BENCH_SRC = """#include <stdio.h>

volatile int sink = 0;

int spin(int n) {
    int acc = 0;
    for (int i = 0; i < n; i++) {
        acc += i;
        sink = acc;
    }
    return acc;
}

int main(void) {
    int total = spin(5000);
    sink = total;
    printf("total=%d\\n", total);
    return 0;
}
"""

LOOP_LINE = 8          # acc += i; inside the loop
N_LOCALS = 200
N_REGISTERS = 50
N_MEMORY = 100
N_STEPS = 300
N_LIST = 20000


def ensure_built():
    if not os.path.exists(BIN):
        proj = os.path.dirname(os.path.dirname(BIN))
        subprocess.run(["bash", "build.sh"], cwd=proj, check=True)


def build_fixture(tmpdir):
    src = os.path.join(tmpdir, "bench.c")
    exe = os.path.join(tmpdir, "bench")
    with open(src, "w") as fh:
        fh.write(BENCH_SRC)
    subprocess.run([CC, "-g", "-O0", "-o", exe, src], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return exe


def cgdb_session(exs, fixture, timeout=900):
    args = [BIN, "--batch", "--json"]
    for cmd in exs:
        args += ["-ex", cmd]
    args.append(fixture)
    t0 = time.perf_counter()
    p = subprocess.run(args, capture_output=True, text=True, timeout=timeout)
    dt = time.perf_counter() - t0
    if p.returncode != 0:
        raise RuntimeError("cgdb failed: %s" % (p.stderr[-400:] or p.stdout[-400:]))
    return dt


def lldb_session(commands, fixture, timeout=900):
    fd, path = tempfile.mkstemp(suffix=".lldb")
    with os.fdopen(fd, "w") as fh:
        fh.write("\n".join(commands) + "\n")
    try:
        t0 = time.perf_counter()
        p = subprocess.run([LLDB, "-b", "-s", path, fixture], capture_output=True,
                           text=True, timeout=timeout)
        dt = time.perf_counter() - t0
        if p.returncode != 0:
            raise RuntimeError("lldb failed: %s" % p.stderr[-400:])
        return dt
    finally:
        os.unlink(path)


def median_run(fn, repeat):
    times = []
    for _ in range(repeat):
        times.append(fn())
    return statistics.median(times)


def measure(repeat):
    tmpdir = tempfile.mkdtemp(prefix="cgdb-bench-")
    try:
        fixture = build_fixture(tmpdir)
        rows = []

        # ---- start-up (break + run) -------------------------------------
        cg_start = median_run(lambda: cgdb_session(["break spin", "run"], fixture), repeat)
        ld_start = median_run(lambda: lldb_session(["breakpoint set -n spin", "run"], fixture), repeat)
        rows.append(("start-up to breakpoint (break + run)", "ms", cg_start * 1000.0,
                     ld_start * 1000.0, False))

        # ---- locals round-trip -------------------------------------------
        locals_exs = ["break spin", "run"] + ["locals"] * N_LOCALS
        cg_loc = cgdb_session(locals_exs, fixture)
        ld_loc = lldb_session(["breakpoint set -n spin", "run"] + ["frame variable"] * N_LOCALS, fixture)
        cg_per = max(cg_loc - cg_start, 0.0005) / N_LOCALS * 1000.0
        ld_per = max(ld_loc - ld_start, 0.0005) / N_LOCALS * 1000.0
        rows.append(("locals query (per op)", "ms", cg_per, ld_per, False))

        # ---- registers round-trip ----------------------------------------
        cg_reg = cgdb_session(["break spin", "run"] + ["registers"] * N_REGISTERS, fixture)
        ld_reg = lldb_session(["breakpoint set -n spin", "run"] + ["register read"] * N_REGISTERS, fixture)
        cg_per = max(cg_reg - cg_start, 0.0005) / N_REGISTERS * 1000.0
        ld_per = max(ld_reg - ld_start, 0.0005) / N_REGISTERS * 1000.0
        rows.append(("registers query (per op)", "ms", cg_per, ld_per, False))

        # ---- memory round-trip -------------------------------------------
        cg_mem = cgdb_session(["break spin", "run"] + ["memory &acc 64"] * N_MEMORY, fixture)
        ld_mem = lldb_session(["breakpoint set -n spin", "run"] + ["memory read -c 64 &acc"] * N_MEMORY, fixture)
        cg_per = max(cg_mem - cg_start, 0.0005) / N_MEMORY * 1000.0
        ld_per = max(ld_mem - ld_start, 0.0005) / N_MEMORY * 1000.0
        rows.append(("memory read 64 B (per op)", "ms", cg_per, ld_per, False))

        # ---- stepping throughput -----------------------------------------
        cg_step = cgdb_session(["break bench.c:%d" % LOOP_LINE, "run"] + ["next"] * N_STEPS, fixture)
        ld_step = lldb_session(["breakpoint set -f bench.c -l %d" % LOOP_LINE, "run"] +
                               ["thread step-over"] * N_STEPS, fixture)
        cg_steps_s = N_STEPS / max(cg_step - cg_start, 0.001)
        ld_steps_s = N_STEPS / max(ld_step - ld_start, 0.001)
        rows.append(("stepping rate (`next` per second)", "steps/s", cg_steps_s, ld_steps_s, True))

        # ---- frontend-only source listing --------------------------------
        list_time = cgdb_session(["break bench.c:%d" % LOOP_LINE, "run"] + ["list"] * N_LIST, fixture)
        list_rate = N_LIST / max(list_time - cg_start, 0.001)
        rows.append(("frontend source render (`list`)", "ops/s", list_rate, None, True))

        return rows
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


def verdict(mine, base, higher_better):
    if base is None:
        return "cgdb frontend only (no LLDB baseline)"
    if higher_better:
        ratio = base / mine if mine > 0 else float("inf")
    else:
        ratio = mine / base if base > 0 else float("inf")
    if ratio < 0.97:
        return "cgdb %.2fx faster" % (1.0 / ratio)
    if ratio > 1.03:
        return "cgdb %.2fx slower" % ratio
    return "parity (%.2fx)" % (1.0 if ratio == 0 else (ratio if ratio >= 1 else 1.0 / ratio))


def format_table(rows):
    lines = [
        "| Benchmark | Unit | cgdb (C+ frontend) | LLDB batch baseline | Verdict |",
        "| --- | --- | ---: | ---: | --- |",
    ]
    def fmt(v):
        if v >= 1000:
            return f"{v:,.0f}"
        if v >= 1:
            return f"{v:,.2f}"
        return f"{v:.3f}"

    for name, unit, mine, base, higher_better in rows:
        mine_s = fmt(mine)
        base_s = fmt(base) if base is not None else "-"
        lines.append(f"| {name} | {unit} | {mine_s} | {base_s} | {verdict(mine, base, higher_better)} |")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repeat", type=int, default=3, help="repetitions for median timings")
    ap.add_argument("--write", action="store_true", help="write benchmarks/cgdb/results.md")
    args = ap.parse_args()
    ensure_built()
    print("cgdb benchmark: %d repetitions for start-up, %d locals, %d registers, %d memory reads, %d steps, %d lists"
          % (args.repeat, N_LOCALS, N_REGISTERS, N_MEMORY, N_STEPS, N_LIST))
    rows = measure(args.repeat)
    table = format_table(rows)
    print()
    print(table)
    if args.write:
        machine = subprocess.run(["uname", "-sm"], capture_output=True, text=True).stdout.strip()
        out = os.path.join(ROOT, "benchmarks", "cgdb", "results.md")
        with open(out, "w") as fh:
            fh.write("# cgdb benchmark results\n\n")
            fh.write(f"Measured on this machine: {machine}, macOS arm64, C+ 0.3.3-alpha release build.\n\n")
            fh.write("Baseline: LLDB's `-b -s <script>` batch mode doing the same work. "
                     "Per-operation figures subtract the measured start-up time and divide by the "
                     "number of operations in the session, so they isolate the frontend + protocol cost.\n\n")
            fh.write(table + "\n\n")
            fh.write("Reading the table: start-up is dominated by LLDB's own launch; the per-operation "
                     "rows isolate the frontend + JSON protocol cost. `registers` is the heaviest query "
                     "because a full register dump is ~17 KB of JSON (GPR + FP/NEON sets) that the C+ "
                     "frontend parses into a tree on every call. Timings vary with machine load; "
                     "re-run the script to refresh.\n\n")
            fh.write(f"Reproduce with `python3 benchmarks/cgdb/bench.py --write` "
                     f"(start-up median of {args.repeat}; {N_LOCALS} locals, {N_REGISTERS} register dumps, "
                     f"{N_MEMORY} memory reads, {N_STEPS} steps, {N_LIST} list renders per session).\n")
        print("\nwrote", out)


if __name__ == "__main__":
    main()
