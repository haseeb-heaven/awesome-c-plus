#!/usr/bin/env python3
"""cgit benchmark: measures cgit end-to-end against the real git CLI.

Every workload runs the same shell-level operations through both tools in
fresh temporary repositories on the same machine, so the numbers compare
process startup, object hashing, zlib compression and index I/O end to end.

Usage: python3 benchmarks/cgit/bench.py [--json out.json]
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

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CGIT = os.path.join(ROOT, "apps", "cgit", "bin", "cgit")

ENV = dict(os.environ)
ENV.update(
    {
        "GIT_AUTHOR_NAME": "Bench",
        "GIT_AUTHOR_EMAIL": "bench@example.com",
        "GIT_COMMITTER_NAME": "Bench",
        "GIT_COMMITTER_EMAIL": "bench@example.com",
        "GIT_CONFIG_NOSYSTEM": "1",
        "GIT_CONFIG_GLOBAL": os.devnull,
    }
)


def run(tool, args, cwd):
    p = subprocess.run([tool] + args, cwd=cwd, env=ENV, capture_output=True, text=True)
    if p.returncode != 0:
        raise RuntimeError("%s %s failed (%d): %s" % (tool, " ".join(args), p.returncode, p.stderr[-500:]))
    return p


def timed(tool, args, cwd):
    t0 = time.perf_counter()
    run(tool, args, cwd)
    return time.perf_counter() - t0


def write_files(root, count, lines=40, prefix="file"):
    os.makedirs(root, exist_ok=True)
    for i in range(count):
        path = os.path.join(root, "%s_%03d.txt" % (prefix, i))
        with open(path, "w", encoding="utf-8") as fh:
            for j in range(lines):
                fh.write("payload line %d of file %d — shared repeated text for compression\n" % (j, i))


def prepare_repo(tool, root, files=60, commits=15):
    os.makedirs(root, exist_ok=True)
    run(tool, ["init", "-b", "main", root] if tool == CGIT else ["init", "-b", "main", "."], root if tool == CGIT else root)
    for cfg in (["config", "user.name", "Bench"], ["config", "user.email", "bench@example.com"]):
        run("git", cfg, root)
    for c in range(commits):
        write_files(root, files, lines=20, prefix="c%02d" % c)
        run(tool, ["add", "."], root)
        run(tool, ["commit", "-m", "commit %d" % c], root)
    return root


def bench_tool(tool, label):
    results = {}
    tmp = tempfile.mkdtemp(prefix="cgit-bench-")
    try:
        # 1. init
        d = os.path.join(tmp, "init")
        os.makedirs(d)
        results["init"] = statistics.median(timed(tool, ["init", "-b", "main", d], tmp) if tool == CGIT
                                            else timed(tool, ["init", "-b", "main", "."], d) for _ in range(5))
        # 2. add + commit 100 small files
        d = os.path.join(tmp, "add")
        os.makedirs(d)
        run(tool, ["init", "-b", "main", d] if tool == CGIT else ["init", "-b", "main", "."], d if tool == CGIT else d)
        for cfg in (["config", "user.name", "Bench"], ["config", "user.email", "bench@example.com"]):
            run("git", cfg, d)
        write_files(d, 100, lines=30, prefix="add")
        results["add_100_files"] = timed(tool, ["add", "."], d)
        results["commit"] = timed(tool, ["commit", "-m", "initial"], d)

        # history repo for log/status/clone
        hist = os.path.join(tmp, "history")
        prepare_repo(tool, hist, files=40, commits=20)
        results["status_clean"] = statistics.median(timed(tool, ["status"], hist) for _ in range(5))
        with open(os.path.join(hist, "c19_000.txt"), "a", encoding="utf-8") as fh:
            fh.write("one more line\n")
        results["status_dirty"] = statistics.median(timed(tool, ["status"], hist) for _ in range(5))
        results["log_20_commits"] = statistics.median(timed(tool, ["log", "--oneline"], hist) for _ in range(5))
        results["rev_parse"] = statistics.median(timed(tool, ["rev-parse", "HEAD~10"], hist) for _ in range(5))

        clone_dest = os.path.join(tmp, "cloned-%s" % label)
        results["clone_local"] = timed(tool, ["clone", hist, clone_dest], tmp)

        # diff of a 1200-line file with a small edit
        d = os.path.join(tmp, "diff")
        os.makedirs(d)
        run(tool, ["init", "-b", "main", d] if tool == CGIT else ["init", "-b", "main", "."], d)
        for cfg in (["config", "user.name", "Bench"], ["config", "user.email", "bench@example.com"]):
            run("git", cfg, d)
        path = os.path.join(d, "big.txt")
        lines = ["line %05d some content here\n" % i for i in range(1200)]
        with open(path, "w", encoding="utf-8") as fh:
            fh.writelines(lines)
        run(tool, ["add", "."], d)
        run(tool, ["commit", "-m", "big"], d)
        lines[600] = "line 00600 CHANGED\n"
        with open(path, "w", encoding="utf-8") as fh:
            fh.writelines(lines)
        results["diff_1200_lines"] = statistics.median(timed(tool, ["diff"], d) for _ in range(3))

        # three-way merge of a 400-line file
        d = os.path.join(tmp, "merge")
        os.makedirs(d)
        run(tool, ["init", "-b", "main", d] if tool == CGIT else ["init", "-b", "main", "."], d)
        for cfg in (["config", "user.name", "Bench"], ["config", "user.email", "bench@example.com"]):
            run("git", cfg, d)
        path = os.path.join(d, "m.txt")
        base = ["merge base line %04d\n" % i for i in range(400)]
        with open(path, "w", encoding="utf-8") as fh:
            fh.writelines(base)
        run(tool, ["add", "."], d)
        run(tool, ["commit", "-m", "base"], d)
        run(tool, ["checkout", "-b", "feature"], d)
        theirs = list(base)
        theirs[350] = "line changed by feature\n"
        with open(path, "w", encoding="utf-8") as fh:
            fh.writelines(theirs)
        run(tool, ["add", "."], d)
        run(tool, ["commit", "-m", "feature"], d)
        run(tool, ["checkout", "main"], d)
        ours = list(base)
        ours[50] = "line changed by main\n"
        with open(path, "w", encoding="utf-8") as fh:
            fh.writelines(ours)
        run(tool, ["add", "."], d)
        run(tool, ["commit", "-m", "main"], d)
        results["merge_3way_400_lines"] = timed(tool, ["merge", "feature"], d)

        # large history (100 commits) for log and rev walking
        big = os.path.join(tmp, "big-history")
        prepare_repo(tool, big, files=1, commits=100)
        results["log_100_commits"] = statistics.median(timed(tool, ["log", "--oneline"], big) for _ in range(3))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return results


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    if not os.path.isfile(CGIT):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "cgit", "build.sh")], check=True)
    print("cgit benchmark — binary: %s" % CGIT)
    print("machine: %s %s, python %s" % (os.uname().sysname, os.uname().machine, sys.version.split()[0]))
    cgit_res = bench_tool(CGIT, "cgit")
    git_res = bench_tool("git", "git")
    order = [
        ("init", "init"),
        ("add_100_files", "add 100 files (~30 lines each)"),
        ("commit", "commit"),
        ("status_clean", "status (clean, 40 files)"),
        ("status_dirty", "status (1 modified file)"),
        ("log_20_commits", "log --oneline (20 commits)"),
        ("log_100_commits", "log --oneline (100 commits, 1 file each)"),
        ("rev_parse", "rev-parse HEAD~10"),
        ("diff_1200_lines", "diff (1200-line file, 1 line changed)"),
        ("merge_3way_400_lines", "merge 3-way (400-line file, 2 edits)"),
        ("clone_local", "clone local (20 commits, 800 files)"),
    ]
    print()
    print("| workload | cgit (ms) | git (ms) | ratio (cgit/git) |")
    print("| --- | ---: | ---: | ---: |")
    rows = []
    for key, label in order:
        c = cgit_res[key]
        g = git_res[key]
        print("| %s | %.1f | %.1f | %.2fx |" % (label, c * 1000, g * 1000, c / g if g > 0 else 0))
        rows.append({"workload": key, "label": label, "cgit_ms": c * 1000, "git_ms": g * 1000,
                     "ratio": c / g if g > 0 else None})
    if args.json:
        with open(args.json, "w", encoding="utf-8") as fh:
            json.dump(rows, fh, indent=2)


if __name__ == "__main__":
    main()
