#!/usr/bin/env python3
"""Comparison harness for apps-desktop + games-3d.

Measures the C+ release binary against a runnable baseline of the original
stack for every project and writes benchmarks/compare/rows-desktop-games.json.
Every number is measured on this machine; entries that are documented
reference numbers (not measured) are marked in `notes`.

Timing method:
  * compute workloads use CPU time (user+sys from /usr/bin/time -l) per work
    unit, median of N runs, because the shared Mac was under heavy load from
    other threads during measurement (see notes in benchmarks/compare/*.md);
  * latency workloads (cold CLI query, GUI cold start) use wall-clock medians;
  * RSS is the maximum resident set size reported by /usr/bin/time -l for
    headless runs, or ps RSS after settling for GUI apps.

Usage:
  python3 benchmarks/compare/measure.py              # measure everything
  python3 benchmarks/compare/measure.py smoo doom    # only matching project keys
"""
import json
import os
import re
import resource
import select
import statistics
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BASELINES = HERE / "baselines"
OUT = HERE / "rows-desktop-games.json"

CWD = ROOT
ENV = dict(os.environ)

SDK = Path.home() / ".capy" / "work" / "cplus-sdk" / "bin"
if SDK.exists():
    ENV["PATH"] = f"{SDK}:{ENV.get('PATH', '')}"

NODE = "/opt/homebrew/bin/node"
SYS_PY = "/usr/bin/python3"

PASTE = dict(stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=CWD, env=ENV)

TIME_RE = re.compile(r"([\d.]+)[ \t]+real[ \t]+([\d.]+)[ \t]+user[ \t]+([\d.]+)[ \t]+sys")
RSS_RE = re.compile(r"(\d+)\s+maximum resident set size")


def log(msg):
    print(msg, file=sys.stderr, flush=True)


def median(xs):
    xs = [x for x in xs if x is not None]
    return statistics.median(xs) if xs else None


def run_cmd(cmd, timeout=900):
    return subprocess.run(cmd, timeout=timeout, **PASTE)


def parse_json_last(out):
    for line in reversed(out.strip().splitlines()):
        line = line.strip()
        if line.startswith("{"):
            return json.loads(line)
    raise ValueError(f"no JSON line in output: {out[:200]}")


def parse_last_json_any(out):
    for line in reversed(out.strip().splitlines()):
        line = line.strip()
        if line.startswith("{"):
            try:
                return json.loads(line)
            except json.JSONDecodeError:
                continue
    raise ValueError(f"no JSON line in output: {out[:200]}")


def _children_cpu_ms():
    r = resource.getrusage(resource.RUSAGE_CHILDREN)
    return (r.ru_utime + r.ru_stime) * 1000.0


def measure_runs(cmd, runs=3, warmup=1, timeout=900):
    """Run cmd `warmup + runs` times.

    CPU time comes from getrusage(RUSAGE_CHILDREN) deltas (microsecond
    precision, immune to scheduler contention); wall time from perf_counter;
    max RSS from one separate /usr/bin/time -l run.
    """
    cpus, walls, out = [], [], ""
    for i in range(runs + warmup):
        before = _children_cpu_ms()
        t0 = time.perf_counter()
        r = run_cmd(cmd, timeout=timeout)
        wall = (time.perf_counter() - t0) * 1000.0
        cpu = _children_cpu_ms() - before
        if r.returncode != 0:
            raise RuntimeError(f"command failed ({r.returncode}): {' '.join(cmd)}\n{r.stdout}\n{r.stderr}")
        out = r.stdout
        if i >= warmup:
            cpus.append(cpu)
            walls.append(wall)
    r = subprocess.run(["/usr/bin/time", "-l"] + cmd, timeout=timeout, **PASTE)
    m = RSS_RE.search(r.stderr)
    rss_kb = int(m.group(1)) // 1024 if m else None
    return {"cpu_ms": median(cpus), "wall_ms": median(walls), "rss_kb": rss_kb,
            "cpu_runs": cpus, "wall_runs": walls, "stdout": out}


def wall_median(cmd, runs=5, warmup=1, timeout=900):
    times, out = [], ""
    for i in range(runs + warmup):
        t0 = time.perf_counter()
        r = run_cmd(cmd, timeout=timeout)
        dt = (time.perf_counter() - t0) * 1000.0
        if r.returncode != 0:
            raise RuntimeError(f"command failed: {' '.join(cmd)}\n{r.stdout}\n{r.stderr}")
        out = r.stdout
        if i >= warmup:
            times.append(dt)
    return median(times), times, out


def ps_rss_kb(pid):
    r = subprocess.run(["ps", "-o", "rss=", "-p", str(pid)], capture_output=True, text=True)
    try:
        return int(r.stdout.strip().split()[0])
    except (ValueError, IndexError):
        return None


def stop(proc):
    try:
        proc.terminate()
        proc.wait(timeout=5)
    except Exception:
        try:
            proc.kill()
        except Exception:
            pass


def app_registered(pid):
    r = subprocess.run(["lsappinfo", "list"], capture_output=True, text=True)
    return f"pid = {pid} " in r.stdout


def gui_startup(cmd, settle=2.5, runs=3, timeout=20.0):
    """Launch a GUI app and time launch -> registered as a foreground app."""
    times, rss = [], []
    for _ in range(runs):
        p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=CWD, env=ENV)
        t0 = time.perf_counter()
        seen = False
        while time.perf_counter() - t0 < timeout:
            if app_registered(p.pid):
                seen = True
                break
            time.sleep(0.01)
        dt = (time.perf_counter() - t0) * 1000.0
        if seen:
            time.sleep(settle)
            rss.append(ps_rss_kb(p.pid))
            times.append(dt)
        stop(p)
        time.sleep(0.4)
    return {"startup_ms": median(times), "startup_runs": times, "rss_kb": median(rss)}


def webcontent_pids():
    r = subprocess.run(["ps", "-Ao", "pid=,comm="], capture_output=True, text=True)
    pids = set()
    for line in r.stdout.splitlines():
        parts = line.split(None, 1)
        if len(parts) == 2 and "WebContent" in parts[1]:
            pids.add(int(parts[0]))
    return pids


def webcontent_rss_since(before):
    r = subprocess.run(["ps", "-Ao", "pid=,rss=,comm="], capture_output=True, text=True)
    total = 0
    for line in r.stdout.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and "WebContent" in parts[2] and int(parts[0]) not in before:
            total += int(parts[1])
    return total


def ready_startup(cmd, settle=2.5, runs=3, timeout=20.0, ready_file=None, extra_rss=None):
    """Launch a baseline that prints a READY line (or writes ready_file), time spawn -> READY."""
    times, rss, rss_total = [], [], []
    for _ in range(runs):
        if ready_file:
            try:
                os.unlink(ready_file)
            except OSError:
                pass
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, cwd=CWD, env=ENV)
        t0 = time.perf_counter()
        ready = False
        while time.perf_counter() - t0 < timeout:
            if ready_file:
                if os.path.exists(ready_file):
                    ready = True
                    break
            else:
                rlist, _, _ = select.select([p.stdout], [], [], 0.01)
                if rlist:
                    line = p.stdout.readline()
                    if line.startswith("READY"):
                        ready = True
                        break
        dt = (time.perf_counter() - t0) * 1000.0
        if ready:
            time.sleep(settle)
            rss.append(ps_rss_kb(p.pid))
            extra = extra_rss() if extra_rss else 0
            rss_total.append((ps_rss_kb(p.pid) or 0) + (extra or 0))
            times.append(dt)
        stop(p)
        time.sleep(0.4)
    return {"startup_ms": median(times), "startup_runs": times,
            "rss_kb": median(rss), "rss_tree_kb": median(rss_total)}


def du_bytes(path):
    r = subprocess.run(["du", "-sk", str(path)], capture_output=True, text=True)
    if r.returncode != 0 or not r.stdout.strip():
        return 0
    return int(r.stdout.split()[0]) * 1024


def file_bytes(path):
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


# ---- baseline stack footprints (measured on this machine) -----------------
def python_footprint():
    framework = "/Library/Developer/CommandLineTools/Library/Frameworks/Python3.framework"
    parts = {
        "python3 binary": file_bytes("/usr/bin/python3"),
        "Python3.framework (libpython + stdlib)": du_bytes(framework),
        "Tcl.framework": du_bytes("/System/Library/Frameworks/Tcl.framework"),
        "Tk.framework": du_bytes("/System/Library/Frameworks/Tk.framework"),
    }
    return sum(parts.values()), parts


def node_footprint(extra_src=None):
    binp = str(Path(NODE).resolve())
    libnode = "/opt/homebrew/Cellar/node/26.15.1_2/lib/libnode.147.dylib"
    parts = {
        "node binary": file_bytes(binp),
        "libnode.147.dylib": file_bytes(libnode),
    }
    if extra_src:
        parts[f"baseline source ({Path(extra_src).name})"] = file_bytes(extra_src)
    return sum(parts.values()), parts


def webkit_footprint(swift_bin):
    cryptex = "/System/Volumes/Preboot/Cryptexes/OS/System/Library/Frameworks"
    parts = {
        "Swift baseline binary": file_bytes(swift_bin),
        "WebKit.framework (system)": du_bytes(f"{cryptex}/WebKit.framework"),
        "JavaScriptCore.framework (system)": du_bytes(f"{cryptex}/JavaScriptCore.framework"),
    }
    return sum(parts.values()), parts


def spotlight_footprint():
    parts = {
        "mdfind binary": file_bytes("/usr/bin/mdfind"),
        "Spotlight.app": du_bytes("/System/Library/CoreServices/Spotlight.app"),
    }
    return sum(parts.values()), parts


def make_row(project, workload, cplus_time_ms, baseline_name, baseline_time_ms,
             cplus_rss_kb, baseline_rss_kb, cplus_bin_bytes, baseline_footprint_bytes,
             baseline_footprint_note, notes, extra=None):
    speedup = None
    if cplus_time_ms and baseline_time_ms:
        speedup = round(baseline_time_ms / cplus_time_ms, 3)
    size_ratio = round(baseline_footprint_bytes / cplus_bin_bytes, 1) if cplus_bin_bytes else None
    row = {
        "project": project,
        "workload": workload,
        "cplus_time_ms": round(cplus_time_ms, 5) if cplus_time_ms is not None else None,
        "baseline_name": baseline_name,
        "baseline_time_ms": round(baseline_time_ms, 5) if baseline_time_ms is not None else None,
        "speedup": speedup,
        "cplus_rss_kb": int(cplus_rss_kb) if cplus_rss_kb is not None else None,
        "baseline_rss_kb": int(baseline_rss_kb) if baseline_rss_kb is not None else None,
        "cplus_bin_bytes": cplus_bin_bytes,
        "baseline_footprint_bytes": baseline_footprint_bytes,
        "baseline_footprint_note": baseline_footprint_note,
        "size_ratio": size_ratio,
        "disk_usage_cplus_bytes": cplus_bin_bytes,
        "disk_usage_baseline_bytes": baseline_footprint_bytes,
        "disk_usage_ratio": size_ratio,
        "notes": notes,
    }
    if extra:
        row.update(extra)
    return row


# ---- apps-desktop ---------------------------------------------------------
def measure_smoo():
    proj = "smoo"
    binp = ROOT / "apps-desktop" / "smoo" / "bin" / "smoo"
    sample = ROOT / "apps-desktop" / "smoo" / "samples" / "welcome.txt"
    big = Path("/tmp/smoo_compare_150k.txt")
    text = sample.read_text()
    big.write_text((text * (150 * 1024 // max(1, len(text)) + 1))[:150 * 1024])

    log("[smoo] C+ GUI startup / idle RSS ...")
    gui = gui_startup([str(binp), str(big)], settle=2.5, runs=5)
    st = measure_runs([str(binp), "--selftest"], runs=5)
    cplus_selftest_ms = st["cpu_ms"]

    log("[smoo] Tkinter baseline ...")
    tk_gui = ready_startup([SYS_PY, str(BASELINES / "smoo_tk.py"), str(big)], settle=2.5, runs=5)
    tke = measure_runs([SYS_PY, str(BASELINES / "smoo_tk.py"), "--edit-bench", str(big)], runs=3)

    py_fp, py_parts = python_footprint()
    note = (
        f"Wall-clock GUI startup on a loaded shared machine: C+ {gui['startup_ms']:.0f} ms vs Tk "
        f"{tk_gui['startup_ms']:.0f} ms; detection: C+ launch->registered foreground app (LaunchServices), "
        "Tk baseline prints READY after constructing/populating its Text widget (Tk cannot enter mainloop "
        "in this non-interactive session). "
        f"Edit workload (CPU time): C+ --selftest (150 KB piece-table insert/delete/undo/save) "
        f"{cplus_selftest_ms:.2f} ms vs Tk Text edit workload {tke['cpu_ms']:.2f} ms (not identical operations). "
        "Electron reference (~100+ MB idle) from the roadmap is not measured."
    )
    return make_row(
        proj,
        "Open a 150 KB text file; cold GUI start (launch -> window ready) and idle RSS after 2.5 s",
        gui["startup_ms"], "Python 3.9 + Tkinter text editor", tk_gui["startup_ms"],
        gui["rss_kb"], tk_gui["rss_kb"], file_bytes(binp), py_fp,
        "python3 binary 0.2 MB + Python3.framework (libpython + stdlib) 21.2 MB + Tcl/Tk 2.8 MB = ~24 MB",
        note,
        extra={
            "time_metric": "wall-clock GUI startup ms",
            "cplus_selftest_cpu_ms": round(cplus_selftest_ms, 2),
            "baseline_edit_cpu_ms": round(tke["cpu_ms"], 2),
            "cplus_selftest_wall_ms": round(st["wall_ms"], 2),
            "baseline_footprint_parts": py_parts,
        },
    )


def measure_red_browser():
    proj = "red-browser"
    binp = ROOT / "apps-desktop" / "red-browser" / "bin" / "red-browser"
    home = (ROOT / "apps-desktop" / "red-browser" / "samples" / "home.html").as_uri()
    log("[red-browser] C+ GUI startup / idle RSS ...")
    gui = gui_startup([str(binp), home], settle=5.0, runs=5)
    st = measure_runs([str(binp), "--selftest"], runs=5)

    swift = BASELINES / "bin" / "red_browser_wk"
    log("[red-browser] Swift WKWebView baseline ...")
    before_wc = webcontent_pids()
    sw = ready_startup([str(swift), home], settle=5.0, runs=5, ready_file="/tmp/red_browser_wk_ready",
                       extra_rss=lambda: webcontent_rss_since(before_wc))
    wk_fp, wk_parts = webkit_footprint(swift)
    note = (
        f"Wall-clock GUI startup on a loaded shared machine: C+ {gui['startup_ms']:.0f} ms vs Swift "
        f"WKWebView {sw['startup_ms']:.0f} ms (C+ via LaunchServices; Swift via READY file once its window is "
        "created and the page load is issued). C+ red-browser is an SDL3 window with an embedded start page "
        "and a plain-text page view (no HTML/CSS engine); the Swift + WKWebView baseline is a real WebKit "
        "browser engine, so this is not a like-for-like rendering comparison. WKWebView idle RSS includes the "
        "WebContent XPC helper (app + new WebContent processes). Documented roadmap Electron reference: "
        "2.97 MB download / ~30 MB idle RAM - reference only, Electron was not run here."
    )
    return make_row(
        proj,
        "Open local home.html; cold GUI start (launch -> window ready), idle RSS after 5 s",
        gui["startup_ms"], "Swift 6.4 AppKit + WKWebView (WebKit) app", sw["startup_ms"],
        gui["rss_kb"], sw["rss_tree_kb"], file_bytes(binp), wk_fp,
        "Swift binary 61 KB + system WebKit.framework 4.2 MB + JavaScriptCore 0.2 MB (~4.5 MB; macOS-bundled)",
        note,
        extra={
            "time_metric": "wall-clock GUI startup ms",
            "cplus_selftest_cpu_ms": round(st["cpu_ms"], 2),
            "baseline_rss_app_kb": sw["rss_kb"],
            "baseline_rss_tree_kb": sw["rss_tree_kb"],
            "electron_reference": {"download_bytes": 2970000, "idle_rss_kb": 30000, "measured": False},
            "baseline_footprint_parts": wk_parts,
        },
    )


def measure_macos_launcher():
    proj = "macos-launcher"
    binp = ROOT / "apps-desktop" / "macos-launcher" / "bin" / "macos-launcher"
    log("[macos-launcher] C+ CLI query + mdfind baseline ...")
    q_ms, _, _ = wall_median([str(binp), "--query", "chr", "--limit", "10"], runs=7)
    q_rss = measure_runs([str(binp), "--query", "chr", "--limit", "10"], runs=1, warmup=0)["rss_kb"]
    gui = gui_startup([str(binp), "--show", "chr"], settle=1.5, runs=2)

    md_cmd = ["mdfind",
              "kMDItemContentType == 'com.apple.application-bundle' && "
              "(kMDItemDisplayName == '*chr*'c || kMDItemFSName == '*chr*'c)"]
    md_ms, _, md_out = wall_median(md_cmd, runs=7, warmup=2)
    md_hits = len([l for l in md_out.splitlines() if l.strip()])
    md_rss = measure_runs(md_cmd, runs=1, warmup=0)["rss_kb"]
    sp_fp, sp_parts = spotlight_footprint()
    mds_r = subprocess.run(["pgrep", "-x", "mds"], capture_output=True, text=True)
    mds_rss = ps_rss_kb(int(mds_r.stdout.strip().splitlines()[0])) if mds_r.stdout.strip() else None

    note = (
        f"Baseline is macOS Spotlight's mdfind CLI with an equivalent application-name query "
        f"({md_hits} hits); both timings are wall-clock cold process start + query (medians on a loaded "
        f"machine). C+ GUI cold start (launch -> registered app): {gui['startup_ms']:.0f} ms, idle RSS "
        f"{gui['rss_kb']} KB." + (f" Spotlight index server (mds) RSS {mds_rss} KB." if mds_rss else "")
    )
    return make_row(
        proj,
        "Cold CLI query for 'chr' across installed applications (process start + scan + rank)",
        q_ms, "macOS Spotlight (mdfind CLI)", md_ms,
        q_rss, md_rss, file_bytes(binp), sp_fp,
        "mdfind binary 0.2 MB + Spotlight.app 2.0 MB = ~2.2 MB (system-bundled)",
        note,
        extra={
            "time_metric": "wall-clock cold CLI query ms",
            "cplus_gui_startup_ms": round(gui["startup_ms"], 1),
            "cplus_gui_idle_rss_kb": gui["rss_kb"],
            "mdfind_hits": md_hits,
            "mds_rss_kb": mds_rss,
            "baseline_footprint_parts": sp_parts,
        },
    )


def measure_theos_reader():
    proj = "theos-reader"
    binp = ROOT / "apps-desktop" / "theos-reader" / "bin" / "theos-reader"
    sample = ROOT / "apps-desktop" / "theos-reader" / "samples" / "sample.txt"
    N_C, N_PY = 20000, 20000

    log("[theos-reader] C+ frame layout + Python baseline ...")
    cr = measure_runs([str(binp), str(sample), "--bench-scroll", str(N_C)], runs=3)
    c_ms_per_frame = cr["cpu_ms"] / N_C
    c_printed_us = [float(re.search(r"avg_us=([\d.]+)", cr["stdout"]).group(1))]

    pyr = measure_runs([SYS_PY, str(BASELINES / "theos_reader_py.py"), str(sample),
                        "--bench-scroll", str(N_PY)], runs=3)
    py_ms_per_frame = pyr["cpu_ms"] / N_PY

    c_stats, _, _ = wall_median([str(binp), str(sample), "--stats"], runs=5)
    py_stats, _, _ = wall_median([SYS_PY, str(BASELINES / "theos_reader_py.py"), str(sample), "--stats"], runs=5)

    gui = gui_startup([str(binp), str(sample)], settle=1.5, runs=2)
    tk_gui = ready_startup([SYS_PY, str(BASELINES / "theos_reader_py.py"), str(sample)], settle=1.5, runs=2)

    py_fp, py_parts = python_footprint()
    note = (
        f"Compute time is CPU time per 42-row frame: C+ {c_ms_per_frame * 1000:.3f} us/frame (20,000 frames), "
        f"pure-Python baseline {py_ms_per_frame * 1000:.2f} us/frame (20,000 frames). C+ internal wall clock for the same run: {c_printed_us[0]:.3f} us/frame. "
        f"Cold CLI --stats (wall, start+open+index): C+ {c_stats:.2f} ms vs Python {py_stats:.2f} ms. "
        f"GUI startup: C+ {gui['startup_ms']:.0f} ms vs Tk reader {tk_gui['startup_ms']:.0f} ms (Tk headless READY)."
    )
    return make_row(
        proj,
        "Layout 42 visible rows per frame over a 224 KB / 1,439-line text file (CPU ms per frame)",
        c_ms_per_frame, "Python 3.9 line-index + 42-row layout baseline", py_ms_per_frame,
        cr["rss_kb"], pyr["rss_kb"], file_bytes(binp), py_fp,
        "python3 binary 0.2 MB + Python3.framework (libpython + stdlib) 21.2 MB + Tcl/Tk 2.8 MB = ~24 MB",
        note,
        extra={
            "time_metric": "CPU ms per frame (user+sys / frames, median of 3)",
            "cplus_cold_stats_ms": round(c_stats, 2),
            "baseline_cold_stats_ms": round(py_stats, 2),
            "cplus_gui_startup_ms": round(gui["startup_ms"], 1),
            "baseline_gui_startup_ms": round(tk_gui["startup_ms"], 1),
            "baseline_footprint_parts": py_parts,
        },
    )


def measure_sewing_pattern():
    proj = "sewing-pattern"
    binp = ROOT / "apps-desktop" / "sewing-pattern" / "bin" / "sewing-pattern"
    N_C, N_PY = 20000, 500
    log("[sewing-pattern] C+ solver + Python cloth baseline ...")
    cr = measure_runs([str(binp), "--bench", str(N_C)], runs=3)
    c_ms_per_step = cr["cpu_ms"] / N_C
    pyr = measure_runs([SYS_PY, str(BASELINES / "sewing_cloth_py.py"), "--bench", str(N_PY)], runs=3)
    py_ms_per_step = pyr["cpu_ms"] / N_PY

    py_fp, py_parts = python_footprint()
    note = (
        f"Same 24x16 mesh (384 particles, 1,418 constraints, 8 Gauss-Seidel iterations, 1/60 s step). "
        f"Compute time is CPU time per step: C+ --bench 20000 = {c_ms_per_step * 1000:.1f} us/step "
        f"({1.0 / c_ms_per_step * 1000:.0f} steps/s); pure-Python baseline ran {N_PY} steps "
        f"= {py_ms_per_step * 1000:,.0f} us/step ({1.0 / py_ms_per_step * 1000:,.1f} steps/s)."
    )
    return make_row(
        proj,
        "One cloth solver step: 384 particles, 1,418 constraints, 8 iterations",
        c_ms_per_step, "Pure-Python 3.15 cloth solver (same algorithm)", py_ms_per_step,
        cr["rss_kb"], pyr["rss_kb"], file_bytes(binp), py_fp,
        "python3 binary 0.2 MB + Python3.framework (libpython + stdlib) 21.2 MB + Tcl/Tk 2.8 MB = ~24 MB",
        note,
        extra={
            "time_metric": "CPU ms per step (user+sys / steps, median of 3)",
            "cplus_steps_per_sec": round(1000.0 / c_ms_per_step, 1),
            "baseline_steps_per_sec": round(1000.0 / py_ms_per_step, 2),
            "baseline_steps_run": N_PY,
            "baseline_footprint_parts": py_parts,
            "baseline_interpreter": SYS_PY + " (Python 3.9.6, Xcode CLT)",
        },
    )


# ---- games-3d -------------------------------------------------------------
def measure_crow_flock():
    proj = "crow-flock"
    binp = ROOT / "games-3d" / "crow-flock" / "bin" / "crow-flock"
    node_src = ROOT / "benchmarks" / "crow-flock" / "baseline.mjs"
    py_src = ROOT / "benchmarks" / "crow-flock" / "baseline.py"
    N_C, N_N, N_PY = 1000, 1000, 60
    log("[crow-flock] C+ vs Node/Python baselines ...")
    cr = measure_runs([str(binp), "--bench", str(N_C), "--boids", "2048"], runs=3)
    c_ms = cr["cpu_ms"] / N_C
    nr = measure_runs([NODE, str(node_src), "2048", str(N_N)], runs=3)
    n_ms = nr["cpu_ms"] / N_N
    pr = measure_runs([SYS_PY, str(py_src), "2048", str(N_PY)], runs=1, warmup=0)
    py_ms = pr["cpu_ms"] / N_PY

    n_fp, n_parts = node_footprint(node_src)
    note = (
        f"2048 boids, spatial hash grid, 1/60 s step; CPU time per frame: C+ {c_ms:.3f} ms, Node 26 "
        f"baseline {n_ms:.3f} ms, Python 3.9 baseline {py_ms:.1f} ms (60 frames). Node is the primary "
        "baseline; if speedup < 1 the C+ build is slower than V8 on this microbenchmark."
    )
    return make_row(
        proj,
        "2048 boids with spatial hash grid, 1000 fixed 1/60 s steps (CPU ms per frame)",
        c_ms, "Node.js 26 (V8) baseline.mjs - same grid algorithm", n_ms,
        cr["rss_kb"], nr["rss_kb"], file_bytes(binp), n_fp,
        "node 26 launcher 34 KB + libnode 61.1 MB + baseline.mjs 5 KB = ~61 MB",
        note,
        extra={
            "time_metric": "CPU ms per frame (user+sys / frames, median of 3)",
            "cplus_steps_per_sec": round(1000.0 / c_ms, 1),
            "baseline_steps_per_sec": round(1000.0 / n_ms, 1),
            "python_baseline_ms_per_frame": round(py_ms, 2),
            "baseline_footprint_parts": n_parts,
        },
    )


def _kernel_row(proj, builder, node_script, node_frames, workload, c_work_units, note_extra=""):
    """Generic C+ vs Node render-kernel comparison using CPU time per unit."""
    binp = builder["binp"]
    c_cmd = builder["c_cmd"]
    c_units = builder["c_units"]
    log(f"[{proj}] C+ bench ...")
    cr = measure_runs(c_cmd, runs=3)
    c_ms = cr["cpu_ms"] / c_units
    log(f"[{proj}] Node baseline ...")
    nr = measure_runs([NODE, str(node_script), str(node_frames)], runs=3)
    n_ms = nr["cpu_ms"] / builder["node_units"]
    n_fp, n_parts = node_footprint(node_script)
    note = (
        f"Compute time is CPU time per work unit (median of 3 runs): C+ {c_ms:.3f} ms, Node 26 baseline "
        f"{n_ms:.3f} ms. {note_extra} The original JS/Web build was not runnable here, so the Node port "
        "of the render kernel is the measured baseline; the Node runtime footprint includes libnode."
    )
    return make_row(
        proj, workload, c_ms, builder["baseline_name"], n_ms,
        cr["rss_kb"], nr["rss_kb"], file_bytes(binp), n_fp,
        f"node 26 launcher 34 KB + libnode 61.1 MB + {Path(node_script).name} {file_bytes(node_script) // 1024} KB = ~61 MB",
        note,
        extra={
            "time_metric": "CPU ms per work unit (user+sys / units, median of 3)",
            "cplus_fps": round(1000.0 / c_ms, 1) if c_units else None,
            "baseline_fps": round(1000.0 / n_ms, 1) if c_units else None,
            "baseline_footprint_parts": n_parts,
        },
    )


def measure_doom():
    proj = "doom-cplus"
    binp = ROOT / "games-3d" / "doom-cplus" / "bin" / "doom-cplus"
    node_src = BASELINES / "game_doom.mjs"
    return _kernel_row(
        proj,
        {"binp": binp, "c_cmd": [str(binp), "--bench", "600"], "c_units": 600, "node_units": 300,
         "baseline_name": "Node.js 26 (V8) port of the raycast wall+floor pass"},
        node_src, 300,
        "960x600 software raycaster, 600 fixed-step frames (CPU ms per frame)",
        600,
        "C+ --bench includes game simulation, sprites, weapon and HUD; the Node baseline ports only the "
        "960x600 wall + ceiling/floor raycast pass (game simulation, sprites and HUD omitted), so the "
        "speedup compares the C+ full frame against the baseline's render kernel.",
    )


def measure_last_drop():
    proj = "last-drop"
    binp = ROOT / "games-3d" / "last-drop" / "bin" / "last-drop"
    node_src = BASELINES / "game_lastdrop.mjs"
    return _kernel_row(
        proj,
        {"binp": binp, "c_cmd": [str(binp), "--bench", "600"], "c_units": 600, "node_units": 60,
         "baseline_name": "Node.js 26 (V8) port of the raycast wall+floor pass"},
        node_src, 60,
        "960x600 raycast arena + 3-boss simulation, 600 frames (CPU ms per frame)",
        600,
        "C+ --bench 600 includes boss/bullet/particle simulation, sprites, weapon and HUD; the Node "
        "baseline covers only the 960x600 wall raycast + floor grid pass.",
    )


def measure_formula():
    proj = "formula-cplus"
    binp = ROOT / "games-3d" / "formula-cplus" / "bin" / "formula-cplus"
    node_src = BASELINES / "game_formula.mjs"
    return _kernel_row(
        proj,
        {"binp": binp, "c_cmd": [str(binp), "--bench", "600", "--circuit", "0"], "c_units": 600, "node_units": 600,
         "baseline_name": "Node.js 26 (V8) port of the top-down track+car render"},
        node_src, 600,
        "960x600 top-down track + 20-car render, 600 frames (CPU ms per frame)",
        600,
        "C+ --bench 600 runs the 20-car physics step plus the render; the Node baseline ports the "
        "960x600 grass/track/kerb/centreline/car render (physics and HUD/minimap omitted).",
    )


def measure_marrow():
    proj = "marrow-diorama"
    binp = ROOT / "games-3d" / "marrow-diorama" / "bin" / "marrow-diorama"
    node_src = BASELINES / "game_marrow.mjs"
    return _kernel_row(
        proj,
        {"binp": binp, "c_cmd": [str(binp), "--bench", "300"], "c_units": 300, "node_units": 20,
         "baseline_name": "Node.js 26 (V8) port of the voxel DDA raytrace"},
        node_src, 20,
        "480x300 voxel DDA raytrace upscaled 2x to 960x600, 300 frames (CPU ms per frame)",
        300,
        "C+ --bench also runs 50 chunk-mesh rebuilds inside the process (about 70 ms CPU total); the Node "
        "baseline ports world generation + the 480x300 voxel DDA raytrace and 2x upscale (HUD/mesher omitted).",
    )


def measure_raylib():
    proj = "raylib-cplus"
    binp = ROOT / "games-3d" / "raylib-cplus" / "bin" / "raylib-cplus"
    node_src = BASELINES / "game_raylib_mandel.mjs"
    log("[raylib-cplus] mandelbrot C+ vs Node (in-process timers) ...")
    c_vals, c_rss = [], None
    for _ in range(3):
        mr = measure_runs([str(binp), "--demo", "mandel", "--headless", "--iter", "128"], runs=1, warmup=0)
        d = parse_last_json_any(mr["stdout"])
        c_vals.append(d["ms"])
        c_rss = mr["rss_kb"]
    c_ms = median(c_vals)
    n_vals, n_rss = [], None
    for _ in range(3):
        mr = measure_runs([NODE, str(node_src), "50"], runs=1, warmup=0)
        d = parse_json_last(mr["stdout"])
        n_vals.append(d["ms_per_rep"])
        n_rss = mr["rss_kb"]
    n_ms = median(n_vals)
    n_fp, n_parts = node_footprint(node_src)
    note = (
        f"In-process timer per 320x240 max_iter-128 render: C+ {c_ms:.3f} ms vs Node {n_ms:.3f} ms "
        "(both are timers inside the measured program, median of 3; process-startup overhead is excluded). "
        "The C+ binary also contains the 8080 emulator and step sequencer (not compared here); the Node "
        "baseline ports only the Mandelbrot kernel. The original JS/Web demos were not runnable locally."
    )
    return make_row(
        proj, "Mandelbrot 320x240 at max_iter 128 (ms per render)",
        c_ms, "Node.js 26 (V8) Mandelbrot kernel", n_ms,
        c_rss, n_rss, file_bytes(binp), n_fp,
        "node 26 launcher 34 KB + libnode 61.1 MB + game_raylib_mandel.mjs 2 KB = ~61 MB",
        note,
        extra={
            "time_metric": "in-process ms per render (median of 3)",
            "baseline_footprint_parts": n_parts,
        },
    )


MEASURERS = {
    "smoo": measure_smoo,
    "red-browser": measure_red_browser,
    "macos-launcher": measure_macos_launcher,
    "theos-reader": measure_theos_reader,
    "sewing-pattern": measure_sewing_pattern,
    "doom-cplus": measure_doom,
    "last-drop": measure_last_drop,
    "formula-cplus": measure_formula,
    "marrow-diorama": measure_marrow,
    "crow-flock": measure_crow_flock,
    "raylib-cplus": measure_raylib,
}


def main():
    only = set(sys.argv[1:])
    existing = {}
    if OUT.exists():
        for r in json.loads(OUT.read_text()):
            existing[r["project"]] = r
    for key, fn in MEASURERS.items():
        if only and key not in only:
            continue
        row = fn()
        existing[key] = row
        log(f"  -> {key}: time {row['cplus_time_ms']} ms vs {row['baseline_time_ms']} ms "
            f"(speedup {row['speedup']}), bin {row['cplus_bin_bytes']} B vs "
            f"{row['baseline_footprint_bytes']} B ({row['size_ratio']}x)")
        OUT.write_text(json.dumps(list(existing.values()), indent=2) + "\n")
    ordered = [existing[k] for k in MEASURERS if k in existing]
    OUT.write_text(json.dumps(ordered, indent=2) + "\n")
    log(f"wrote {OUT} ({len(ordered)} rows)")


if __name__ == "__main__":
    main()
