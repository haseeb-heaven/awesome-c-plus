#!/usr/bin/env python3
"""Benchmark cplusdb (BloodDB-compatible CLI): operation latency, log replay
and a git CLI baseline.

Usage:
    python3 benchmarks/cplusdb/bench.py [--records 200] [--write]

--write refreshes benchmarks/cplusdb/results.md from the measured numbers.
"""
import argparse
import os
import platform
import shutil
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cplusdb"
BIN = PROJECT / "bin" / "cplusdb"
RESULTS = Path(__file__).resolve().parent / "results.md"


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
    subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)


def run(args, **kw):
    return subprocess.run(args, check=True, capture_output=True, text=True, **kw)


def timed(args, **kw):
    t0 = time.perf_counter()
    run(args, **kw)
    return time.perf_counter() - t0


def stats(times):
    return {
        "n": len(times),
        "median_ms": statistics.median(times) * 1000.0,
        "mean_ms": statistics.mean(times) * 1000.0,
        "min_ms": min(times) * 1000.0,
        "max_ms": max(times) * 1000.0,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--records", type=int, default=200)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    ensure_binary()
    n = args.records

    tmp = Path(tempfile.mkdtemp(prefix="cplusdb-bench-"))
    cdb = str(tmp / "bench.cdb")
    run([str(BIN), "init", cdb])

    # 1. put N text documents, one CLI call each (new process = open + replay + append)
    put_times = []
    for i in range(n):
        t0 = time.perf_counter()
        run([str(BIN), "put", cdb, f"record/{i:04d}", f"value {i}\nsecond line {i}", "--type", "text"])
        put_times.append(time.perf_counter() - t0)

    # 2. read one key back (fresh process), snapshot creation
    get_times = [timed([str(BIN), "get", cdb, "record/0000", "--raw"]) for _ in range(15)]
    snap_times = [timed([str(BIN), "snapshot", cdb, "create", f"s{i}"]) for i in range(5)]

    # 3. open/replay time over an N-revision history
    log_times = [timed([str(BIN), "log", cdb]) for _ in range(15)]
    scan_times = [timed([str(BIN), "scan", cdb, "--keys"]) for _ in range(10)]

    # 4. diff between two snapshots of a 500-field JSON document (one field changed)
    old = "{" + ",".join(f'"f{i}":{i}' for i in range(500)) + "}"
    new = old.replace('"f250":250', '"f250":-1')
    run([str(BIN), "put", cdb, "big", old])
    run([str(BIN), "snapshot", cdb, "create", "big1"])
    run([str(BIN), "put", cdb, "big", new])
    run([str(BIN), "snapshot", cdb, "create", "big2"])
    diff_times = [timed([str(BIN), "diff", cdb, "snapshot:big1", "snapshot:big2", "--values"])
                  for _ in range(7)]

    # 5. same N-record workload with git, for a CLI baseline
    git_dir = tmp / "gitrepo"
    git_dir.mkdir()
    git_times = []
    if shutil.which("git"):
        env = dict(os.environ)
        env.update({"GIT_AUTHOR_NAME": "bench", "GIT_AUTHOR_EMAIL": "bench@example.invalid",
                    "GIT_COMMITTER_NAME": "bench", "GIT_COMMITTER_EMAIL": "bench@example.invalid"})
        run(["git", "init", "-q"], cwd=git_dir, env=env)
        for i in range(n):
            (git_dir / f"record_{i:04d}.txt").write_text(f"value {i}\nsecond line {i}\n")
            t0 = time.perf_counter()
            run(["git", "add", f"record_{i:04d}.txt"], cwd=git_dir, env=env)
            git_times.append(time.perf_counter() - t0)
        git_commit = timed(["git", "commit", "-q", "-m", "first"], cwd=git_dir, env=env)
        git_replay = [timed(["git", "log", "--oneline"], cwd=git_dir, env=env) for _ in range(15)]
    else:
        git_commit = float("nan")
        git_replay = [float("nan")]

    cdb_size = os.path.getsize(cdb)
    git_size = 0
    if shutil.which("git"):
        for p in (git_dir / ".git").rglob("*"):
            if p.is_file():
                git_size += p.stat().st_size

    s_put = stats(put_times)
    s_get = stats(get_times)
    s_snap = stats(snap_times)
    s_log = stats(log_times)
    s_scan = stats(scan_times)
    s_diff = stats(diff_times)
    s_git_add = stats(git_times) if git_times else {"median_ms": 0.0}
    s_git_log = stats(git_replay)

    lines = []
    lines.append("## cplusdb benchmark\n")
    lines.append(f"- {n} text records written, 500-field JSON record diff between snapshots")
    lines.append(f"- Host: {platform.machine()} / macOS {platform.mac_ver()[0]} / "
                 f"Python {platform.python_version()} / git {run(['git', '--version']).stdout.strip()}")
    if args.records != 200:
        lines.append(f"- records: {args.records}")
    lines.append("")
    lines.append("| Operation | median ms | mean ms | min ms |")
    lines.append("| --- | ---: | ---: | ---: |")
    rows = [
        ("`put` one text record (new process: open, replay, append)", s_put),
        ("`get <id> --raw` (new process: open + replay + read)", s_get),
        ("`snapshot create` (new process)", s_snap),
        ("`log` (open db + replay the whole history)", s_log),
        ("`scan --keys` (open + list every live key)", s_scan),
        ("`diff snapshot:a snapshot:b --values` (500-field JSON, 1 changed)", s_diff),
    ]
    if git_times:
        rows.append(("baseline: `git add` one file (new process)", s_git_add))
        rows.append(("baseline: `git log --oneline` (new process)", s_git_log))
    for label, s in rows:
        lines.append(f"| {label} | {s['median_ms']:.2f} | {s['mean_ms']:.2f} | {s['min_ms']:.2f} |")
    lines.append("")
    lines.append(f"- Writing {n} records with cplusdb: {sum(put_times):.2f} s total "
                 f"({sum(put_times) / n * 1000:.1f} ms/record).")
    if git_times:
        lines.append(f"- Same {n} files with git: {sum(git_times):.2f} s total "
                     f"({sum(git_times) / n * 1000:.1f} ms/file); first commit "
                     f"{git_commit * 1000:.1f} ms vs cplusdb `snapshot create` {s_snap['median_ms']:.1f} ms.")
    lines.append(f"- Database file after the run: {cdb_size} bytes for {n + 1} live documents + history; "
                 f"the git repository `.git` is {git_size} bytes.")
    lines.append("")
    out = "\n".join(lines)
    print(out)

    if args.write:
        header = ("# cplusdb — measured results\n\n"
                  "Generated by `python3 benchmarks/cplusdb/bench.py --write`.\n"
                  "Numbers are from a single run on the machine named below; re-run to refresh.\n\n")
        RESULTS.write_text(header + out)
        print(f"wrote {RESULTS}")
    shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
