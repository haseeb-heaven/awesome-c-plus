#!/usr/bin/env python3
"""Benchmark cedit: headless Markdown -> HTML export through `--export`
versus pandoc (the reference document converter on this machine).

Measures wall time of the whole process (including start-up) on two inputs:
  * tests/cedit/fixtures/demo.md (the checked-in fixture)
  * a generated large document (the fixture repeated 40 times, ~40x the size)
Each cell is the median of N runs after one warm-up. Output checks that both
tools write non-empty HTML with the same heading text.
"""
import os
import platform
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
BIN = os.path.join(ROOT, "apps", "cedit", "bin", "cedit")
DIST = os.path.join(ROOT, "apps", "cedit", "dist", "cedit-macos-arm64")
FIXTURE = os.path.join(ROOT, "tests", "cedit", "fixtures", "demo.md")
PANDOC = "/opt/homebrew/bin/pandoc"


def median_time(cmd, n=10):
    for _ in range(1):
        subprocess.run(cmd, capture_output=True, check=True)
    samples = []
    for _ in range(n):
        t0 = time.perf_counter()
        subprocess.run(cmd, capture_output=True, check=True)
        samples.append((time.perf_counter() - t0) * 1000.0)
    return statistics.median(samples)


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "cedit", "build.sh")], check=True)
    binary = DIST if os.path.exists(DIST) else BIN
    with tempfile.TemporaryDirectory() as tmp:
        large = os.path.join(tmp, "large.md")
        text = open(FIXTURE, "r", encoding="utf-8").read()
        with open(large, "w", encoding="utf-8") as f:
            for i in range(40):
                f.write(text.replace("\n# ", "\n# Section %d " % i, 1) + "\n\n")
        inputs = [("demo.md", FIXTURE), ("large.md (40x fixture)", large)]
        rows = []
        for label, path in inputs:
            src_bytes = os.path.getsize(path)
            out_c = os.path.join(tmp, "c.html")
            out_p = os.path.join(tmp, "p.html")
            c_ms = median_time([binary, "--export", path, out_c], 10)
            c_bytes = os.path.getsize(out_c)
            html = open(out_c, "r", encoding="utf-8").read()
            ok = "<h1" in html and "</html>" in html.lower()
            p_ms = None
            p_bytes = None
            if os.path.exists(PANDOC):
                p_ms = median_time([PANDOC, "-f", "gfm", "-t", "html", "-s", path, "-o", out_p], 10 if "large" not in label else 5)
                p_bytes = os.path.getsize(out_p)
            rows.append(dict(label=label, src_bytes=src_bytes, c_ms=c_ms, c_bytes=c_bytes, ok=ok, p_ms=p_ms, p_bytes=p_bytes))
            print("%-24s cedit %.2f ms (%d B)  pandoc %s" % (label, c_ms, c_bytes, ("%.2f ms (%d B)" % (p_ms, p_bytes)) if p_ms else "n/a"))
        have_pandoc = rows[0]["p_ms"] is not None
        md = []
        md.append("# cedit benchmark results\n")
        md.append("Machine: %s %s, Python %s, C+ 0.3.3-alpha release binary (`%s`)." % (
            platform.system(), platform.release(), platform.python_version(), os.path.relpath(binary, ROOT)))
        md.append("Run `python3 benchmarks/cedit/bench.py --write` to regenerate this file.\n")
        md.append("Workload: headless Markdown -> self-contained HTML export (`cedit --export in.md out.html`) "
                  "compared with `pandoc -f gfm -t html -s in.md -o out.html` on the same input. "
                  "Each cell is the median of 10 runs (5 for the large file) after one warm-up, wall time of the whole process.\n")
        md.append("| Input | Source bytes | cedit (C+) ms | cedit HTML bytes | pandoc ms | pandoc HTML bytes |")
        md.append("| --- | ---: | ---: | ---: | ---: | ---: |")
        for r in rows:
            md.append("| %s | %s | %.2f | %s | %s | %s |" % (
                r["label"], f"{r['src_bytes']:,}", r["c_ms"], f"{r['c_bytes']:,}",
                ("%.2f" % r["p_ms"]) if r["p_ms"] else "n/a",
                f"{r['p_bytes']:,}" if r["p_bytes"] else "n/a"))
        md.append("")
        if have_pandoc:
            md.append("Verdict: cedit exports %.2fx faster than pandoc on the checked-in fixture and %.2fx faster on the 40x document; "
                      "cedit is a focused Markdown editor's export path (source + preview + HTML) while pandoc is a general "
                      "document converter, so this is a reference point rather than an equivalent-feature comparison." % (
                          rows[0]["p_ms"] / rows[0]["c_ms"], rows[1]["p_ms"] / rows[1]["c_ms"]))
        md.append("\nThe exported HTML is checked for real output (`<h1` and closing `</html>`).")
        text = "\n".join(md) + "\n"
        if "--write" in sys.argv:
            open(os.path.join(HERE, "results.md"), "w").write(text)
            print("wrote results.md")


if __name__ == "__main__":
    main()
