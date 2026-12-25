#!/usr/bin/env python3
"""Digest-checked benchmark harness: Modern C+ CLI ports vs the Blood originals.

For every port the harness runs the Blood binary and the C+ binary on the same
generated corpus (gen_corpus.py), asserts that both produce the same output
digest (SHA-256, also checked against expected.json recorded from the Blood
release), then times each binary with repeated end-to-end process runs and
records median wall time, peak RSS, binary size and the C+/Blood ratios.

Usage:
  python3 benchmarks/cli-ports/bench.py                  # all six ports
  python3 benchmarks/cli-ports/bench.py --tool cgrep      # one port
  python3 benchmarks/cli-ports/bench.py --repeats 11 --no-md

Outputs: benchmarks/cli-ports/results.md + results.json and
benchmarks/<port>/results.md.
"""
import argparse
import json
import os
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
DEFAULT_CORPUS = os.path.join(HERE, "out", "corpus")
DEFAULT_EXPECT = os.path.join(HERE, "expected.json")
BLOOD_ROOT = os.environ.get("BLOOD_BIN_DIR", os.path.expanduser("~/.capy/work/blood-bin"))
TIME_BIN = shutil.which("time") or "/usr/bin/time"

sys.path.insert(0, HERE)
import measure  # noqa: E402

PORTS = [
    {"port": "cgrep", "blood": "bgrep", "rel": "bgrep-0.1.9/bgrep", "version": "bgrep 0.1.9"},
    {"port": "cfd", "blood": "bfd", "rel": "bfd-0.1.5/bfd", "version": "bfd 0.1.5"},
    {"port": "cdu", "blood": "bdu", "rel": "bdu-0.1.3/bdu", "version": "bdu 0.1.3"},
    {"port": "cjq", "blood": "bjq", "rel": "bjq-0.1.2/bjq", "version": "bjq 0.1.2"},
    {"port": "cawk", "blood": "bawk", "rel": "bawk-0.1.3/bawk", "version": "bawk 0.1.3"},
    {"port": "ctools", "blood": "blood-tools", "rel": "blood-tools-0.2.1/blood-tools", "version": "blood-tools 0.2.1"},
]


def parse_rss_kb(time_file):
    try:
        text = open(time_file, "r", errors="replace").read()
    except OSError:
        return None
    for line in text.splitlines():
        low = line.lower()
        if "maximum resident set size" not in low:
            continue
        digits = "".join(ch for ch in line.split("maximum")[0] if ch.isdigit())
        if not digits:
            digits = "".join(ch for ch in line if ch.isdigit())
        if not digits:
            continue
        val = int(digits)
        if sys.platform == "darwin":
            return round(val / 1024.0, 1)
        return float(val)
    return None


def time_wrapper():
    if sys.platform == "darwin":
        return [TIME_BIN, "-l", "-o"]
    return [TIME_BIN, "-v", "-o"]


def one_rss_run(binary, spec, corpus, scratch):
    """One end-to-end run under /usr/bin/time; returns (ms, rss_kb)."""
    workload = spec["workload"]
    args = list(spec["args"])
    cwd = corpus
    if workload == "blood-tools":
        shim_dir = os.path.join(scratch, "shims")
        shutil.rmtree(shim_dir, ignore_errors=True)
        args = [a.replace("<scratch>", shim_dir) for a in args]
        cwd = scratch
    tf = os.path.join(scratch, "time.txt")
    cmd = time_wrapper() + [tf, binary] + args
    start = time.perf_counter_ns()
    proc = subprocess.run(cmd, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    ms = (time.perf_counter_ns() - start) / 1e6
    if proc.returncode != 0:
        raise RuntimeError("exit %d: %s" % (proc.returncode, proc.stderr.decode(errors="replace")[:200]))
    return ms, parse_rss_kb(tf)


def fmt_ratio(r):
    if r is None:
        return "-"
    if r < 1:
        return "%.2fx faster" % r
    return "%.2fx slower" % r


def fmt_kb(v):
    return "-" if v is None else "{:,.0f} KiB".format(v)


def run_tool(entry, corpus, expect, repeats, timing, verbose=True):
    port = entry["port"]
    env_key = "BLOOD_" + entry["blood"].upper().replace("-", "_") + "_BIN"
    blood = os.environ.get(env_key) or os.path.join(BLOOD_ROOT, entry["rel"])
    cplus = os.path.join(ROOT, "apps", port, "bin", port)
    res = {
        "port": port,
        "blood_tool": entry["blood"],
        "blood_version": entry["version"],
        "workload": measure.WORKLOADS[entry["blood"]],
        "blood_path": blood,
        "cplus_path": cplus,
        "blood_bytes": os.path.getsize(blood) if os.path.isfile(blood) else None,
        "cplus_bytes": os.path.getsize(cplus) if os.path.isfile(cplus) else None,
        "ok": False,
    }
    if not os.path.isfile(blood):
        res["error"] = "Blood original missing: " + blood
        return res
    if not os.path.isfile(cplus):
        res["error"] = "C+ binary missing: " + cplus + " (run apps/%s/build.sh)" % port
        return res
    spec = dict(res["workload"])
    spec["workload"] = entry["blood"]
    expected_sha = (expect.get(entry["blood"]) or {}).get("sha256")
    with tempfile.TemporaryDirectory(prefix="cli-ports-%s-" % port) as scratch:
        _, _, b_digest, b_err = measure.run_once(blood, entry["blood"], spec, corpus, scratch, 1)
        _, _, c_digest, c_err = measure.run_once(cplus, entry["blood"], spec, corpus, scratch, 1)
        res["digest_blood"] = b_digest
        res["digest_cplus"] = c_digest
        res["expected"] = expected_sha
        if b_err or c_err:
            res["error"] = "run failed: blood=%s cplus=%s" % (b_err, c_err)
            return res
        if b_digest != c_digest:
            res["error"] = "digest mismatch: blood=%s cplus=%s" % (b_digest, c_digest)
            return res
        if expected_sha and b_digest != expected_sha:
            res["error"] = "digest does not match expected.json: got %s want %s" % (b_digest, expected_sha)
            return res
        res["digest"] = b_digest
        res["ok"] = True
        if verbose:
            print("  digest %s sha256=%s (blood == C+ == expected)" % (port, b_digest[:16]))
        if timing:
            b_times, c_times, b_rss, c_rss = [], [], [], []
            for _ in range(repeats):
                _, per_run, _, err = measure.run_once(blood, entry["blood"], spec, corpus, scratch, 1)
                if err:
                    raise RuntimeError("blood timing failed: " + err)
                b_times.append(per_run * 1000.0)
                _, per_run, _, err = measure.run_once(cplus, entry["blood"], spec, corpus, scratch, 1)
                if err:
                    raise RuntimeError("C+ timing failed: " + err)
                c_times.append(per_run * 1000.0)
                bms, brss = one_rss_run(blood, spec, corpus, scratch)
                cms, crss = one_rss_run(cplus, spec, corpus, scratch)
                if brss is not None:
                    b_rss.append(brss)
                if crss is not None:
                    c_rss.append(crss)
            b_med = statistics.median(b_times)
            c_med = statistics.median(c_times)
            res.update({
                "repeats": repeats,
                "blood_ms": round(b_med, 3),
                "cplus_ms": round(c_med, 3),
                "ratio": round(c_med / b_med, 3) if b_med > 0 else None,
                "blood_rss_kb": round(statistics.median(b_rss), 1) if b_rss else None,
                "cplus_rss_kb": round(statistics.median(c_rss), 1) if c_rss else None,
                "blood_min_ms": round(min(b_times), 3),
                "cplus_min_ms": round(min(c_times), 3),
                "blood_max_ms": round(max(b_times), 3),
                "cplus_max_ms": round(max(c_times), 3),
            })
            if verbose:
                print("  %s: Blood %.2f ms / %s  vs  C+ %.2f ms / %s  (%s)" % (
                    port, res["blood_ms"], fmt_kb(res["blood_rss_kb"]),
                    res["cplus_ms"], fmt_kb(res["cplus_rss_kb"]), fmt_ratio(res["ratio"])))
    return res


def tool_md(res):
    port = res["port"]
    if res.get("error"):
        return "# %s — Modern C+ port of Blood %s\n\n**Not measured:** %s\n" % (
            port, res["blood_version"], res["error"])
    w = res["workload"]
    out = ["# %s — Modern C+ port of Blood %s" % (port, res["blood_version"]), ""]
    out.append("Digest-checked against the Blood original on the same generated corpus "
               "(`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same "
               "SHA-256 output before anything is timed.")
    out.append("")
    out.append("| Binary | Bytes |")
    out.append("| --- | ---: |")
    out.append("| Blood %s (`%s`) | %s |" % (res["blood_version"], os.path.basename(res["blood_path"]), "{:,}".format(res["blood_bytes"])))
    out.append("| C+ `%s` | %s (%.2fx) |" % (port, "{:,}".format(res["cplus_bytes"]), res["cplus_bytes"] / res["blood_bytes"]))
    out.append("")
    out.append("Workload: `%s %s`" % (os.path.basename(res["blood_path"]), " ".join(w["args"])))
    out.append("")
    out.append("Output SHA-256 (identical for Blood, C+ and `expected.json`): `%s`" % res["digest"])
    out.append("")
    out.append("| Metric | Blood | C+ | C+ / Blood |")
    out.append("| --- | ---: | ---: | ---: |")
    out.append("| Median wall time | %.2f ms | %.2f ms | %s |" % (res["blood_ms"], res["cplus_ms"], fmt_ratio(res["ratio"])))
    rss_ratio = "-"
    if res.get("blood_rss_kb") and res.get("cplus_rss_kb"):
        rss_ratio = "%.2fx" % (res["cplus_rss_kb"] / res["blood_rss_kb"])
    out.append("| Peak RSS | %s | %s | %s |" % (fmt_kb(res.get("blood_rss_kb")), fmt_kb(res.get("cplus_rss_kb")), rss_ratio))
    out.append("| Binary size | {:,} bytes | {:,} bytes | {:.2f}x |".format(
        res["blood_bytes"], res["cplus_bytes"], res["cplus_bytes"] / res["blood_bytes"]))
    out.append("")
    flag = "-l" if sys.platform == "darwin" else "-v"
    out.append("Medians over %d end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); "
               "wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time %s`. "
               "Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md)." % (res["repeats"], flag))
    out.append("")
    return "\n".join(out)


def combined_md(results):
    lines = ["# Blood CLI ports — combined benchmark (Modern C+ vs Blood originals)", ""]
    lines.append("Six Modern C+ ports measured against their Blood originals on this Apple Silicon MacBook Pro")
    lines.append("(macOS arm64). The harness (`bench.py` + `measure.py`) runs the Blood and C+ binaries on the")
    lines.append("same generated corpus, asserts an identical SHA-256 output digest (also checked against")
    lines.append("`expected.json`) before timing, then records median wall time, peak RSS, binary size and ratios.")
    lines.append("")
    lines.append("| Port | Blood original | Workload | Output SHA-256 | Blood ms | C+ ms | C+ vs Blood | Blood RSS | C+ RSS | Blood bytes | C+ bytes |")
    lines.append("| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for r in results:
        if r.get("error"):
            lines.append("| %s | %s | - | - | - | - | - | - | - | - | - | **%s** |" % (r["port"], r["blood_version"], r["error"]))
            continue
        wl = "`%s`" % " ".join(r["workload"]["args"]).replace("|", "\\|")
        row = "| %s | %s | %s | `%s` | %.2f | %.2f | %s | %s | %s | %s | %s |" % (
            r["port"], r["blood_version"], wl, r["digest"][:16], r["blood_ms"], r["cplus_ms"], fmt_ratio(r["ratio"]),
            fmt_kb(r.get("blood_rss_kb")), fmt_kb(r.get("cplus_rss_kb")),
            "{:,}".format(r["blood_bytes"]), "{:,}".format(r["cplus_bytes"]))
        lines.append(row)
    lines.append("")
    lines.append("Medians over the repeated runs; per-port details in `benchmarks/<port>/results.md`.")
    lines.append("")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tool", action="append", default=None, help="port name (repeatable); default all six")
    ap.add_argument("--repeats", type=int, default=11)
    ap.add_argument("--corpus", default=DEFAULT_CORPUS)
    ap.add_argument("--expect", default=DEFAULT_EXPECT)
    ap.add_argument("--no-timing", action="store_true")
    ap.add_argument("--no-md", action="store_true")
    ap.add_argument("--json", default=os.path.join(HERE, "results.json"))
    args = ap.parse_args()

    if not os.path.isdir(args.corpus):
        print("generating corpus...", file=sys.stderr)
        subprocess.run([sys.executable, os.path.join(HERE, "gen_corpus.py"), args.corpus], check=True)

    expect = {}
    if os.path.isfile(args.expect):
        expect = json.load(open(args.expect))

    entries = [e for e in PORTS if not args.tool or e["port"] in args.tool]
    if not entries:
        print("no matching port", file=sys.stderr)
        return 2
    results = []
    status = 0
    for e in entries:
        print("== %s (port of %s)" % (e["port"], e["blood"]))
        res = run_tool(e, args.corpus, expect, args.repeats, not args.no_timing)
        results.append(res)
        if not res["ok"]:
            status = 1
            print("  FAIL: %s" % res.get("error"))

    with open(args.json, "w") as fh:
        json.dump(results, fh, indent=2)
        fh.write("\n")
    if not args.no_md:
        for res in results:
            out_dir = os.path.join(ROOT, "benchmarks", res["port"])
            os.makedirs(out_dir, exist_ok=True)
            open(os.path.join(out_dir, "results.md"), "w").write(tool_md(res))
        open(os.path.join(HERE, "results.md"), "w").write(combined_md(results))
    print("wrote", args.json)
    return status


if __name__ == "__main__":
    sys.exit(main())
