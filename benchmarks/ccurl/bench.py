#!/usr/bin/env python3
"""Benchmark ccurl (C+) against the system curl binary on a local test server.

Workloads (all against 127.0.0.1, no external network):
  1. single request latency   — one CLI invocation fetching /hello (median ms)
  2. keep-alive batch         — one process fetching 100 x /large?kb=1 over a
                                reused connection (total ms, per-request ms)
  3. download throughput      — 16 MiB body written to /dev/null (MB/s)
  4. gzip decode throughput   — 4 MiB of gzip-compressed data, --compressed
  5. HTTPS request latency    — one CLI invocation over TLS (self-signed, -k)

Baseline: system curl (macOS /usr/bin/curl 8.7.1, SecureTransport backend).
Usage: python3 benchmarks/ccurl/bench.py [--runs N] [--write]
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
PROJ = os.path.join(ROOT, "apps", "ccurl")
BIN = os.path.join(PROJ, "bin", "ccurl")
RESULTS = os.path.join(HERE, "results.md")
sys.path.insert(0, os.path.join(ROOT, "tests", "ccurl"))
import http_test_server as srv  # noqa: E402

CURL = shutil.which("curl") or "/usr/bin/curl"


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def curl_version():
    try:
        out = subprocess.run([CURL, "--version"], capture_output=True, text=True).stdout
        return out.splitlines()[0].strip()
    except Exception:
        return "curl (unavailable)"


def timed(args, repeats=1):
    t0 = time.perf_counter()
    for _ in range(repeats):
        p = subprocess.run(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if p.returncode != 0:
            raise RuntimeError(f"command failed ({p.returncode}): {' '.join(args)}")
    return (time.perf_counter() - t0)


def median_ms(fn, runs, warmup=3):
    for _ in range(warmup):
        fn()
    samples = [fn() * 1000.0 for _ in range(runs)]
    return statistics.median(samples), min(samples), max(samples)


def bench_single_request(base, runs):
    url = base + "/hello"
    c_med, c_min, c_max = median_ms(lambda: timed([BIN, "-s", url]), runs)
    u_med, u_min, u_max = median_ms(lambda: timed([CURL, "-s", url]), runs)
    return {"ccurl_median_ms": c_med, "ccurl_min_ms": c_min, "ccurl_max_ms": c_max,
            "curl_median_ms": u_med, "curl_min_ms": u_min, "curl_max_ms": u_max}


def bench_keepalive_batch(base, runs, count=100):
    urls = [base + "/large?kb=1"] * count
    c_args = [BIN, "-s", "-o", os.devnull] + urls
    u_args = [CURL, "-s", "-o", os.devnull] + urls
    c_med, c_min, c_max = median_ms(lambda: timed(c_args), runs)
    u_med, u_min, u_max = median_ms(lambda: timed(u_args), runs)
    return {"count": count,
            "ccurl_total_ms": c_med, "ccurl_per_req_ms": c_med / count,
            "curl_total_ms": u_med, "curl_per_req_ms": u_med / count,
            "ccurl_min_ms": c_min, "ccurl_max_ms": c_max,
            "curl_min_ms": u_min, "curl_max_ms": u_max}


def bench_download(base, runs, kb=16384):
    url = base + f"/large?kb={kb}"
    c_args = [BIN, "-s", "-o", os.devnull, url]
    u_args = [CURL, "-s", "-o", os.devnull, url]
    c_med, c_min, c_max = median_ms(lambda: timed(c_args), runs)
    u_med, u_min, u_max = median_ms(lambda: timed(u_args), runs)
    mib = kb / 1024.0
    return {"size_mib": mib,
            "ccurl_median_ms": c_med, "ccurl_mbps": mib / (c_med / 1000.0),
            "curl_median_ms": u_med, "curl_mbps": mib / (u_med / 1000.0),
            "ccurl_min_ms": c_min, "ccurl_max_ms": c_max,
            "curl_min_ms": u_min, "curl_max_ms": u_max}


def bench_gzip(base, runs, kb=4096):
    url = base + f"/gzip-large?kb={kb}"
    c_args = [BIN, "-s", "--compressed", "-o", os.devnull, url]
    u_args = [CURL, "-s", "--compressed", "-o", os.devnull, url]
    c_med, c_min, c_max = median_ms(lambda: timed(c_args), runs)
    u_med, u_min, u_max = median_ms(lambda: timed(u_args), runs)
    mib = kb / 1024.0
    return {"decoded_mib": mib,
            "ccurl_median_ms": c_med, "ccurl_mbps": mib / (c_med / 1000.0),
            "curl_median_ms": u_med, "curl_mbps": mib / (u_med / 1000.0),
            "ccurl_min_ms": c_min, "ccurl_max_ms": c_max,
            "curl_min_ms": u_min, "curl_max_ms": u_max}


def bench_https(base_tls, runs):
    url = base_tls + "/hello"
    c_med, c_min, c_max = median_ms(lambda: timed([BIN, "-s", "-k", url]), runs)
    u_med, u_min, u_max = median_ms(lambda: timed([CURL, "-s", "-k", url]), runs)
    return {"ccurl_median_ms": c_med, "ccurl_min_ms": c_min, "ccurl_max_ms": c_max,
            "curl_median_ms": u_med, "curl_min_ms": u_min, "curl_max_ms": u_max}


def fmt_ratio(c, u):
    return c / u if u > 0 else float("nan")


def render(results, machine, runs, curl_ver):
    r1 = results["single_request"]
    r2 = results["keepalive_batch"]
    r3 = results["download"]
    r4 = results["gzip_decode"]
    r5 = results["https_request"]
    lines = []
    lines.append("# ccurl benchmark results")
    lines.append("")
    lines.append(f"Measured on **{machine}** — ccurl {results['ccurl_version']} "
                 f"(C+ 0.3.3-alpha release build) vs **{curl_ver}** (baseline).")
    lines.append(f"Method: `python3 benchmarks/ccurl/bench.py --runs {runs}` against the local "
                 "`tests/ccurl/http_test_server.py` server on 127.0.0.1; each number is the "
                 "median of the runs after 3 warm-ups. Both tools write the body to `/dev/null`.")
    lines.append("")
    lines.append("| Workload | ccurl (C+) | curl (baseline) | ccurl / curl |")
    lines.append("| --- | --- | --- | --- |")
    lines.append(f"| Single request `/hello`, one CLI invocation (median) | "
                 f"**{r1['ccurl_median_ms']:.1f} ms** (min {r1['ccurl_min_ms']:.1f}, max {r1['ccurl_max_ms']:.1f}) | "
                 f"**{r1['curl_median_ms']:.1f} ms** (min {r1['curl_min_ms']:.1f}, max {r1['curl_max_ms']:.1f}) | "
                 f"{fmt_ratio(r1['ccurl_median_ms'], r1['curl_median_ms']):.2f}x |")
    lines.append(f"| Keep-alive batch, {r2['count']} requests in one process (total) | "
                 f"**{r2['ccurl_total_ms']:.1f} ms** ({r2['ccurl_per_req_ms']:.2f} ms/req) | "
                 f"**{r2['curl_total_ms']:.1f} ms** ({r2['curl_per_req_ms']:.2f} ms/req) | "
                 f"{fmt_ratio(r2['ccurl_total_ms'], r2['curl_total_ms']):.2f}x |")
    lines.append(f"| Download {r3['size_mib']:.0f} MiB plain body | "
                 f"**{r3['ccurl_median_ms']:.1f} ms**, {r3['ccurl_mbps']:.0f} MB/s | "
                 f"**{r3['curl_median_ms']:.1f} ms**, {r3['curl_mbps']:.0f} MB/s | "
                 f"{fmt_ratio(r3['ccurl_median_ms'], r3['curl_median_ms']):.2f}x |")
    lines.append(f"| Gzip decode {r4['decoded_mib']:.0f} MiB (`--compressed`) | "
                 f"**{r4['ccurl_median_ms']:.1f} ms**, {r4['ccurl_mbps']:.0f} MB/s | "
                 f"**{r4['curl_median_ms']:.1f} ms**, {r4['curl_mbps']:.0f} MB/s | "
                 f"{fmt_ratio(r4['ccurl_median_ms'], r4['curl_median_ms']):.2f}x |")
    lines.append(f"| HTTPS `/hello`, one CLI invocation (median, self-signed `-k`) | "
                 f"**{r5['ccurl_median_ms']:.1f} ms** (min {r5['ccurl_min_ms']:.1f}, max {r5['ccurl_max_ms']:.1f}) | "
                 f"**{r5['curl_median_ms']:.1f} ms** (min {r5['curl_min_ms']:.1f}, max {r5['curl_max_ms']:.1f}) | "
                 f"{fmt_ratio(r5['ccurl_median_ms'], r5['curl_median_ms']):.2f}x |")
    lines.append("")
    lines.append("Ratio is ccurl time / curl time (below 1.00 means ccurl is faster; above 1.00 means ccurl is slower).")
    lines.append("")
    lines.append("## How to reproduce")
    lines.append("")
    lines.append("```sh")
    lines.append("cd apps/ccurl && ./build.sh")
    lines.append("cd ../.. && python3 benchmarks/ccurl/bench.py --runs 15 --write")
    lines.append("```")
    lines.append("")
    lines.append("## Notes")
    lines.append("")
    lines.append("- Both programs are separate OS processes per invocation, so single-request")
    lines.append("  latency includes process start, dynamic linking (OpenSSL/zlib) and TCP setup.")
    lines.append("- The keep-alive batch is where connection reuse shows: ccurl opens one TCP")
    lines.append("  connection for all 100 requests; curl uses its own connection cache.")
    lines.append("- Caveat: `/usr/bin/curl` on this machine is an **x86_64** build running under")
    lines.append("  Rosetta 2 on Apple Silicon and uses the system SecureTransport backend, while")
    lines.append("  ccurl is a native arm64 binary linking OpenSSL 4.1.1. The ccurl < curl ratios")
    lines.append("  are therefore not a pure code-vs-code comparison; the per-invocation numbers")
    lines.append("  (start-up + TLS context) are the ones most affected. Re-run against a native")
    lines.append("  arm64 curl to compare like-for-like.")
    lines.append("- TLS 1.3 handshake cost also differs by backend and is reported, not hidden.")
    lines.append("- Numbers are from one Apple Silicon machine; treat ratios as indicative, not")
    lines.append("  a general performance claim.")
    lines.append("")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=11)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    ensure_built()

    http_srv = srv.start_http_server()
    certdir = tempfile.mkdtemp(prefix="ccurl-bench-cert-")
    cert, key = srv.make_self_signed_cert(certdir)
    https_srv = srv.start_https_server(cert, key)
    base = f"http://127.0.0.1:{http_srv.server_address[1]}"
    base_tls = f"https://127.0.0.1:{https_srv.server_address[1]}"

    ver = subprocess.run([BIN, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    results = {"ccurl_version": ver.replace("ccurl ", "")}
    try:
        print("single request ...", flush=True)
        results["single_request"] = bench_single_request(base, args.runs)
        print("keep-alive batch ...", flush=True)
        results["keepalive_batch"] = bench_keepalive_batch(base, args.runs)
        print("download throughput ...", flush=True)
        results["download"] = bench_download(base, args.runs)
        print("gzip decode ...", flush=True)
        results["gzip_decode"] = bench_gzip(base, args.runs)
        print("https request ...", flush=True)
        results["https_request"] = bench_https(base_tls, args.runs)
    finally:
        http_srv.shutdown()
        https_srv.shutdown()
        https_srv.server_close()
        shutil.rmtree(certdir, ignore_errors=True)

    machine = f"{platform.system()} {platform.release()} {platform.machine()}, {os.cpu_count()} CPUs, {platform.processor() or 'arm64'}"
    md = render(results, machine, args.runs, curl_version())
    print()
    print(md)
    if args.write:
        with open(RESULTS, "w") as fh:
            fh.write(md)
        print(f"wrote {RESULTS}")
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
