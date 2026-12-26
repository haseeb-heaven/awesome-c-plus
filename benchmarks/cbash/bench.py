#!/usr/bin/env python3
"""Benchmark cbash against /bin/bash on the same shell scripts.

Each workload is run under both shells; the captured stdout must be
byte-identical before anything is timed. Wall time is measured around the
process (median of several runs) and peak RSS comes from /usr/bin/time -l
(macOS) or /usr/bin/time -v (Linux) when available.

Run from this folder: python3 bench.py
"""
import hashlib
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CBASH = os.environ.get("CBASH", os.path.join(ROOT, "apps", "cbash", "bin", "cbash"))
BASH = os.environ.get("BASH", "/bin/bash")
RUNS = int(os.environ.get("BENCH_RUNS", "7"))


def ensure_cbash():
    if os.path.exists(CBASH):
        return
    subprocess.run(["bash", os.path.join(ROOT, "apps", "cbash", "build.sh"), "--debug"],
                   cwd=os.path.join(ROOT, "apps", "cbash"), check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)


def time_binary(binary, args):
    """Returns (elapsed_seconds, peak_rss_kib_or_None, stdout_bytes)."""
    time_bin = shutil.which("time") or "/usr/bin/time"
    use_gnu = os.uname().sysname == "Linux"
    rss = None
    if os.path.exists("/usr/bin/time"):
        tf = tempfile.NamedTemporaryFile(delete=False)
        tf.close()
        argv = ["/usr/bin/time", "-v" if use_gnu else "-l", "-o", tf.name, binary] + args
        start = time.perf_counter()
        proc = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        elapsed = time.perf_counter() - start
        with open(tf.name, "r", errors="replace") as fh:
            txt = fh.read()
        os.unlink(tf.name)
        if use_gnu:
            m = re.search(r"Maximum resident set size \(kbytes\):\s*(\d+)", txt)
            if m:
                rss = int(m.group(1))
        else:
            m = re.search(r"(\d+)\s+maximum resident set size", txt)
            if m:
                rss = int(m.group(1)) // 1024
        return elapsed, rss, proc.stdout, proc.returncode, proc.stderr
    start = time.perf_counter()
    proc = subprocess.run([binary] + args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    elapsed = time.perf_counter() - start
    return elapsed, None, proc.stdout, proc.returncode, proc.stderr


WORKLOADS = [
    ("startup", "n=0; exit 0", "process launch and exit"),
    ("arith-loop", "i=0; s=0; while (( i < 20000 )); do (( s += i * 2 )); (( i++ )); done; echo $s",
     "20k arithmetic iterations (arithmetic expansion + (( )) )"),
    ("string-ops", "for ((i=0;i<4000;i++)); do s=\"pre${i}suf\"; a=${s#pre}; b=${a%suf}; "
                   "c=${b/1/one}; done; echo \"$c\"",
     "4k parameter-expansion iterations (prefix/suffix strip, replace)"),
    ("functions-arrays",
     "acc() { local out=\"\"; for w in \"$@\"; do out=\"$out,$w\"; done; printf '%s\\n' \"$out\"; }\n"
     "sum=0\n"
     "for i in $(seq 1 500); do\n"
     "  v=$(acc a b c d)\n"
     "  arr+=(\"$v\")\n"
     "  (( sum += ${#v} ))\n"
     "done\n"
     "echo \"${#arr[@]} $sum\"",
     "500 function calls in command substitution + array append"),
    ("builtin-printf", "for ((i=0;i<3000;i++)); do printf '%05d %s\\n' $i item; done",
     "3k printf calls"),
    ("external-pipe", "seq 1 20000 | grep 7 | wc -l", "pipeline through external tools"),
]


def main():
    ensure_cbash()
    print(f"cbash: {CBASH}  bash: {BASH}  runs: {RUNS}")
    print()
    results = []
    for name, script, desc in WORKLOADS:
        out = {}
        digests = {}
        for label, binary in (("bash", BASH), ("cbash", CBASH)):
            args = ["-c", script]
            times = []
            rss_vals = []
            last_out = b""
            rc = 0
            for _ in range(RUNS):
                elapsed, rss, stdout, rc, stderr = time_binary(binary, args)
                times.append(elapsed)
                last_out = stdout
                if rss is not None:
                    rss_vals.append(rss)
                if rc != 0:
                    sys.stderr.write(f"{label} failed on {name}: rc={rc} {stderr[:200]!r}\n")
                    return 1
            digests[label] = hashlib.sha256(last_out).hexdigest()
            out[label] = (statistics.median(times), statistics.median(rss_vals) if rss_vals else None)
        match = digests["bash"] == digests["cbash"]
        b_t, b_r = out["bash"]
        c_t, c_r = out["cbash"]
        ratio = c_t / b_t if b_t > 0 else float("nan")
        print(f"{name:16s} bash {b_t*1000:8.2f} ms   cbash {c_t*1000:8.2f} ms   "
              f"ratio {ratio:5.2f}x   output {'identical' if match else 'DIFFERS'}")
        results.append((name, desc, b_t, c_t, b_r, c_r, match, digests["cbash"]))
    print()
    print("| Workload | bash | cbash | cbash / bash | bash RSS | cbash RSS | output |")
    print("| --- | ---: | ---: | ---: | ---: | ---: | --- |")
    for name, desc, b_t, c_t, b_r, c_r, match, digest in results:
        ratio = c_t / b_t if b_t > 0 else float("nan")
        br = f"{b_r} KiB" if b_r else "n/a"
        cr = f"{c_r} KiB" if c_r else "n/a"
        print(f"| {name} | {b_t*1000:.2f} ms | {c_t*1000:.2f} ms | {ratio:.2f}x | {br} | {cr} | "
              f"{'identical' if match else 'DIFFERS'} |")
    if not all(r[6] for r in results):
        print("\nOutput mismatch between shells", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
