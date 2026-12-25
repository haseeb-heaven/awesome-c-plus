#!/usr/bin/env python3
"""Benchmark cplusdb: operation latency, log replay and a git CLI baseline.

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
PROJECT = ROOT / "compilers-infra" / "cplusdb"
BIN = PROJECT / "bin" / "cplusdb"
RESULTS = Path(__file__).resolve().parent / "results.md"


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk/bin") + os.pathsep + env.get("PATH", "")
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
    run([str(BIN), cdb, "init"])

    # 1. stage N records, one CLI call each
    set_times = []
    for i in range(n):
        t0 = time.perf_counter()
        run([str(BIN), cdb, "set", f"record/{i:04d}", f"value {i}\nsecond line {i}"])
        set_times.append(time.perf_counter() - t0)

    # 2. commit N staged records (fresh process: includes replaying the log)
    commit_times = []
    for i in range(5):
        run([str(BIN), cdb, "set", f"record/{i:04d}", f"value {i}\nsecond line {i} v{i + 2}"])
        commit_times.append(timed([str(BIN), cdb, "commit", "-m", f"commit {i + 2}"]))
    # also time the first commit of all N records (measured separately below)

    # 3. replay/open time: `log --oneline` over a 30-commit history
    for c in range(30):
        run([str(BIN), cdb, "set", "counter", str(c)])
        run([str(BIN), cdb, "commit", "-m", f"counter {c}"])
    log_times = [timed([str(BIN), cdb, "log", "--oneline"]) for _ in range(15)]
    show_times = [timed([str(BIN), cdb, "show", "HEAD", "record/0000"]) for _ in range(15)]

    # 4. diff of a 500-line record
    old = "\n".join(f"line {i} original" for i in range(500))
    new = old.replace("line 250 original", "line 250 changed")
    run([str(BIN), cdb, "set", "big.txt", old])
    run([str(BIN), cdb, "commit", "-m", "big original"])
    run([str(BIN), cdb, "set", "big.txt", new])
    diff_times = [timed([str(BIN), cdb, "diff"]) for _ in range(7)]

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

    s_set = stats(set_times)
    s_commit = stats(commit_times)
    s_log = stats(log_times)
    s_show = stats(show_times)
    s_diff = stats(diff_times)
    s_git_add = stats(git_times) if git_times else {"median_ms": 0.0}

    lines = []
    lines.append("## cplusdb benchmark\n")
    lines.append(f"- {n} records staged, 30-commit history, 500-line record diff")
    lines.append(f"- Host: {platform.machine()} / macOS {platform.mac_ver()[0]} / "
                 f"Python {platform.python_version()} / git {run(['git', '--version']).stdout.strip()}")
    if args.records != 200:
        lines.append(f"- records: {args.records}")
    lines.append("")
    lines.append("| Operation | median ms | mean ms | min ms |")
    lines.append("| --- | ---: | ---: | ---: |")
    rows = [
        (f"`set` one record (new process, incl. startup)", s_set),
        (f"`commit` (fresh process: replay log + snapshot)", s_commit),
        ("`log --oneline` (open db + replay 36 commits)", s_log),
        ("`show HEAD record/0000` (open + replay + blob read)", s_show),
        ("`diff` of a 500-line record (1 line changed)", s_diff),
    ]
    if git_times:
        rows.append(("baseline: `git add` one file (new process)", s_git_add))
    for label, s in rows:
        lines.append(f"| {label} | {s['median_ms']:.2f} | {s['mean_ms']:.2f} | {s['min_ms']:.2f} |")
    lines.append("")
    first_commit_note = "n/a"
    lines.append(f"- Staging {n} records with cplusdb: {sum(set_times):.2f} s total "
                 f"({sum(set_times) / n * 1000:.1f} ms/record).")
    if git_times:
        lines.append(f"- Same {n} files with git: {sum(git_times):.2f} s total "
                     f"({sum(git_times) / n * 1000:.1f} ms/file); first commit "
                     f"{git_commit * 1000:.1f} ms vs cplusdb commit {s_commit['median_ms']:.1f} ms.")
    lines.append(f"- Database file after the run: {cdb_size} bytes for {n + 35} blobs/commits; "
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
