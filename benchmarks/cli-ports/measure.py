#!/usr/bin/env python3
"""Wall-clock benchmark for one Blood CLI tool (or its C+ port).

Usage:
  measure.py --binary /path/to/bgrep [--tool bgrep] [--repeats 11]
             [--corpus DIR] [--expect FILE] [--record FILE] [--tsv FILE]

The workload is inferred from --tool, or from --binary's basename when --tool
is omitted. A C+ port name (cawk, cjq, ctools, cgrep, cfd, cdu) selects the
workload of the Blood tool it ports. Every
repeat is a real end-to-end process run on the fixed corpus from
gen_corpus.py, and its output is hashed and compared with expected.json so a
binary that skips work fails verification instead of timing fast.
"""

import argparse
import hashlib
import json
import math
import os
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_CORPUS = os.path.join(HERE, "out", "corpus")
DEFAULT_EXPECT = os.path.join(HERE, "expected.json")

WORKLOADS = {
    "bgrep": {
        "args": ["--no-heading", "-n", "-F", "needle_7f3a", "tree"],
        "verify": "stdout",
        "sort_lines": True,
    },
    "bfd": {
        "args": ["--type", "f", "--no-ignore", r"file_.*\.log$", "tree"],
        "verify": "stdout",
        "sort_lines": True,
    },
    "bdu": {
        "args": ["--apparent", "-s", "tree"],
        "verify": "stdout",
    },
    "bjq": {
        "args": ["-c", ".[] | select(.score >= 90) | {id, name}", "data.json"],
        "verify": "stdout",
    },
    "bawk": {
        "args": ["-F", "\t", "$3 >= 900 { sum += $3; n++ } END { printf \"%d %.2f\\n\", n, sum / n }", "records.tsv"],
        "verify": "stdout",
    },
    "blood-tools": {
        "args": ["shim", "--all", "--dir", "<scratch>"],
        "verify": "shims",
        "shims": ["awk", "du", "fd", "jq", "rg"],
    },
    "casket": {
        "args": ["run", "<action>", "<dest>"],
        "verify": "file",
        "file": "out/o.txt",
    },
}

ALIASES = {
    "cawk": "bawk",
    "cjq": "bjq",
    "ctools": "blood-tools",
    "cgrep": "bgrep",
    "cfd": "bfd",
    "cdu": "bdu",
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def sha256_stdout(path: str, sort_lines: bool) -> str:
    if not sort_lines:
        return sha256_file(path)
    with open(path, "rb") as fh:
        lines = sorted(fh.read().splitlines())
    return sha256_bytes(b"\n".join(lines) + b"\n")


def write_casket_action(path: str, corpus: str) -> None:
    action = {
        "roots": [
            {"name": "bin", "kind": "read", "source": "/bin"},
            {"name": "src", "kind": "read", "source": os.path.join(corpus, "tree")},
            {"name": "work", "kind": "copy", "source": "src"},
            {"name": "out", "kind": "output"},
        ],
        "cwd": {"root": "work"},
        "argv": [
            {"root": "bin", "suffix": "sh"},
            {"text": "-c"},
            {"text": 'cat d00/file_00_000.txt > "$out/o.txt"'},
        ],
        "env": [
            {"name": "PATH", "value": {"root": "bin"}},
            {"name": "out", "value": {"root": "out"}},
        ],
        "network": "off",
    }
    with open(path, "w", encoding="utf-8") as fh:
        json.dump(action, fh)


def run_once(binary: str, tool: str, spec: dict, corpus: str, scratch: str,
             iterations: int = 1) -> tuple:
    """Run the workload `iterations` times; return (total_s, per_run_s, digest, error)."""
    workload = ALIASES.get(tool, tool)
    verify = spec["verify"]
    args = list(spec["args"])
    stdout_path = None
    dest = None
    if workload == "blood-tools":
        shim_dir = os.path.join(scratch, "shims")
        shutil.rmtree(shim_dir, ignore_errors=True)
        args = [a.replace("<scratch>", shim_dir) for a in args]
    elif tool == "casket":
        action_path = os.path.join(scratch, "action.json")
        write_casket_action(action_path, os.path.abspath(corpus))
        dest = os.path.join(scratch, "result")
        shutil.rmtree(dest, ignore_errors=True)
        args = [a.replace("<action>", action_path).replace("<dest>", dest) for a in args]
    else:
        stdout_path = os.path.join(scratch, "stdout")

    total_ns = 0
    digest = None
    for _ in range(iterations):
        start = time.perf_counter_ns()
        if verify == "stdout":
            with open(stdout_path, "wb") as out_fh:
                proc = subprocess.run([binary, *args], cwd=corpus, stdout=out_fh,
                                      stderr=subprocess.PIPE)
            total_ns += time.perf_counter_ns() - start
            if proc.returncode != 0:
                return total_ns / 1e9, 0.0, None, (
                    f"exit {proc.returncode}: "
                    f"{proc.stderr.decode(errors='replace').strip()[:200]}")
            run_digest = sha256_stdout(stdout_path, spec.get("sort_lines", False))
        elif verify == "shims":
            shim_dir = os.path.join(scratch, "shims")
            shutil.rmtree(shim_dir, ignore_errors=True)
            start = time.perf_counter_ns()
            proc = subprocess.run([binary, *args], cwd=scratch, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE)
            total_ns += time.perf_counter_ns() - start
            if proc.returncode != 0:
                return total_ns / 1e9, 0.0, None, (
                    f"exit {proc.returncode}: "
                    f"{proc.stderr.decode(errors='replace').strip()[:200]}")
            missing = [name for name in spec["shims"]
                       if not os.path.isfile(os.path.join(shim_dir, name))]
            if missing:
                return total_ns / 1e9, 0.0, None, f"missing shims: {', '.join(missing)}"
            run_digest = sha256_bytes(("\n".join(sorted(spec["shims"]))).encode())
        else:
            dest = os.path.join(scratch, "result")
            shutil.rmtree(dest, ignore_errors=True)
            start = time.perf_counter_ns()
            proc = subprocess.run([binary, *args], cwd=scratch, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE)
            total_ns += time.perf_counter_ns() - start
            if proc.returncode != 0:
                return total_ns / 1e9, 0.0, None, (
                    f"exit {proc.returncode}: "
                    f"{proc.stderr.decode(errors='replace').strip()[:200]}")
            result_file = os.path.join(dest, spec["file"])
            if not os.path.isfile(result_file):
                return total_ns / 1e9, 0.0, None, f"missing output file {spec['file']}"
            run_digest = sha256_file(result_file)
        if digest is None:
            digest = run_digest
        elif digest != run_digest:
            return total_ns / 1e9, 0.0, None, "output differs between iterations"
    total = total_ns / 1e9
    return total, total / iterations, digest, None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", required=True)
    ap.add_argument("--tool", default=None)
    ap.add_argument("--repeats", type=int, default=11)
    ap.add_argument("--min-seconds", type=float, default=10.0,
                    help="minimum duration of each timed sample in seconds (0 = one run per sample)")
    ap.add_argument("--corpus", default=DEFAULT_CORPUS)
    ap.add_argument("--expect", default=DEFAULT_EXPECT)
    ap.add_argument("--record", default=None, help="write observed digests to this JSON file")
    ap.add_argument("--tsv", default=None, help="append one result row to this TSV file")
    ap.add_argument("--label", default=None, help="label for the row (default: binary version string)")
    args = ap.parse_args()

    tool = args.tool or os.path.basename(args.binary)
    workload = ALIASES.get(tool, tool)
    if workload not in WORKLOADS:
        known = sorted(WORKLOADS) + sorted(ALIASES)
        print(f"unknown tool {tool!r}; known: {', '.join(known)}", file=sys.stderr)
        return 2
    if args.repeats < 1:
        print("--repeats must be >= 1", file=sys.stderr)
        return 2
    if args.min_seconds < 0:
        print("--min-seconds must be >= 0", file=sys.stderr)
        return 2
    if not os.path.isdir(args.corpus):
        print(f"corpus not found at {args.corpus}; run gen_corpus.py first", file=sys.stderr)
        return 2

    spec = WORKLOADS[workload]
    expected = {}

    expected_sha = None
    if not args.record and os.path.isfile(args.expect):
        with open(args.expect, encoding="utf-8") as fh:
            expected = json.load(fh)
        expected_sha = expected.get(workload, {}).get("sha256")

    samples_s, run_s, digests, errors = [], [], [], []
    iterations = 1
    with tempfile.TemporaryDirectory(prefix=f"cli-bench-{tool}-") as scratch:
        if args.min_seconds > 0:
            elapsed_s, per_run_s, digest, err = run_once(
                args.binary, tool, spec, args.corpus, scratch, 1)
            if err:
                print(f"FAIL {tool}: {err}", file=sys.stderr)
                return 1
            if per_run_s > 0:
                iterations = max(1, int(math.ceil(args.min_seconds / per_run_s)))
        for _ in range(args.repeats):
            # Top up a sample past --min-seconds when a calibration run was
            # slowed by host contention, so every sample really lasts >= 10 s.
            sample_s = 0.0
            runs = 0
            sample_digest = None
            err = None
            while True:
                elapsed_s, per_run_s, digest, err = run_once(
                    args.binary, tool, spec, args.corpus, scratch, iterations)
                sample_s += elapsed_s
                runs += iterations
                if err:
                    break
                if sample_digest is None:
                    sample_digest = digest
                elif sample_digest != digest:
                    err = "output differs between iterations"
                    break
                if args.min_seconds <= 0 or sample_s >= args.min_seconds:
                    break
                if per_run_s > 0:
                    iterations = max(
                        1, int(math.ceil((args.min_seconds - sample_s) / per_run_s)))
            samples_s.append(sample_s)
            run_s.append(sample_s / runs if runs > 0 else 0.0)
            if err:
                errors.append(err)
            else:
                digests.append(sample_digest)

    if errors:
        print(f"FAIL {tool}: {errors[0]}", file=sys.stderr)
        return 1
    if len(set(digests)) != 1:
        print(f"FAIL {tool}: output differs between repeats", file=sys.stderr)
        return 1
    digest = digests[0]
    status = "PASS"
    if expected_sha is not None and expected_sha != digest:
        status = "DIGEST-MISMATCH"
    if status != "PASS":
        print(f"FAIL {tool}: output digest {digest} != expected {expected_sha}", file=sys.stderr)
        return 1

    if args.record:
        record = {}
        if os.path.isfile(args.record):
            with open(args.record, encoding="utf-8") as fh:
                record = json.load(fh)
        record[workload] = {"sha256": digest}
        with open(args.record, "w", encoding="utf-8") as fh:
            json.dump(record, fh, indent=2, sort_keys=True)
            fh.write("\n")

    label = args.label
    if not label:
        try:
            label = subprocess.run([args.binary, "--version"], capture_output=True, text=True, timeout=5).stdout.strip().splitlines()[0]
        except (OSError, subprocess.SubprocessError):
            label = os.path.basename(args.binary)

    median = statistics.median(run_s)
    low, high = min(run_s), max(run_s)
    spread = high - low
    rel = (spread / median * 100.0) if median > 0 else 0.0
    sample_median = statistics.median(samples_s)
    row = {
        "tool": tool,
        "label": label,
        "binary": os.path.abspath(args.binary),
        "platform": f"{platform.system()} {platform.machine()}",
        "repeats": str(args.repeats),
        "iterations": str(iterations),
        "median_s": f"{median:.6f}",
        "min_s": f"{low:.6f}",
        "max_s": f"{high:.6f}",
        "spread_s": f"{spread:.6f}",
        "spread_pct": f"{rel:.1f}",
        "sample_median_s": f"{sample_median:.2f}",
        "sha256": digest[:16],
        "status": status,
    }
    print(f"{tool}: {status}  median={median:.4f} s  min={low:.4f}  max={high:.4f}  spread={spread:.4f} s ({rel:.1f}%)  sample={sample_median:.2f} s ({iterations} runs x {args.repeats} repeats)  [{label}]")
    if args.tsv:
        header = ["tool", "label", "platform", "repeats", "iterations", "median_s", "min_s", "max_s", "spread_s", "spread_pct", "sample_median_s", "sha256", "status"]
        write_header = not os.path.exists(args.tsv) or os.path.getsize(args.tsv) == 0
        with open(args.tsv, "a", encoding="utf-8") as fh:
            if write_header:
                fh.write("\t".join(header) + "\n")
            fh.write("\t".join(row[k] for k in header) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
