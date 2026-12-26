#!/usr/bin/env python3
"""Benchmarks for theos-reader: size, startup, scroll layout, large-document
open/index/page/search, GUI start + idle RSS, and the Python baseline."""
import json
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "theos-reader"
BIN = PROJECT / "bin" / "theos-reader"
SAMPLE = PROJECT / "samples" / "sample.txt"
PY_BASE = ROOT / "benchmarks" / "compare" / "baselines" / "theos_reader_py.py"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def run(cmd, env=None):
    return subprocess.run(cmd, capture_output=True, text=True, env=env)


def timed(fn, runs=3):
    times = []
    out = ""
    for _ in range(runs):
        t0 = time.perf_counter()
        out = fn()
        times.append((time.perf_counter() - t0) * 1000.0)
    times.sort()
    return times[len(times) // 2], out


def make_big_book(path, chapters=250, paragraphs=60):
    words = "alpha beta gamma delta epsilon zeta theta iota kappa lambda reader book page chapter text layout".split()
    with open(path, "w") as f:
        f.write("# Benchmark Book\n\n")
        for ch in range(1, chapters + 1):
            f.write(f"## Chapter {ch}: Benchmark Section {ch}\n\n")
            for p in range(paragraphs):
                f.write(" ".join(words[(ch + p + k) % len(words)] for k in range(24)) + "\n\n")


def max_rss_bytes(cmd):
    r = subprocess.run(["/usr/bin/time", "-l", *cmd], capture_output=True, text=True)
    m = re.search(r"(\d+)\s+maximum resident set size", r.stderr)
    return int(m.group(1)) if m else None  # BSD time reports bytes


def window_present():
    if not WINID.exists():
        return False
    r = run([str(WINID), "theos-reader"])
    return r.returncode == 0 and bool(r.stdout.strip())


def main():
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)
    env = {"THEOS_STATE_DIR": tempfile.mkdtemp(prefix="theos-bench-state-"), "PATH": "/usr/bin:/bin:/usr/sbin:/sbin"}
    out = {"binary_bytes": BIN.stat().st_size}
    stats = run([str(BIN), str(SAMPLE), "--stats"], env=env).stdout
    for line in stats.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            if k in ("bytes", "lines", "chapters"):
                out["sample_" + k] = int(v)

    bench = run([str(BIN), str(SAMPLE), "--bench-scroll", "20000"], env=env).stdout.strip()
    out["bench_scroll_raw"] = bench
    m = re.search(r"avg_us=([\d.]+) p50_us=([\d.]+) p95_us=([\d.]+) max_us=([\d.]+) rows_per_sec=([\d.]+)", bench)
    if m:
        out["frame_avg_us"] = float(m.group(1))
        out["frame_p50_us"] = float(m.group(2))
        out["frame_p95_us"] = float(m.group(3))
        out["frame_max_us"] = float(m.group(4))
        out["rows_per_sec"] = float(m.group(5))

    # cold CLI stats on the sample (process start + mmap + 1.4k-line index)
    ms, _ = timed(lambda: run([str(BIN), str(SAMPLE), "--stats"], env=env).stdout, runs=5)
    out["sample_open_index_ms_median"] = round(ms, 2)

    # large document (generated book)
    tmpdir = tempfile.mkdtemp(prefix="theos-bench-docs-")
    big = Path(tmpdir) / "big-book.txt"
    make_big_book(big)
    out["big_bytes"] = big.stat().st_size
    big_stats = run([str(BIN), str(big), "--stats"], env=env).stdout
    for line in big_stats.splitlines():
        if line.startswith("lines="):
            out["big_lines"] = int(line.split("=", 1)[1])
        if line.startswith("chapters="):
            out["big_chapters"] = int(line.split("=", 1)[1])

    ms, pages_out = timed(lambda: run(
        [str(BIN), str(big), "--pages", "--page-size", "42", "--page-cols", "100"], env=env).stdout, runs=3)
    out["big_pages_ms_median"] = round(ms, 2)
    m = re.search(r"pages=(\d+) total_rows=(\d+)", pages_out)
    if m:
        out["big_pages"] = int(m.group(1))
        out["big_rows_wrapped"] = int(m.group(2))

    ms, page_out = timed(lambda: run(
        [str(BIN), str(big), "--page", "500", "--page-size", "42", "--page-cols", "100"], env=env).stdout, runs=5)
    out["big_page_jump_ms_median"] = round(ms, 2)
    out["big_page_jump_header"] = page_out.splitlines()[0] if page_out else ""

    ms, search_out = timed(lambda: run(
        [str(BIN), str(big), "--search", "reader book page"], env=env).stdout, runs=3)
    out["big_search_ms_median"] = round(ms, 2)
    m = re.search(r"matches=(\d+)", search_out)
    out["big_search_matches"] = int(m.group(1)) if m else 0

    out["big_stats_max_rss_bytes"] = max_rss_bytes([str(BIN), str(big), "--stats"]) if Path("/usr/bin/time").exists() else None

    # Python baseline: same sample layout loop + same large-book open/index
    if PY_BASE.exists():
        py = run(["python3", str(PY_BASE), str(SAMPLE), "--bench-scroll", "20000"])
        out["py_bench_temp_raw"] = py.stdout.strip()
        pm = re.search(r"avg_us=([\d.]+)", py.stdout)
        if pm:
            out["py_frame_avg_us"] = float(pm.group(1))
        if out.get("frame_avg_us") and pm:
            out["layout_speedup"] = round(out["py_frame_avg_us"] / out["frame_avg_us"], 2)
        pms, _ = timed(lambda: run(["python3", str(PY_BASE), str(big), "--stats"]).stdout, runs=3)
        out["py_big_open_index_ms_median"] = round(pms, 2)
        out["py_open_index_raw"] = _
        # C+ big --stats timing measured directly (median of 5)
        ms_c, _ = timed(lambda: run([str(BIN), str(big), "--stats"], env=env).stdout, runs=5)
        out["big_open_index_ms_median"] = round(ms_c, 2)
        out["big_open_speedup_vs_py"] = round(pms / ms_c, 2) if ms_c > 0 else None

    # GUI: cold start to first rendered frame (via the built-in BMP capture), idle RSS/CPU
    if sys.platform == "darwin":
        shot = Path(tmpdir) / "shot.bmp"
        t0 = time.perf_counter()
        r = run([str(BIN), str(SAMPLE), "--gui-shot", str(shot)], env=env)
        out["gui_first_frame_ms"] = round((time.perf_counter() - t0) * 1000.0, 1)
        out["gui_shot_ok"] = r.returncode == 0 and shot.exists()
        proc = subprocess.Popen([str(BIN), str(SAMPLE)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
        startup = None
        for _ in range(100):
            if window_present():
                startup = (time.perf_counter() - t0) * 1000.0
                break
            time.sleep(0.02)
        out["gui_window_seen_ms"] = round(startup, 1) if startup else None
        time.sleep(1.5)
        ps = run(["ps", "-o", "rss=,%cpu=", "-p", str(proc.pid)])
        parts = ps.stdout.split()
        if len(parts) >= 2:
            out["idle_rss_kb"] = int(parts[0])
            out["idle_cpu_percent"] = float(parts[1])
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        time.sleep(0.3)

    out["big_doc"] = str(big)
    print(json.dumps(out, indent=2))


if __name__ == "__main__":
    main()
