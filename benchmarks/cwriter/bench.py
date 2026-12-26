#!/usr/bin/env python3
"""cwriter benchmark: import, export, layout, search and render throughput.

Run from anywhere:  python3 benchmarks/cwriter/bench.py
The script builds a large synthetic Markdown document in a temp dir, runs each
cwriter pipeline stage several times and prints the median wall time.
"""
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cwriter" / "bin" / "cwriter"
PANDOC = shutil.which("pandoc")


def ensure_bin():
    if not BIN.exists():
        subprocess.run(["bash", str(ROOT / "apps" / "cwriter" / "build.sh")], check=True,
                       stdout=subprocess.DEVNULL)


def make_doc(path: Path, paragraphs: int):
    out = ["# Benchmark Document", ""]
    for i in range(paragraphs):
        out.append(f"## Section {i}")
        out.append("")
        out.append(
            f"Paragraph {i} mixes **bold phrases**, *italic notes* and <u>underlined words</u> with plain "
            "running text so the importer and the layout engine both do real work. "
            "A desk editor has to wrap lines, paginate pages and keep every style run intact while it does."
        )
        out.append("")
        if i % 3 == 0:
            out.append("- bullet item one with a **bold** tail")
            out.append("- bullet item two with an *italic* tail")
            out.append("")
        if i % 5 == 0:
            out.append("| Name | Value | Note |")
            out.append("| --- | --- | --- |")
            out.append(f"| row {i} | {i * 7} | measured |")
            out.append("")
    path.write_text("\n".join(out))


def timed(cmd, runs=5, cwd=None):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, cwd=cwd)
        dt = time.perf_counter() - t0
        if r.returncode != 0:
            raise SystemExit(f"command failed: {' '.join(map(str, cmd))}\n{r.stderr.decode()}")
        times.append(dt)
    return statistics.median(times), times


def main():
    ensure_bin()
    tmp = Path(tempfile.mkdtemp(prefix="cwriter-bench-"))
    try:
        src = tmp / "bench.md"
        make_doc(src, 600)
        size = src.stat().st_size
        cwd_file = tmp / "bench.cwd"
        subprocess.run([str(BIN), "--convert", str(src), "--to", "cwd", "-o", str(cwd_file)], check=True,
                       stdout=subprocess.DEVNULL)
        cwd_size = cwd_file.stat().st_size
        layout = subprocess.run([str(BIN), "--layout", str(src)], capture_output=True, text=True, check=True).stdout
        pages = int(layout.splitlines()[0].split()[0].split("=")[1])
        lines = len(layout.splitlines()) - 1
        print(f"input: {size} bytes markdown -> {pages} pages, {lines} laid-out lines, {cwd_size} bytes cwd")
        results = {}

        def stage(name, cmd, runs=5):
            med, all_t = timed(cmd, runs)
            results[name] = med
            print(f"{name:28s} {med * 1000:8.2f} ms  (min {min(all_t) * 1000:.2f}, max {max(all_t) * 1000:.2f})")
            return med

        t_md2cwd = stage("markdown -> cwd", [str(BIN), "--convert", str(src), "--to", "cwd", "-o", str(cwd_file)])
        stage("cwd -> markdown", [str(BIN), "--convert", str(cwd_file), "--to", "md", "-o", str(tmp / "o.md")])
        t_md2html = stage("markdown -> html", [str(BIN), "--convert", str(src), "--to", "html", "-o", str(tmp / "o.html")])
        stage("markdown -> rtf", [str(BIN), "--convert", str(src), "--to", "rtf", "-o", str(tmp / "o.rtf")])
        t_layout = stage("layout (paginate)", [str(BIN), "--layout", str(src)])
        t_find = stage("find (replace all)", [str(BIN), "--replace", str(src), "layout", "pagination", "-o", str(tmp / "r.cwd")])
        t_render = stage("render page 1 -> png", [str(BIN), "--render", str(src), "--png", str(tmp / "p.png")], runs=3)
        stage("startup (--version)", [str(BIN), "--version"], runs=7)
        print(f"throughput: markdown import+parse {size / 1e6 / t_md2cwd:.1f} MB/s; "
              f"html export {size / 1e6 / t_md2html:.1f} MB/s; "
              f"layout {pages / t_layout:.0f} pages/s; "
              f"render {1000 / t_render:.1f} pages/s")
        if PANDOC:
            t_pandoc = stage("baseline: pandoc md->html", [PANDOC, "-f", "markdown", "-t", "html", str(src), "-o", str(tmp / "p.html")], runs=3)
            verdict = "faster" if t_md2html < t_pandoc else "slower"
            print(f"comparison: cwriter md->html is {verdict} than pandoc ({t_md2html * 1000:.2f} ms vs {t_pandoc * 1000:.2f} ms, "
                  f"ratio {t_md2html / t_pandoc:.2f}x)")
            results["pandoc_md2html"] = t_pandoc
        out = {
            "input_bytes": size,
            "cwd_bytes": cwd_size,
            "pages": pages,
            "laid_out_lines": lines,
            "times_ms": {k: round(v * 1000, 3) for k, v in results.items()},
        }
        print("BENCH_JSON " + json.dumps(out))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
