#!/usr/bin/env python3
"""Benchmark cshell-parser (C+) against the dash and bash syntax checkers.

Usage:
    python3 benchmarks/cshell-parser/bench.py [--runs 11] [--parses 25] [--write]

The benchmark builds a deterministic ~200 KB POSIX shell corpus (functions,
loops, case statements, pipelines, here-documents, parameter expansions) and
measures:

  * in-process lex + parse (``cshell-parser --bench N``, fastest of 3 runs),
  * cold-process ``cshell-parser --check corpus.sh`` (median),
  * cold-process ``cshell-parser --json corpus.sh`` (median, full AST emit),
  * ``dash -n corpus.sh`` (POSIX syntax check baseline, median),
  * ``bash -n corpus.sh`` (bash syntax check baseline, median).

``--write`` refreshes benchmarks/cshell-parser/results.md with the numbers from
this machine; nothing in results.md is hard-coded.
"""
import argparse
import os
import platform
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJECT = ROOT / "apps" / "cshell-parser"
BIN = PROJECT / "bin" / "cshell-parser"
RESULTS = HERE / "results.md"


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
    subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)


def make_corpus(repeats=220):
    """Deterministic POSIX shell corpus: one complex block repeated `repeats` times."""
    block = r'''
process_record() {
    # parse one record: $1=id $2=name $3=status
    local_id=$1
    local_name=${2:-unnamed}
    local_status=${3:-pending}
    case "$local_status" in
        ok|done)
            printf 'record %s (%s): ok\n' "$local_id" "$local_name"
            ;;
        fail*)
            echo "record $local_id failed: ${local_status#fail}" >&2
            failed=$((failed + 1))
            ;;
        *)
            echo "record $local_id skipped" >> "$logfile"
            ;;
    esac
    if [ $((local_id % 5)) -eq 0 ] && [ -n "$local_name" ]; then
        echo "checkpoint: $local_name"
    fi
} # end process_record

for item in alpha beta gamma delta epsilon; do
    count=$((count + 1))
    if [ "${#item}" -gt 4 ]; then
        echo "long: $item (${#item} chars)" | tr a-z A-Z | sed 's/$/!/'
    elif [ "$item" = "beta" ]; then
        echo "special: $item" > /dev/null 2>&1 || echo "fallback $item"
    else
        echo "short: $item"
    fi
done

while [ "$i" -lt 10 ]; do
    i=$((i + 1))
    process_record "$i" "user$i" "ok"
done

cat <<EOF
summary: $count records processed
total: $((count * 2 + 1)) checks
EOF

cat <<'RAW'
literal $count and $(not expanded)
RAW

for word in ${items:-a b c}; do
    case "$word" in
        a|b) echo "letter: $word" ;;
        *)   printf '%s\n' "$word" | wc -c ;;
    esac
done

{ echo grouped; echo commands; } | `echo tr` a-z A-Z

echo "$(printf '%s' "${count:-0}")" "${count:+-set}" "${unset:=default}" `date +%Y` > /dev/null
'''
    return "#!/bin/sh\n" + block * repeats + "exit 0\n"


def time_cmd(cmd, runs):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        times.append((time.perf_counter() - t0) * 1000.0)
    return times


def parse_kv(text):
    out = {}
    for line in text.strip().splitlines():
        if ": " in line:
            k, v = line.split(": ", 1)
            out[k] = v
    return out


def in_process_bench(corpus_path, parses):
    best = None
    raw = None
    for _ in range(3):
        p = subprocess.run([str(BIN), "--bench", str(parses), str(corpus_path)],
                           capture_output=True, text=True, check=True)
        kv = parse_kv(p.stdout)
        val = float(kv["per_parse_ms"])
        if best is None or val < best:
            best = val
            raw = kv
    return best, raw


def summarize(times):
    return {
        "min_ms": min(times),
        "median_ms": statistics.median(times),
        "mean_ms": statistics.mean(times),
        "n": len(times),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=11, help="cold-process runs per command")
    ap.add_argument("--parses", type=int, default=25, help="in-process parses per --bench run")
    ap.add_argument("--write", action="store_true", help="refresh results.md")
    args = ap.parse_args()

    ensure_binary()
    corpus = make_corpus()
    tmp = tempfile.NamedTemporaryFile("w", suffix=".sh", delete=False)
    tmp.write(corpus)
    tmp.close()
    cpath = Path(tmp.name)
    size = cpath.stat().st_size

    # sanity: dash accepts the corpus, so the comparison is on valid POSIX shell
    check = subprocess.run(["dash", "-n", str(cpath)], capture_output=True, text=True)
    if check.returncode != 0:
        print("corpus rejected by dash:", check.stderr, file=sys.stderr)
        os.unlink(cpath)
        sys.exit(1)
    check = subprocess.run([str(BIN), "--check", str(cpath)], capture_output=True, text=True)
    if check.returncode != 0:
        print("corpus rejected by cshell-parser:", check.stderr, file=sys.stderr)
        os.unlink(cpath)
        sys.exit(1)

    ip_ms, ip_raw = in_process_bench(cpath, args.parses)
    ip_mb_s = (size / 1048576.0) / (ip_ms / 1000.0)

    r_check = summarize(time_cmd([str(BIN), "--check", str(cpath)], args.runs))
    r_json = summarize(time_cmd([str(BIN), "--json", str(cpath)], args.runs))
    r_pretty = summarize(time_cmd([str(BIN), "--pretty", str(cpath)], args.runs))
    r_dash = summarize(time_cmd(["dash", "-n", str(cpath)], args.runs))
    r_bash = summarize(time_cmd(["bash", "-n", str(cpath)], args.runs))

    lines = []
    lines.append("## cshell-parser benchmark")
    lines.append("")
    lines.append(f"- Machine: {platform.system()} {platform.machine()}, {platform.processor() or 'arm64'}, "
                 f"macOS {platform.mac_ver()[0] or platform.release()}")
    lines.append(f"- Compiler: C+ 0.3.3-alpha (`--release`), binary `apps/cshell-parser/bin/cshell-parser`")
    lines.append(f"- Corpus: deterministic POSIX shell script, **{size:,} bytes** "
                 f"({size / 1024:.1f} KiB), {corpus.count(chr(10)):,} lines")
    lines.append(f"- In-process: `cshell-parser --bench {args.parses}` (best of 3 runs; "
                 f"{ip_raw['nodes']} AST nodes, {ip_raw['tokens']} tokens, depth {ip_raw['depth']})")
    lines.append(f"- Cold process: {args.runs} runs each, median reported")
    lines.append("")
    lines.append("| Measurement | Median | Min | Mean |")
    lines.append("| --- | ---: | ---: | ---: |")
    lines.append(f"| cshell-parser in-process lex+parse | **{ip_ms:.3f} ms** ({ip_mb_s:.1f} MB/s) | — | — |")
    lines.append(f"| cshell-parser `--check` (cold process) | **{r_check['median_ms']:.2f} ms** | "
                 f"{r_check['min_ms']:.2f} ms | {r_check['mean_ms']:.2f} ms |")
    lines.append(f"| cshell-parser `--pretty` (cold process) | **{r_pretty['median_ms']:.2f} ms** | "
                 f"{r_pretty['min_ms']:.2f} ms | {r_pretty['mean_ms']:.2f} ms |")
    lines.append(f"| cshell-parser `--json` (cold process) | **{r_json['median_ms']:.2f} ms** | "
                 f"{r_json['min_ms']:.2f} ms | {r_json['mean_ms']:.2f} ms |")
    lines.append(f"| dash `-n` (syntax check baseline, cold process) | **{r_dash['median_ms']:.2f} ms** | "
                 f"{r_dash['min_ms']:.2f} ms | {r_dash['mean_ms']:.2f} ms |")
    lines.append(f"| bash `-n` (syntax check baseline, cold process) | **{r_bash['median_ms']:.2f} ms** | "
                 f"{r_bash['min_ms']:.2f} ms | {r_bash['mean_ms']:.2f} ms |")
    lines.append("")
    d = r_dash["median_ms"] / r_check["median_ms"]
    b = r_bash["median_ms"] / r_check["median_ms"]
    d_verdict = f"{d:.2f}x faster than" if d >= 1 else f"{1 / d:.2f}x slower than"
    b_verdict = f"{b:.2f}x faster than" if b >= 1 else f"{1 / b:.2f}x slower than"
    lines.append(f"- Cold `--check` vs `dash -n`: cshell-parser is {d_verdict} dash "
                 f"({r_check['median_ms']:.2f} ms vs {r_dash['median_ms']:.2f} ms, same corpus).")
    lines.append(f"- Cold `--check` vs `bash -n`: cshell-parser is {b_verdict} bash "
                 f"({r_check['median_ms']:.2f} ms vs {r_bash['median_ms']:.2f} ms).")
    lines.append("- `--json` and `--pretty` include serialising the full AST (tokens + nodes in the "
                 "arena) or re-printing canonical shell, so they cost more than `--check`.")
    lines.append("- Baselines (`dash`, `bash`) only syntax-check; they do not build an AST, so the "
                 "comparison measures front-end overhead, not equivalent work.")
    lines.append("")
    out = "\n".join(lines)
    print(out)

    if args.write:
        header = ("# cshell-parser — measured results\n\n"
                  "Generated by `python3 benchmarks/cshell-parser/bench.py --write`.\n"
                  "Numbers are from a single run on the machine named below; re-run to refresh.\n\n")
        RESULTS.write_text(header + out)
        print(f"wrote {RESULTS}")
    os.unlink(cpath)


if __name__ == "__main__":
    main()
