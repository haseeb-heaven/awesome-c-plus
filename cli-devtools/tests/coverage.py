#!/usr/bin/env python3
"""Measure clang line coverage of C+ CLI sources through the c+ lowering.

`c+ --keep-temp` lowers each translation unit and each included `.hp` header
to temporary C files that carry `#line` directives back to the C+ sources.
Clang's `-fprofile-instr-generate -fcoverage-mapping` data names those
temporary files, so this script merges the profile (`llvm-profdata`), reads
counts (`llvm-cov show`) and maps every measured temporary line back to its
original `.cp`/`.hp` line with a token-aware sequence alignment (C+ inserts
forward declarations and rewrites class method calls, so a pure line offset
or `#line` arithmetic drifts).

Usage:
  python3 tests/coverage.py --source cawk/cawk.cp \
      --test-script tests/cawk_test.py --env-var CAWK_BIN --scope app/cawk
"""
import argparse
import difflib
import glob
import os
import re
import shutil
import subprocess
import sys
import threading
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
CPLUS = os.path.join(ROOT, "build", "c+")
TOKEN_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*|\d+|[^\s]")


def run(cmd, env=None, cwd=ROOT, check=True):
    proc = subprocess.run(cmd, cwd=cwd, env=env, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if check and proc.returncode != 0:
        sys.stderr.write(proc.stdout)
        raise SystemExit(f"command failed ({proc.returncode}): {' '.join(cmd)}")
    return proc


def xcrun_tool(name):
    return subprocess.check_output(["xcrun", "-f", name], text=True).strip()


def similarity(a, b):
    a = a.strip()
    b = b.strip()
    if a == b:
        if a in ("{", "}", "};") or len(a) <= 2:
            return 2.0
        return 8.0
    if not a or not b:
        return -5.0
    ta = TOKEN_RE.findall(a)
    tb = TOKEN_RE.findall(b)
    sa = set(ta)
    sb = set(tb)
    union = len(sa | sb)
    jaccard = len(sa & sb) / union if union else 0.0
    ratio = difflib.SequenceMatcher(None, a, b).ratio()
    if jaccard >= 0.5 or ratio >= 0.65:
        return 2.5 + 5.0 * jaccard + 2.0 * ratio
    return -6.0


def align_lines(gen_lines, src_lines):
    """Global alignment; returns {gen_index: src_index} (0-based)."""
    n = len(gen_lines)
    m = len(src_lines)
    ins_penalty = -1.0
    del_penalty = -2.5
    dp = [[0.0] * (m + 1) for _ in range(n + 1)]
    trace = [[0] * (m + 1) for _ in range(n + 1)]
    for i in range(1, n + 1):
        dp[i][0] = dp[i - 1][0] + ins_penalty
        trace[i][0] = 1
    for j in range(1, m + 1):
        dp[0][j] = dp[0][j - 1] + del_penalty
        trace[0][j] = 2
    for i in range(1, n + 1):
        gi = gen_lines[i - 1]
        for j in range(1, m + 1):
            diag = dp[i - 1][j - 1] + similarity(gi, src_lines[j - 1])
            up = dp[i - 1][j] + ins_penalty
            left = dp[i][j - 1] + del_penalty
            if diag >= up and diag >= left:
                dp[i][j] = diag
                trace[i][j] = 0
            elif up >= left:
                dp[i][j] = up
                trace[i][j] = 1
            else:
                dp[i][j] = left
                trace[i][j] = 2
    mapping = {}
    i, j = n, m
    while i > 0 or j > 0:
        t = trace[i][j]
        if i > 0 and j > 0 and t == 0:
            mapping[i - 1] = j - 1
            i -= 1
            j -= 1
        elif i > 0 and (j == 0 or t == 1):
            i -= 1
        else:
            j -= 1
    return mapping


def build_mapping(path, source_cache, scope):
    with open(path, encoding="utf-8", errors="replace") as fh:
        lines = fh.read().splitlines()
    anchors = []
    for idx, line in enumerate(lines):
        m = re.match(r'^#line\s+(\d+)\s+"([^"]+)"', line)
        if m:
            anchors.append((idx, m.group(2), int(m.group(1))))
    mapping = {}

    def get_source(name):
        if name not in source_cache:
            p = name if os.path.isabs(name) else os.path.join(ROOT, name)
            if os.path.isfile(p):
                with open(p, encoding="utf-8", errors="replace") as fh:
                    source_cache[name] = fh.read().splitlines()
            else:
                source_cache[name] = []
        return source_cache[name]

    for ai, (idx, orig_file, start_line) in enumerate(anchors):
        orig_abs = orig_file if os.path.isabs(orig_file) else os.path.join(ROOT, orig_file)
        if not os.path.normpath(orig_abs).startswith(scope):
            continue
        end = anchors[ai + 1][0] if ai + 1 < len(anchors) else len(lines)
        gen_idx = [k for k in range(idx + 1, end) if lines[k].strip()]
        if not gen_idx:
            continue
        src = get_source(orig_file)
        if not src:
            continue
        if ai + 1 < len(anchors) and anchors[ai + 1][1] == orig_file:
            end_line = anchors[ai + 1][2] + 20
        else:
            end_line = start_line + (end - idx) + 120
        end_line = min(end_line, len(src))
        src_idx = [k for k in range(start_line - 1, end_line) if src[k].strip()]
        gen_lines = [lines[k] for k in gen_idx]
        src_lines = [src[k] for k in src_idx]
        if not src_lines:
            continue
        aligned = align_lines(gen_lines, src_lines)
        for gi, si in aligned.items():
            mapping[gen_idx[gi] + 1] = (orig_file, src_idx[si] + 1)
    return mapping


def parse_show(output):
    result = {}
    current = None
    row_re = re.compile(r"^\s*(\d+)\|([^|]*)\|")
    for line in output.splitlines():
        if line.endswith(":") and "|" not in line and not line.startswith(" "):
            current = line[:-1]
            result.setdefault(current, {})
            continue
        m = row_re.match(line)
        if not m or current is None:
            continue
        count_text = m.group(2).strip()
        if count_text.isdigit():
            result[current][int(m.group(1))] = int(count_text)
    return result


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source", required=True)
    ap.add_argument("--test-script", required=True)
    ap.add_argument("--env-var", required=True)
    ap.add_argument("--scope", required=True)
    ap.add_argument("--out-dir", default="build/cov")
    args = ap.parse_args()

    out_dir = os.path.join(ROOT, args.out_dir)
    shutil.rmtree(out_dir, ignore_errors=True)
    os.makedirs(out_dir)
    tmp_hdr = os.path.join(out_dir, "tmp_hdr")
    snap_hdr = os.path.join(out_dir, "snap_hdr")
    prof_dir = os.path.join(out_dir, "prof")
    os.makedirs(tmp_hdr)
    os.makedirs(snap_hdr)
    os.makedirs(prof_dir)
    for stale in glob.glob(os.path.join(ROOT, os.path.dirname(args.source),
                                        ".cplus-tmp-*.c")):
        os.remove(stale)

    binary = os.path.join(out_dir, "cov_bin")
    build_cmd = [
        CPLUS, args.source, "--default", "--no-werror",
        "--sanitize=none", "-I.", "--keep-temp",
        "-fprofile-instr-generate", "-fcoverage-mapping", "-o", binary,
    ]
    build_env = dict(os.environ)
    build_env["TMPDIR"] = tmp_hdr
    stop = threading.Event()

    def snapshot_headers():
        while not stop.is_set():
            for path in glob.glob(os.path.join(tmp_hdr, "cplus-hp-*.h")):
                dest = os.path.join(snap_hdr, os.path.basename(path))
                try:
                    src_size = os.path.getsize(path)
                    dst_size = os.path.getsize(dest) if os.path.exists(dest) else -1
                    if src_size > 0 and src_size != dst_size:
                        tmp_dest = dest + ".copy"
                        shutil.copyfile(path, tmp_dest)
                        os.replace(tmp_dest, dest)
                except OSError:
                    pass
            time.sleep(0.002)

    poller = threading.Thread(target=snapshot_headers, daemon=True)
    poller.start()
    try:
        run(build_cmd, env=build_env)
    finally:
        stop.set()
        poller.join(timeout=1.0)

    env = dict(os.environ)
    env[args.env_var] = binary
    env["LLVM_PROFILE_FILE"] = os.path.join(prof_dir, "run_%p.profraw")
    proc = run([sys.executable, args.test_script]
               if args.test_script.endswith(".py")
               else ["sh", args.test_script], env=env, check=False)
    sys.stdout.write(proc.stdout)
    if proc.returncode != 0:
        print("test script failed; coverage is partial", file=sys.stderr)

    profraws = sorted(glob.glob(os.path.join(prof_dir, "*.profraw")))
    if not profraws:
        raise SystemExit("no profile data produced")
    profdata = os.path.join(out_dir, "cov.profdata")
    run([xcrun_tool("llvm-profdata"), "merge", "-sparse", *profraws,
         "-o", profdata])
    for snap in glob.glob(os.path.join(snap_hdr, "cplus-hp-*.h")):
        if os.path.getsize(snap) > 0:
            shutil.copyfile(snap, os.path.join(tmp_hdr, os.path.basename(snap)))
    show = run([xcrun_tool("llvm-cov"), "show", binary,
                "-instr-profile=" + profdata]).stdout
    physical = parse_show(show)

    scope_abs = os.path.normpath(os.path.join(ROOT, args.scope))
    executable = {}
    covered = {}
    source_cache = {}
    for phys, counts in physical.items():
        actual = phys
        if not os.path.isfile(actual):
            candidate = os.path.join(snap_hdr, os.path.basename(phys))
            if os.path.isfile(candidate):
                actual = candidate
            else:
                continue
        if ".cplus-tmp-" in os.path.basename(actual):
            pass
        mapping = build_mapping(actual, source_cache, scope_abs)
        for line_no, count in counts.items():
            entry = mapping.get(line_no)
            if entry is None:
                continue
            orig_file, orig_line = entry
            orig_abs = orig_file if os.path.isabs(orig_file) else os.path.join(ROOT, orig_file)
            orig_norm = os.path.normpath(orig_abs)
            if not orig_norm.startswith(scope_abs):
                continue
            executable.setdefault(orig_norm, set()).add(orig_line)
            if count > 0:
                covered.setdefault(orig_norm, set()).add(orig_line)

    total_exec = 0
    total_cov = 0
    files = sorted(executable)
    for path in files:
        ex = executable.get(path, set())
        cov = covered.get(path, set())
        miss = sorted(ex - cov)
        total_exec += len(ex)
        total_cov += len(ex) - len(miss)
        pct = 100.0 * (len(ex) - len(miss)) / len(ex) if ex else 100.0
        print(f"{os.path.relpath(path, ROOT)}: {len(ex) - len(miss)}/{len(ex)} "
              f"lines ({pct:.2f}%)")
        if miss:
            with open(path, encoding="utf-8", errors="replace") as fh:
                src = fh.read().splitlines()
            for line in miss:
                text = src[line - 1] if line - 1 < len(src) else ""
                print(f"  uncovered {os.path.relpath(path, ROOT)}:{line}: {text}")
    overall = 100.0 * total_cov / total_exec if total_exec else 0.0
    print(f"TOTAL {total_cov}/{total_exec} lines ({overall:.2f}%)")

    for stale in glob.glob(os.path.join(ROOT, os.path.dirname(args.source),
                                        ".cplus-tmp-*.c")):
        os.remove(stale)
    return 0 if files and overall >= 100.0 else 1


if __name__ == "__main__":
    sys.exit(main())
