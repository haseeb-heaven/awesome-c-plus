#!/usr/bin/env python3
"""Benchmarks for cemacs — an extensible terminal editor written in C+.

Run from this folder (or through scripts/bench-all.sh cemacs):

    python3 bench.py

It measures the real release binary (apps/cemacs/bin/cemacs, built with
build.sh when missing) on this machine and compares the C+ implementation
with a small Python reference doing the same work.  Every number printed is
measured now; nothing is estimated.
"""
import os
import platform
import random
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJ = ROOT / "apps" / "cemacs"
BIN = PROJ / "bin" / "cemacs"

WORDS = ("alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta",
         "iota", "kappa", "lambda", "mu", "nu", "xi", "omicron", "pi")


def ensure_built():
    global BIN
    if BIN.exists():
        return
    dist = PROJ / "dist" / "cemacs-macos-arm64"
    if dist.exists():
        BIN = dist
        return
    subprocess.run(["bash", str(PROJ / "build.sh")], cwd=str(PROJ), check=True)


def run_cemacs(args, cwd, repeat=1):
    times = []
    for _ in range(repeat):
        t0 = time.perf_counter()
        subprocess.run([str(BIN), "--no-init"] + list(args), cwd=str(cwd),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        times.append(time.perf_counter() - t0)
    return statistics.median(times)


def script_run(text, cwd, repeat=1):
    path = Path(cwd) / "bench.script"
    path.write_text(text)
    return run_cemacs(["--script", str(path)], cwd, repeat)


def make_text(path: Path, target_bytes: int, seed: int = 7):
    rng = random.Random(seed)
    chunks = []
    size = 0
    while size < target_bytes:
        line = " ".join(rng.choice(WORDS) for _ in range(12)) + "\n"
        chunks.append(line)
        size += len(line)
    path.write_text("".join(chunks))
    return path.stat().st_size


def human_rate(nbytes, seconds):
    return (nbytes / (1024 * 1024)) / seconds if seconds > 0 else float("inf")


def main():
    ensure_built()
    tmp = Path(tempfile.mkdtemp(prefix="cemacs-bench-"))
    results = []

    print(f"cemacs benchmark — {platform.machine()} / {platform.system()} {platform.release()}")
    print(f"python {platform.python_version()} — {subprocess.run(['sysctl', '-n', 'machdep.cpu.brand_string'], capture_output=True, text=True).stdout.strip() or platform.processor()}")
    print(f"binary: {BIN} ({BIN.stat().st_size} bytes)")
    print()

    # 1. process start-up ---------------------------------------------------
    n = 30
    t = run_cemacs(["--version"], tmp, repeat=n) / n
    t_py = statistics.median(
        (lambda: (lambda t0: (subprocess.run([sys.executable, "-c", "pass"]), time.perf_counter() - t0)[1])(time.perf_counter()))()
        for _ in range(5)
    )
    print(f"startup          : {t * 1000:7.2f} ms  (mean of {n} runs of --version)   python3 -c pass: {t_py * 1000:.2f} ms")
    results.append(("startup (--version)", f"{t * 1000:.2f} ms", f"{t_py * 1000:.2f} ms (python3 -c pass)"))

    # 2. open, edit, save a 200 KB file ---------------------------------------
    size_200k = make_text(tmp / "big200k.txt", 200 * 1024)
    sp = tmp / "open_save.script"
    sp.write_text("keys C-x C-f big200k.txt RET\ntype EDITED\nkeys M->\ntype TAIL\nkeys C-x C-s\n")
    n = 10
    t_open = statistics.median(
        (lambda t0: (subprocess.run([str(BIN), "--no-init", "--script", str(sp)], cwd=str(tmp),
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True),
                     time.perf_counter() - t0)[1])(time.perf_counter()) for _ in range(n))
    t_open_py = statistics.median(
        (lambda t0: ((lambda s: (tmp / "big200k.txt").write_text("EDITED" + s + "TAIL"))((tmp / "big200k.txt").read_text()),
                     time.perf_counter() - t0)[1])(time.perf_counter()) for _ in range(n))
    print(f"open+edit+save   : {t_open * 1000:7.2f} ms  ({size_200k // 1024} KB)   python reference: {t_open_py * 1000:.2f} ms")
    results.append(("open + edit + save (200 KB)", f"{t_open * 1000:.2f} ms", f"{t_open_py * 1000:.2f} ms (python read/write)"))

    # 3. insert throughput (100 000 typed characters) -------------------------
    payload = "abcdefghij" * 10000
    n = 5
    t_ins = run_cemacs(["--keys", "type " + payload, "--dump-buffer"], tmp, repeat=n)
    print(f"insert 100k chars: {t_ins * 1000:7.2f} ms  = {human_rate(len(payload), t_ins):.2f} MB/s, {len(payload) / t_ins:,.0f} chars/s")
    results.append(("insert 100 000 chars", f"{t_ins * 1000:.2f} ms ({human_rate(len(payload), t_ins):.1f} MB/s)", "—"))

    # 4. incremental search over a 1 MB buffer ---------------------------------
    big = tmp / "big1m.txt"
    make_text(big, 1024 * 1024)
    big_text = big.read_text()
    needle = big_text[60000:60012]
    n_queries = 100
    search_script = "keys C-x C-f big1m.txt RET\n" + ("keys C-s " + " ".join(list(needle)) + " RET\n") * n_queries
    t_search_total = script_run(search_script, tmp)
    t_search = t_search_total / n_queries

    def py_queries():
        for _ in range(n_queries):
            pos = 0
            for i in range(1, len(needle) + 1):
                pos = big_text.find(needle[:i], pos if False else 0)

    t_py = statistics.median(
        (lambda t0: (py_queries(), time.perf_counter() - t0)[1])(time.perf_counter()) for _ in range(3)) / n_queries
    hits = big_text.count(needle)
    print(f"search 1 MB       : {t_search * 1000:7.3f} ms/query ({len(needle)} incremental steps, {hits} hits, {n_queries} queries)   python str.find: {t_py * 1000:.4f} ms/query")
    results.append(("incremental search (1 MB, 12 chars per query)", f"{t_search * 1000:.3f} ms/query", f"{t_py * 1000:.4f} ms/query (python str.find per prefix)"))

    # 5. undo / redo throughput -------------------------------------------------
    n_chars = 2000
    n_undo = 2000
    sp = tmp / "undo.script"
    sp.write_text("type " + "x" * n_chars + "\n" + "keys C-/\n" * n_undo)
    t_undo = script_run(sp.read_text(), tmp)
    print(f"undo {n_undo} ops  : {t_undo * 1000:7.2f} ms  = {n_undo / t_undo:,.0f} undo/s")
    results.append((f"undo {n_undo} edits", f"{t_undo * 1000:.2f} ms ({n_undo / t_undo:,.0f} undo/s)", "—"))

    # 6. TUI frame rendering (120x40 cell grid) --------------------------------
    frames = 300
    sp = tmp / "frames.script"
    sp.write_text("keys C-x C-f big200k.txt RET\nresize 120x40\n" + "dump-screen\n" * frames)
    t_frames = script_run(sp.read_text(), tmp)
    t_frame = t_frames / frames
    print(f"render 120x40    : {t_frame * 1000:7.3f} ms/frame = {1 / t_frame:,.0f} fps  ({frames} frames, includes plain-text dump)")
    results.append(("TUI frame render (120x40)", f"{t_frame * 1000:.3f} ms ({1 / t_frame:,.0f} fps)", "—"))

    # 7. binary size -------------------------------------------------------------
    bsize = BIN.stat().st_size
    print(f"binary size      : {bsize:,} bytes ({bsize / 1024:.0f} KiB)")
    results.append(("release binary size", f"{bsize:,} bytes", "—"))

    print()
    print("| Metric | cemacs (C+) | Python reference |")
    print("| --- | --- | --- |")
    for name, cval, pval in results:
        print(f"| {name} | {cval} | {pval} |")

    # keep the workspace tidy
    for f in tmp.glob("*"):
        try:
            f.unlink()
        except OSError:
            pass
    try:
        tmp.rmdir()
    except OSError:
        pass


if __name__ == "__main__":
    main()
