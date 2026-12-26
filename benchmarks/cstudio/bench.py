#!/usr/bin/env python3
"""Benchmarks for cstudio (C+ IDE).

Measures startup, outline/symbol extraction, syntax highlighting throughput,
project search, LSP round-trip and the built-in selftest on this machine.
Run from the repository root or from this folder:

    python3 benchmarks/cstudio/bench.py
"""
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cstudio"
BIN = PROJECT / "bin" / "cstudio"
SDK_BIN = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin"

ENV = dict(os.environ)
ENV["PATH"] = os.pathsep.join([str(SDK_BIN), ENV.get("PATH", "")])


def ensure_binary():
    if BIN.exists():
        return
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True, env=ENV)
    if res.returncode != 0:
        raise SystemExit("build failed:\n" + res.stdout + res.stderr)


def timed(cmd, repeat=7):
    samples = []
    last = None
    for _ in range(repeat):
        t0 = time.perf_counter()
        last = subprocess.run(cmd, capture_output=True, text=True, env=ENV)
        samples.append(time.perf_counter() - t0)
    return statistics.median(samples), last


def mb(seconds, nbytes):
    return (nbytes / 1_000_000.0) / seconds if seconds > 0 else 0.0


def main():
    ensure_binary()
    # pick the largest C+ source in the repository as the stress file
    cp_files = sorted(ROOT.rglob("*.cp"), key=lambda p: p.stat().st_size, reverse=True)
    big = cp_files[0]
    big_size = big.stat().st_size
    print(f"cstudio benchmark - binary {BIN}")
    print(f"stress file: {big.relative_to(ROOT)} ({big_size/1000:.1f} kB)\n")

    rows = []

    t, r = timed([str(BIN), "--version"], repeat=10)
    rows.append(("startup (--version)", t, "10 runs, median"))

    t, r = timed([str(BIN), "--outline", str(big)], repeat=7)
    sym_lines = len([l for l in r.stdout.splitlines() if l.strip()])
    rows.append((f"outline: {sym_lines} symbols from {big.name}", t, f"{sym_lines} symbols"))

    t, r = timed([str(BIN), "--highlight", str(big)], repeat=5)
    tokens = len(r.stdout.splitlines())
    rows.append((f"highlight: {tokens} tokens from {big.name}", t, f"{mb(t, big_size):.2f} MB/s, {tokens/t/1000:.0f}k tok/s"))

    sample = PROJECT / "samples" / "hello-cplus"
    t, r = timed([str(BIN), "--search", str(PROJECT), "greeter"], repeat=7)
    hits = len(r.stdout.splitlines())
    corpus = sum(p.stat().st_size for p in PROJECT.rglob("*") if p.is_file() and p.suffix in {".cp", ".hp", ".h", ".md", ".sh", ".json", ".py"})
    rows.append((f"project search ({hits} hits over {corpus//1024} kB)", t, f"{mb(t, corpus):.2f} MB/s"))

    t, r = timed([str(BIN), "--lsp-probe", str(sample / "src" / "greeter.cp")], repeat=3)
    rows.append(("LSP round-trip (initialize + symbols + hover + definition + diagnostics)", t, "spawns c+ check"))

    t, r = timed([str(BIN), "--selftest"], repeat=5)
    rows.append(("built-in selftest (13 unit checks incl. pty)", t, "PASS" if "SELFTEST PASS 13/13" in r.stdout else "FAIL"))

    print(f"{'benchmark':<74} {'median':>10}  note")
    print("-" * 110)
    for name, secs, note in rows:
        print(f"{name:<74} {secs*1000:8.2f} ms  {note}")

    # baseline: ripgrep project search on the same tree
    rg = shutil.which("rg")
    if rg:
        t_rg, _ = timed([rg, "-i", "-n", "greeter", str(PROJECT)], repeat=7)
        ratio = statistics.median([s for n, s, _ in rows if n.startswith("project search")]) / t_rg
        if ratio >= 1:
            verdict = f"cstudio search is {ratio:.2f}x slower"
        else:
            verdict = f"cstudio search is {1/ratio:.2f}x faster"
        print(f"\nbaseline rg -i -n greeter on the same tree: {t_rg*1000:.2f} ms ({verdict})")
    else:
        print("\nbaseline: ripgrep not installed, skipped")

    # diagnostic parse baseline: time c+ check alone vs cstudio --diagnostics
    tmp = Path(tempfile.mkdtemp(prefix="cstudio_bench_"))
    try:
        broken = tmp / "broken.cp"
        broken.write_text("int main(void) {\n    int x = ;\n    return missing;\n}\n")
        t_diag, _ = timed([str(BIN), "--diagnostics", str(broken)], repeat=3)
        t_cc, _ = timed(["c+", "check", str(broken)], repeat=3)
        print(f"diagnostics: cstudio --diagnostics {t_diag*1000:.2f} ms vs plain c+ check {t_cc*1000:.2f} ms "
              f"(parse overhead {(t_diag - t_cc)*1000:.2f} ms)")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
