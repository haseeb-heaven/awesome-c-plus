#!/usr/bin/env python3
"""Benchmark cformat: throughput on a generated C+ corpus, startup latency,
and a comparison with clang-format on the same corpus.

Usage:
    python3 benchmarks/cformat/bench.py [--repeats N] [--json]

Everything is measured on this machine with repeated end-to-end process runs;
the median is reported. clang-format is an optional baseline: when it is not
installed the comparison rows are skipped.
"""
import argparse
import hashlib
import json
import os
import resource
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cformat")
BIN = os.path.join(APP, "bin", "cformat")
CORPUS_BLOCKS = 240


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True,
                       stdout=subprocess.DEVNULL)


def find_clang_format():
    for c in [os.environ.get("CLANG_FORMAT"), shutil.which("clang-format"),
              "/opt/homebrew/bin/clang-format", "/usr/bin/clang-format"]:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    return None


def make_corpus(blocks=CORPUS_BLOCKS):
    parts = ["#include <stdio.h>\n#include <stdlib.h>\n\n"]
    for i in range(blocks):
        parts.append(
            "typedef struct Item%d { int id; char *name; long value; } Item%d;\n\n"
            "static int process_%d(Item%d *item, int count, const char *prefix) {\n"
            "    int total = 0;\n"
            "    for (int k = 0; k < count; k++) {\n"
            "        if (k %% 3 == 0) total += item[k].id * 2;\n"
            "        else total += item[k].id;\n"
            "        switch (k %% 4) {\n"
            "            case 0: total += 1; break;\n"
            "            case 1: total -= 2; break;\n"
            "            default: break;\n"
            "        }\n"
            "    }\n"
            "    if (prefix != NULL) printf(\"%%s:%%d\\n\", prefix, total);\n"
            "    return total;\n"
            "}\n\n" % (i, i, i, i))
    return "".join(parts)


def median_run(cmd, stdin_bytes, repeats):
    times = []
    cpu_times = []
    rc = 0
    for _ in range(repeats):
        c0 = resource.getrusage(resource.RUSAGE_CHILDREN)
        t0 = time.perf_counter()
        r = subprocess.run(cmd, input=stdin_bytes, stdout=subprocess.DEVNULL,
                           stderr=subprocess.PIPE)
        times.append((time.perf_counter() - t0) * 1000.0)
        c1 = resource.getrusage(resource.RUSAGE_CHILDREN)
        cpu_times.append(((c1.ru_utime - c0.ru_utime) +
                          (c1.ru_stime - c0.ru_stime)) * 1000.0)
        rc = r.returncode
        if rc != 0:
            sys.stderr.write(r.stderr.decode(errors="replace")[-800:] + "\n")
            break
    return (statistics.median(times), min(times), rc,
            statistics.median(cpu_times))


def peak_rss_kb():
    # ru_maxrss is bytes on macOS and KiB on Linux
    v = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
    if sys.platform == "darwin":
        return v / 1024.0
    return float(v)


def file_size(path):
    return os.path.getsize(path) if os.path.isfile(path) else 0


def count_repo_sources():
    import glob
    pats = ["apps/*/src/*.cp", "apps/*/src/*.hp", "games/*/src/*.cp",
            "games/*/src/*.hp"]
    out = []
    for pat in pats:
        out.extend(glob.glob(os.path.join(ROOT, pat)))
    return sorted(set(out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repeats", type=int, default=11)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    ensure_built()

    corpus = make_corpus().encode()
    corpus_lines = corpus.count(b"\n")
    corpus_mb = len(corpus) / (1024.0 * 1024.0)
    tmpdir = tempfile.mkdtemp(prefix="cformat-bench-")
    corpus_path = os.path.join(tmpdir, "corpus.c")
    with open(corpus_path, "wb") as f:
        f.write(corpus)

    cform_med, cform_min, rc, cform_cpu = median_run([BIN, corpus_path], None,
                                                     args.repeats)
    if rc != 0:
        raise SystemExit("cformat failed on the benchmark corpus")
    formatted = subprocess.run([BIN, corpus_path], capture_output=True,
                               check=True)
    digest = hashlib.sha256(formatted.stdout).hexdigest()
    check = subprocess.run([BIN, "--check", "-"], input=formatted.stdout,
                           capture_output=True)
    idempotent = check.returncode == 0

    result = {
        "platform": sys.platform,
        "corpus_bytes": len(corpus),
        "corpus_lines": corpus_lines,
        "corpus_mb": round(corpus_mb, 3),
        "repeats": args.repeats,
        "cformat_median_ms": round(cform_med, 2),
        "cformat_min_ms": round(cform_min, 2),
        "cformat_cpu_ms": round(cform_cpu, 2),
        "cformat_mb_per_s": round(corpus_mb / (cform_med / 1000.0), 2),
        "cformat_lines_per_s": round(corpus_lines / (cform_med / 1000.0)),
        "cformat_binary_bytes": file_size(BIN),
        "output_sha256": digest,
        "idempotent": idempotent,
    }

    tiny = b"int main(void){return 0;}\n"
    start_med, start_min, _, start_cpu = median_run([BIN], tiny,
                                                    args.repeats)
    result["startup_median_ms"] = round(start_med, 2)
    result["startup_min_ms"] = round(start_min, 2)
    result["startup_cpu_ms"] = round(start_cpu, 2)

    cf = find_clang_format()
    if cf:
        cf_med, cf_min, cf_rc, cf_cpu = median_run(
            [cf, "--style=LLVM", "--assume-filename=corpus.c"], corpus,
            args.repeats)
        if cf_rc == 0:
            result["clang_format_path"] = cf
            result["clang_format_median_ms"] = round(cf_med, 2)
            result["clang_format_min_ms"] = round(cf_min, 2)
            result["clang_format_cpu_ms"] = round(cf_cpu, 2)
            result["ratio_cpu_cformat_over_clang_format"] = round(
                cform_cpu / max(cf_cpu, 0.01), 2)
            result["clang_format_mb_per_s"] = round(
                corpus_mb / (cf_med / 1000.0), 2)
            result["clang_format_binary_bytes"] = file_size(cf)
            result["ratio_cformat_over_clang_format"] = round(
                cform_med / cf_med, 2)

    # real repository sources: one process per file, total wall time
    sources = count_repo_sources()
    if sources:
        t0 = time.perf_counter()
        failures = 0
        for p in sources:
            data = open(p, "rb").read()
            rr = subprocess.run([BIN], input=data, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL)
            if rr.returncode != 0:
                failures += 1
        elapsed = (time.perf_counter() - t0) * 1000.0
        result["repo_files"] = len(sources)
        result["repo_files_ok"] = len(sources) - failures
        result["repo_total_ms"] = round(elapsed, 1)
        result["repo_files_per_s"] = round(len(sources) / (elapsed / 1000.0), 1)

    result["child_peak_rss_kb"] = round(peak_rss_kb(), 0)
    shutil.rmtree(tmpdir, ignore_errors=True)

    if args.json:
        print(json.dumps(result, indent=2))
        return
    print("cformat benchmark")
    print("  corpus: %.2f MB, %d lines, %d runs" %
          (corpus_mb, corpus_lines, args.repeats))
    print("  cformat   median %.2f ms  (min %.2f, cpu %.2f)  %.2f MB/s  %d lines/s" %
          (cform_med, cform_min, cform_cpu, result["cformat_mb_per_s"],
           result["cformat_lines_per_s"]))
    print("  startup   median %.2f ms  (min %.2f, cpu %.2f)  for a 1-line file" %
          (start_med, start_min, start_cpu))
    if "clang_format_median_ms" in result:
        print("  clang-format median %.2f ms  (min %.2f, cpu %.2f)  %.2f MB/s" %
              (result["clang_format_median_ms"],
               result["clang_format_min_ms"],
               result.get("clang_format_cpu_ms", 0.0),
               result["clang_format_mb_per_s"]))
        print("  cformat / clang-format wall: %.2fx  cpu: %.2fx" %
              (result["ratio_cformat_over_clang_format"],
               result.get("ratio_cpu_cformat_over_clang_format", 0.0)))
    if "repo_files" in result:
        print("  repo sources: %d/%d formatted in %.0f ms (%.0f files/s)" %
              (result["repo_files_ok"], result["repo_files"],
               result["repo_total_ms"], result["repo_files_per_s"]))
    print("  output sha256: %s  idempotent: %s" % (digest, idempotent))


if __name__ == "__main__":
    main()
