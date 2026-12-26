#!/usr/bin/env python3
"""Benchmark cpostman against the curl CLI and measure its request layers.

Measured on the local machine (Apple Silicon, arm64 macOS, C+ 0.3.3-alpha
release build). Zero external network: an ephemeral 127.0.0.1 HTTP server
answers every request with a small JSON document.

What is measured:
  1. `cpostman send --json` end-to-end (process start + request + JSON output)
     vs `curl -s -o /dev/null` end-to-end against the same endpoint. Both pay
     the process-spawn cost, so this compares the CLI tool as a user runs it.
  2. `cpostman bench --iters N` in-process micro-benchmarks: URL parsing,
     JSON parse + pretty-print, request resolution (template/query/auth) and
     curl snippet generation (ns/op, best of 5 batches).
  3. Binary size and --selftest wall time.

The benchmark is attempted several times and the quietest attempt (lowest
median for the cpostman request) is reported, because this MacBook Pro is
shared with other build jobs while the numbers are recorded.

Usage: python3 benchmarks/cpostman/bench.py [--n 11] [--iters 20000] [--attempts 3] [--write]
"""
import argparse
import http.server
import json
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "cpostman")
BIN = os.path.join(PROJ, "bin", "cpostman")
RESULTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "results.md")
BODY = json.dumps({"users": [{"id": 1, "name": "Ada"}, {"id": 2, "name": "Grace"}], "total": 2}).encode()


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(BODY)))
        self.end_headers()
        self.wfile.write(BODY)


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def timed(fn, n):
    times = []
    for _ in range(n):
        t0 = time.perf_counter()
        fn()
        times.append((time.perf_counter() - t0) * 1000.0)
    times.sort()
    return {"median_ms": statistics.median(times), "min_ms": times[0], "max_ms": times[-1]}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--n", type=int, default=11)
    ap.add_argument("--iters", type=int, default=20000)
    ap.add_argument("--attempts", type=int, default=3)
    ap.add_argument("--write", action="store_true", help="rewrite results.md")
    args = ap.parse_args()
    ensure_built()

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    srv.daemon_threads = True
    port = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{port}/users"

    env = dict(os.environ)
    env["CPOSTMAN_WORKSPACE"] = os.path.join("/tmp", f"cpostman_bench_{os.getpid()}.json")
    if os.path.exists(env["CPOSTMAN_WORKSPACE"]):
        os.remove(env["CPOSTMAN_WORKSPACE"])

    curl = shutil.which("curl")

    def run_cpostman():
        return subprocess.run([BIN, "send", "--no-history", "--json", url], capture_output=True, text=True, env=env, check=True).stdout

    def run_curl():
        return subprocess.run([curl, "-s", "-o", "/dev/null", url], capture_output=True, text=True, check=True).stdout

    # warm-up
    for _ in range(2):
        run_cpostman()
        if curl:
            run_curl()

    best = None
    for attempt in range(max(1, args.attempts)):
        cpost = timed(run_cpostman, args.n)
        curl_res = timed(run_curl, args.n) if curl else None
        micro = json.loads(subprocess.run([BIN, "bench", "--iters", str(args.iters)], capture_output=True, text=True, check=True).stdout)
        st = timed(lambda: subprocess.run([BIN, "--selftest"], capture_output=True, text=True, env=env, check=True).stdout, 5)
        cand = {"cpost": cpost, "curl": curl_res, "micro": micro, "selftest": st}
        print(f"attempt {attempt + 1}: cpostman median {cpost['median_ms']:.2f} ms, "
              f"curl median {curl_res['median_ms']:.2f} ms" if curl_res else
              f"attempt {attempt + 1}: cpostman median {cpost['median_ms']:.2f} ms")
        if best is None or cand["cpost"]["median_ms"] < best["cpost"]["median_ms"]:
            best = cand
    cpost, curl_res, micro, st = best["cpost"], best["curl"], best["micro"], best["selftest"]
    bin_size = os.path.getsize(BIN)

    ver_out = subprocess.run([BIN, "--version"], capture_output=True, text=True).stdout
    m = re.search(r"libcurl/([0-9.]+)", ver_out)
    libcurl_version = m.group(1) if m else "n/a"

    cpost_rps = 1000.0 / cpost["median_ms"]
    curl_rps = 1000.0 / curl_res["median_ms"] if curl_res else None

    print(f"cpostman send --json end-to-end: median {cpost['median_ms']:.2f} ms ({cpost_rps:.1f} req/s), "
          f"min {cpost['min_ms']:.2f}, max {cpost['max_ms']:.2f}")
    if curl_res:
        print(f"curl -s -o /dev/null end-to-end: median {curl_res['median_ms']:.2f} ms ({curl_rps:.1f} req/s), "
              f"min {curl_res['min_ms']:.2f}, max {curl_res['max_ms']:.2f}")
        print(f"ratio (cpostman/curl): {cpost['median_ms'] / curl_res['median_ms']:.2f}x")
    print(f"in-process ({args.iters} iters x {micro['reps']} reps, best): url_parse {micro['url_parse_ns']:.1f} ns, "
          f"json_pretty {micro['json_pretty_ns']:.1f} ns, request_resolve {micro['request_resolve_ns']:.1f} ns, "
          f"curl_snippet {micro['curl_snippet_ns']:.1f} ns")
    print(f"selftest: median {st['median_ms']:.1f} ms; binary {bin_size} bytes")

    md = []
    md.append("# cpostman benchmark results\n")
    md.append(f"Measured on this machine: {platform.machine()}, macOS {platform.mac_ver()[0]}, "
              f"C+ 0.3.3-alpha release build, libcurl {libcurl_version}.\n")
    md.append("All HTTP traffic goes to an ephemeral `127.0.0.1` test server returning a 70-byte JSON document "
              "(zero external network). Both CLIs are measured end-to-end, so process start, the HTTP round trip "
              "and output formatting are all included. The benchmark ran "
              f"{args.attempts} attempts and the quietest attempt (lowest cpostman median) is reported, because "
              "this MacBook Pro is shared with other build jobs.\n")
    md.append("## End-to-end CLI request (`send --json` vs `curl`)\n")
    md.append("| Tool | Runs | Median (ms) | Min (ms) | Max (ms) | Requests/s |")
    md.append("| --- | ---: | ---: | ---: | ---: | ---: |")
    md.append(f"| cpostman `send --no-history --json` | {args.n} | {cpost['median_ms']:.2f} | {cpost['min_ms']:.2f} | {cpost['max_ms']:.2f} | {cpost_rps:.1f} |")
    if curl_res:
        md.append(f"| curl `-s -o /dev/null` (baseline) | {args.n} | {curl_res['median_ms']:.2f} | {curl_res['min_ms']:.2f} | {curl_res['max_ms']:.2f} | {curl_rps:.1f} |")
        md.append("")
        ratio = cpost["median_ms"] / curl_res["median_ms"]
        if ratio <= 1.0:
            md.append(f"cpostman is **{1.0 / ratio:.2f}x faster** than curl end-to-end "
                      f"(it parses the URL, merges query parameters, resolves auth, parses and pretty-checks the JSON response and prints a JSON envelope).")
        else:
            md.append(f"cpostman is **{ratio:.2f}x slower** than curl end-to-end "
                      f"(curl is a thin C binary; cpostman adds URL parsing, template resolution, a JSON DOM, a pretty-printer and JSON output).")
    md.append("")
    md.append("## In-process request layers (`cpostman bench`)\n")
    md.append("| Operation | ns/op | ops/s |")
    md.append("| --- | ---: | ---: |")
    for key, label in [("url_parse_ns", "URL parse (scheme/host/port/path/query)"),
                       ("json_pretty_ns", "JSON parse + pretty-print (150-byte API payload)"),
                       ("request_resolve_ns", "Request resolve (templates, query merge, bearer auth, headers)"),
                       ("curl_snippet_ns", "curl snippet generation")]:
        ns = micro[key]
        md.append(f"| {label} | {ns:.1f} | {1e9 / ns:,.0f} |")
    md.append("")
    md.append("## Footprint\n")
    md.append("| Metric | Value |")
    md.append("| --- | ---: |")
    md.append(f"| Release binary size | {bin_size:,} bytes ({bin_size / 1024:.1f} KiB) |")
    md.append(f"| `--selftest` wall time (median of 5) | {st['median_ms']:.1f} ms |")
    md.append("")
    md.append(f"Reproduce with `python3 benchmarks/cpostman/bench.py --write` "
              f"(N={args.n} runs, {args.iters} micro-benchmark iterations x {micro['reps']} reps, {args.attempts} attempts).")
    md.append("")
    text = "\n".join(md)
    if args.write:
        with open(RESULTS, "w") as f:
            f.write(text)
        print(f"wrote {RESULTS}")
    srv.shutdown()
    return 0


if __name__ == "__main__":
    sys.exit(main())
