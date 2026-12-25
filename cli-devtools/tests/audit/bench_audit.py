#!/usr/bin/env python3
"""Audit benchmark for bgrep/bfd/bdu against Blood and system tools.

Every timed run is a real process on the shared corpus; output is written to a
file, hashed, and the work done is cross-checked against an independent Python
count over the corpus. Nothing is timed around a no-op or a discarded command.

Usage: bench_audit.py [--corpus DIR] [--repeats 11] [--json FILE]
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.environ.get("BIN_DIR", os.path.join(ROOT, "build"))
BLOOD = os.path.expanduser("~/.capy/work/blood-bin")
DEFAULT_CORPUS = os.path.expanduser("~/.capy/work/cli-corpus")


def dir_bytes_and_truth(tree):
    total = 0
    grep_hits = 0
    log_names = 0
    for base, _dirs, files in os.walk(tree):
        for name in files:
            path = os.path.join(base, name)
            if os.path.islink(path):
                continue
            try:
                st = os.stat(path)
            except OSError:
                continue
            total += st.st_size
            if re.search(r"file_.*\.log$", name):
                log_names += 1
            try:
                with open(path, "rb") as fh:
                    for line in fh:
                        if b"needle_7f3a" in line:
                            grep_hits += 1
            except OSError:
                pass
    return total, grep_hits, log_names


def sha256_file(path, sort_lines=False):
    h = hashlib.sha256()
    if sort_lines:
        with open(path, "rb") as fh:
            lines = sorted(fh.read().splitlines())
        h.update(b"\n".join(lines))
    else:
        with open(path, "rb") as fh:
            for chunk in iter(lambda: fh.read(1 << 20), b""):
                h.update(chunk)
    return h.hexdigest()[:16]


def run_to_file(argv, cwd, out_path):
    start = time.perf_counter_ns()
    with open(out_path, "wb") as out_fh:
        proc = subprocess.run(argv, cwd=cwd, stdout=out_fh,
                              stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
    elapsed = (time.perf_counter_ns() - start) / 1e6
    return elapsed, proc.returncode


def verify_bgrep(path, expected, _name=None):
    with open(path, "rb") as fh:
        lines = fh.read().splitlines()
    return len(lines) == expected, len(lines)


def verify_bfd(path, expected, _name=None):
    with open(path, "rb") as fh:
        lines = [l for l in fh.read().splitlines() if l]
    return len(lines) == expected, len(lines)


def verify_bdu(path, tree, apparent_bytes, name=None):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        first = fh.readline().strip()
    parts = first.split("\t")
    if not parts or not parts[0].isdigit():
        return False, first[:80]
    if name == "du":
        # BSD du has no --apparent-size; it reports allocated blocks.
        return int(parts[0]) > 0, int(parts[0])
    want = (apparent_bytes + 1023) // 1024
    return int(parts[0]) in (want, want - 1, want + 1), int(parts[0])


def max_rss_kb(argv, cwd):
    time_bin = "/usr/bin/time"
    if not os.path.exists(time_bin):
        return None
    proc = subprocess.run([time_bin, "-l", *argv], cwd=cwd,
                          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                          stdin=subprocess.DEVNULL)
    text = proc.stderr.decode("utf-8", "replace")
    m = re.search(r"(\d+)\s+maximum resident set size", text)
    if not m:
        return None
    return int(m.group(1)) / 1024.0


def startup_ms(binary, version_args, repeats=21):
    if not os.path.exists(binary):
        return None
    times = []
    for _ in range(repeats):
        start = time.perf_counter_ns()
        proc = subprocess.run([binary, *version_args], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
        elapsed = (time.perf_counter_ns() - start) / 1e6
        if proc.returncode not in (0, 1, 64):
            return None
        times.append(elapsed)
    return statistics.median(times)


def bench_variant(name, binary, args, cwd, repeats, verify, size_bytes,
                  sort_lines=False):
    if not os.path.exists(binary):
        return None
    with tempfile.TemporaryDirectory(prefix="cplu80-bench-") as tmp:
        out_path = os.path.join(tmp, "out")
        warm_ms, warm_rc = run_to_file([binary, *args], cwd, out_path)
        if warm_rc != 0:
            return {"name": name, "error": f"exit {warm_rc}"}
        ok, observed = verify(out_path)
        if not ok:
            return {"name": name, "error": f"verification failed: {observed}"}
        digest = sha256_file(out_path, sort_lines)
        times = []
        for _ in range(repeats):
            elapsed, rc = run_to_file([binary, *args], cwd, out_path)
            if rc != 0:
                return {"name": name, "error": f"repeat exit {rc}"}
            if sha256_file(out_path, sort_lines) != digest:
                return {"name": name, "error": "output changed between repeats"}
            times.append(elapsed)
        rss = max_rss_kb([binary, *args], cwd)
    return {
        "name": name,
        "binary": os.path.abspath(binary),
        "median_ms": round(statistics.median(times), 3),
        "min_ms": round(min(times), 3),
        "max_ms": round(max(times), 3),
        "digest": digest,
        "verified": observed if isinstance(observed, int) else True,
        "rss_kb": round(rss, 1) if rss is not None else None,
        "binary_bytes": size_bytes,
    }


def file_size(path):
    return os.path.getsize(path) if os.path.exists(path) else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--corpus", default=DEFAULT_CORPUS)
    ap.add_argument("--repeats", type=int, default=11)
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    tree = os.path.join(args.corpus, "tree")
    if not os.path.isdir(tree):
        print(f"bench_audit: corpus tree missing: {tree}", file=sys.stderr)
        return 2
    tree_bytes, grep_hits, log_names = dir_bytes_and_truth(tree)
    apparent_bytes = sum(
        os.stat(os.path.join(base, name)).st_size
        for base, _d, files in os.walk(tree) for name in files
        if not os.path.islink(os.path.join(base, name))
    )
    print(f"corpus: tree {tree_bytes} bytes, {grep_hits} bgrep hits, "
          f"{log_names} log files, apparent {apparent_bytes} bytes")

    tools = {
        "bgrep": {
            "verify": lambda p, n: verify_bgrep(p, grep_hits, n),
            "variants": [
                ("c+", os.path.join(BIN, "cgrep")),
                ("blood", os.path.join(BLOOD, "bgrep-0.1.9", "bgrep")),
                ("rg", shutil.which("rg")),
                ("grep", shutil.which("grep")),
            ],
            "args": lambda name: (
                ["-n", "-F", "--no-heading", "needle_7f3a", "tree"]
                if name in ("c+", "blood", "rg")
                else ["-rnF", "needle_7f3a", "tree"]
            ),
            "version": ["--version"],
        },
        "bfd": {
            "verify": lambda p, n: verify_bfd(p, log_names, n),
            "variants": [
                ("c+", os.path.join(BIN, "cfd")),
                ("blood", os.path.join(BLOOD, "bfd-0.1.5", "bfd")),
                ("find", shutil.which("find")),
            ],
            "args": lambda name: (
                ["--type", "f", "--no-ignore", r"file_.*\.log$", "tree"]
                if name in ("c+", "blood")
                else ["tree", "-type", "f", "-name", "file_*.log"]
            ),
            "version": ["--version"],
        },
        "bdu": {
            "verify": lambda p, n: verify_bdu(p, tree, apparent_bytes, n),
            "variants": [
                ("c+", os.path.join(BIN, "cdu")),
                ("blood", os.path.join(BLOOD, "bdu-0.1.3", "bdu")),
                ("du", shutil.which("du")),
            ],
            "args": lambda name: (
                ["--apparent", "-s", "tree"]
                if name in ("c+", "blood")
                else ["-sk", "tree"]
            ),
            "version": ["--version"],
        },
    }

    report = {"corpus": {"tree_bytes": tree_bytes, "grep_hits": grep_hits,
                         "log_files": log_names, "apparent_bytes": apparent_bytes},
              "repeats": args.repeats, "tools": {}}
    for tool, spec in tools.items():
        results = []
        for name, binary in spec["variants"]:
            if binary is None or not os.path.exists(binary):
                results.append({"name": name, "error": "binary not found"})
                continue
            entry = bench_variant(name, binary, spec["args"](name), args.corpus,
                                  args.repeats,
                                  lambda p, n=name: spec["verify"](p, n),
                                  file_size(binary),
                                  sort_lines=tool in ("bgrep", "bfd"))
            if entry is None:
                results.append({"name": name, "error": "not runnable"})
                continue
            if "error" not in entry:
                entry["throughput_mb_s"] = round(
                    (tree_bytes / 1048576.0) / (entry["median_ms"] / 1000.0), 2
                )
                entry["startup_ms"] = round(
                    startup_ms(binary, spec["version"]) or -1, 3
                )
            results.append(entry)
        report["tools"][tool] = results
        print(f"\n{tool}:")
        for entry in results:
            if "error" in entry:
                print(f"  {entry['name']:8s} {entry['error']}")
            else:
                print(f"  {entry['name']:8s} {entry['median_ms']:8.2f} ms  "
                      f"rss={entry['rss_kb']} KiB  "
                      f"{entry['throughput_mb_s']:7.1f} MB/s  "
                      f"startup={entry['startup_ms']} ms  "
                      f"size={entry['binary_bytes']} B")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as fh:
            json.dump(report, fh, indent=2, sort_keys=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
