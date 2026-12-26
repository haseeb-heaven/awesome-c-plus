#!/usr/bin/env python3
"""Benchmark csh against the system POSIX shell (/bin/sh) and bash.

Measures startup latency, shell-language throughput (builtin loops, functions,
arithmetic, command substitution, pipelines) and parse-only throughput on a
generated script. All numbers are wall-clock medians of repeated runs measured
on this machine.
"""
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CSH = os.environ.get("CSH_BIN") or os.path.join(ROOT, "apps", "csh", "bin", "csh")

SHELLS = [("csh", CSH)]
for name, path in [("/bin/sh", "/bin/sh"), ("bash", "/bin/bash")]:
    if os.path.exists(path):
        SHELLS.append((name, path))


def time_runs(fn, runs=5):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        fn()
        times.append(time.perf_counter() - t0)
    return statistics.median(times)


def run_script(shell, tmp, code, timeout=120):
    script = os.path.join(tmp, "bench.sh")
    with open(script, "w") as f:
        f.write(code)
    subprocess.run([shell, script], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                   timeout=timeout, check=True)


def measure_startup(tmp, shell_path, runs=30):
    def one():
        subprocess.run([shell_path, "-c", "true"], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, check=True)
    return time_runs(one, runs)


def main():
    if not os.path.exists(CSH):
        sys.stderr.write(f"csh binary not found: {CSH}\n")
        return 1
    tmp = tempfile.mkdtemp(prefix="csh-bench-")
    results = {}
    try:
        results["startup"] = {}
        for name, path in SHELLS:
            results["startup"][name] = measure_startup(tmp, path)

        cases = [
            ("while_loop_20000",
             'i=0; while [ $i -lt 20000 ]; do i=$((i+1)); done\n', 3),
            ("for_loop_20000",
             'for i in $(seq 1 20000); do :; done\n', 3),
            ("function_calls_5000",
             'f() { :; }; i=0; while [ $i -lt 5000 ]; do f; i=$((i+1)); done\n', 3),
            ("arithmetic_20000",
             'i=0; while [ $i -lt 20000 ]; do x=$((i*2+1)); i=$((i+1)); done\n', 3),
            ("cmd_subst_200",
             'i=0; while [ $i -lt 200 ]; do x=$(echo hi); i=$((i+1)); done\n', 3),
            ("pipeline_200",
             'i=0; while [ $i -lt 200 ]; do echo $i | cat > /dev/null; i=$((i+1)); done\n', 3),
            ("parse_only_5000_lines",
             "".join("v%d=$((%d+1)); echo ${v%d:-x} > /dev/null\n" % (i, i, i) for i in range(5000)), 3),
        ]
        results["cases"] = {}
        for cname, code, runs in cases:
            row = {}
            for name, path in SHELLS:
                if name == "csh" and cname == "parse_only_5000_lines":
                    script = os.path.join(tmp, "parse.sh")
                    with open(script, "w") as f:
                        f.write(code)

                    def parse_run():
                        subprocess.run([path, "-n", script], stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL, check=True)
                    row[name] = time_runs(parse_run, runs)
                else:
                    # generate the script once per shell so $(seq) is shared
                    script = os.path.join(tmp, cname + ".sh")
                    with open(script, "w") as f:
                        f.write(code)

                    def exec_run(s=path, sc=script):
                        subprocess.run([s, sc], stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL, check=True, timeout=180)
                    row[name] = time_runs(exec_run, runs)
            results["cases"][cname] = row
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    print(json.dumps(results, indent=2))
    if "--json" in sys.argv:
        out = sys.argv[sys.argv.index("--json") + 1]
        with open(out, "w") as f:
            json.dump(results, f, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
