#!/usr/bin/env python3
"""Benchmark cprometheus: exposition parser, TSDB append, PromQL queries and
end-to-end scrape/query latency, with a Python baseline parser.

Usage:
    python3 benchmarks/cprometheus/bench.py [--write] [--samples 200000] [--series 500] [--queries 200]

--write refreshes benchmarks/cprometheus/results.md with the measured numbers.
No network access is needed: target and exporter run on 127.0.0.1.
"""
import argparse
import http.server
import json
import os
import platform
import re
import socket
import socketserver
import statistics
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cprometheus"
BIN = PROJECT / "bin" / "cprometheus"
RESULTS = Path(__file__).resolve().parent / "results.md"


def ensure_binary():
    if BIN.exists():
        return
    subprocess.run(["bash", "build.sh"], cwd=PROJECT, check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def gen_exposition(nseries, per_series):
    lines = ["# TYPE bench_metrics gauge\n"]
    for k in range(per_series):
        for i in range(nseries):
            lines.append(
                f'bench_metrics{{idx="{i}",job="bench",instance="host:9100"}} {(i + k) % 1000}.{k % 1000:03d}\n'
            )
    return "".join(lines)


SAMPLE_RE = re.compile(r'^([a-zA-Z_:][a-zA-Z0-9_:]*)(?:\{([^}]*)\})?\s+(\S+)(?:\s+(\S+))?$')
LABEL_RE = re.compile(r'([a-zA-Z_][a-zA-Z0-9_]*)\s*=\s*"((?:\\.|[^"\\])*)"')


def py_parse_exposition(text):
    """A straightforward Python reference parser (same grammar subset)."""
    samples = 0
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        m = SAMPLE_RE.match(line)
        if not m:
            raise ValueError(f"bad line: {line[:60]}")
        labels = {}
        if m.group(2):
            for lm in LABEL_RE.finditer(m.group(2)):
                labels[lm.group(1)] = lm.group(2)
        float(m.group(3))
        samples += 1
    return samples


class ExporterHandler(http.server.BaseHTTPRequestHandler):
    counter = 0

    def log_message(self, *a):
        pass

    def do_GET(self):
        ExporterHandler.counter += 1
        n = ExporterHandler.counter
        body = (
            '# HELP http_requests_total Total requests\n'
            '# TYPE http_requests_total counter\n'
            f'http_requests_total{{method="GET"}} {n * 10}\n'
            f'http_requests_total{{method="POST"}} {n * 3}\n'
            f'temp_c{{room="lab"}} {20 + n}\n'
        ).encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/plain; version=0.0.4")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


class ExporterServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def http_json(url):
    with urllib.request.urlopen(url, timeout=5) as r:
        return json.loads(r.read().decode())


def measure_engine(samples, nseries, nqueries, runs=3):
    results = []
    for _ in range(runs):
        r = subprocess.run([str(BIN), "bench", "--samples", str(samples),
                            "--series", str(nseries), "--queries", str(nqueries)],
                           capture_output=True, text=True, check=True, timeout=300)
        results.append(json.loads(r.stdout))
    med = {}
    for key in ["samples_generated", "series", "exposition_bytes", "parse_ms",
                "parse_samples_per_sec", "parse_mb_per_sec", "append_ms",
                "append_samples_per_sec", "append_series"]:
        med[key] = statistics.median(r[key] for r in results)
    med["queries"] = []
    for i in range(len(results[0]["queries"])):
        q = results[0]["queries"][i]
        med["queries"].append({
            "query": q["query"],
            "avg_us": statistics.median(r["queries"][i]["avg_us"] for r in results),
            "best_us": statistics.median(r["queries"][i]["best_us"] for r in results),
            "result_size": q["result_size"],
        })
    return med


def measure_python_baseline(samples, nseries, per_series, runs=3):
    text = gen_exposition(nseries, per_series)
    rates = []
    ms = []
    for _ in range(runs):
        t0 = time.perf_counter()
        n = py_parse_exposition(text)
        dt = time.perf_counter() - t0
        assert n == samples
        ms.append(dt * 1000)
        rates.append(n / dt)
    return {
        "samples": samples,
        "bytes": len(text),
        "median_ms": statistics.median(ms),
        "samples_per_sec": statistics.median(rates),
        "mb_per_sec": statistics.median(rates) * len(text) / samples / (1024 * 1024),
    }


def measure_e2e():
    exp_port = free_port()
    httpd = ExporterServer(("127.0.0.1", exp_port), ExporterHandler)
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    cp_port = free_port()
    logf = tempfile.NamedTemporaryFile(prefix="cprom-bench-", suffix=".log", delete=False)
    proc = subprocess.Popen(
        [str(BIN), "serve", "--listen", f"127.0.0.1:{cp_port}",
         "--target", f"127.0.0.1:{exp_port}", "--scrape-interval", "200ms",
         "--scrape-timeout", "1s", "--retention-points", "500"],
        stdout=logf, stderr=subprocess.STDOUT)
    base = f"http://127.0.0.1:{cp_port}"
    out = {}
    try:
        t0 = time.perf_counter()
        while True:
            try:
                if http_json(base + "/api/v1/query?query=up")["data"]["result"]:
                    if http_json(base + "/api/v1/query?query=up")["data"]["result"][0]["value"][1] == "1":
                        break
            except Exception:
                pass
            if time.perf_counter() - t0 > 10:
                raise RuntimeError("cprometheus did not become ready")
            time.sleep(0.02)
        out["first_scrape_ms"] = (time.perf_counter() - t0) * 1000
        time.sleep(1.2)

        def timed_queries(expr, n=100):
            url = base + "/api/v1/query?query=" + urllib.parse.quote(expr)
            # warm-up
            http_json(url)
            times = []
            for _ in range(n):
                q0 = time.perf_counter()
                http_json(url)
                times.append((time.perf_counter() - q0) * 1000)
            return {"avg_ms": statistics.mean(times), "p50_ms": statistics.median(times),
                    "min_ms": min(times)}

        out["query_selector"] = timed_queries("http_requests_total")
        out["query_sum_by"] = timed_queries("sum by (job) (http_requests_total)")
        out["query_rate"] = timed_queries("rate(http_requests_total[1m])")
        now = time.time()
        url = (base + "/api/v1/query_range?" + urllib.parse.urlencode(
            {"query": "http_requests_total", "start": now - 1.5, "end": now, "step": "100ms"}))
        q0 = time.perf_counter()
        for _ in range(50):
            doc = http_json(url)
        out["range_avg_ms"] = (time.perf_counter() - q0) * 1000 / 50
        out["range_points"] = len(doc["data"]["result"][0]["values"]) if doc["data"]["result"] else 0

        # RSS of the server process (macOS/Linux `ps -o rss=`)
        try:
            rss_kb = int(subprocess.run(["ps", "-o", "rss=", "-p", str(proc.pid)],
                                        capture_output=True, text=True).stdout.strip() or 0)
        except Exception:
            rss_kb = 0
        out["rss_mb"] = rss_kb / 1024.0

        # standalone parse throughput including process startup
        text_path = tempfile.mktemp(prefix="cprom-bench-", suffix=".txt")
        with open(text_path, "w") as f:
            f.write(gen_exposition(200, 50))  # 10,000 samples
        times = []
        for _ in range(3):
            q0 = time.perf_counter()
            subprocess.run([str(BIN), "parse", text_path, "--format", "json"],
                           capture_output=True, check=True)
            times.append((time.perf_counter() - q0) * 1000)
        out["cli_parse_10k_ms"] = statistics.median(times)
        os.unlink(text_path)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        logf.close()
        os.unlink(logf.name)
        httpd.shutdown()
        httpd.server_close()
    return out


def machine_info():
    try:
        model = subprocess.run(["sysctl", "-n", "hw.model"], capture_output=True,
                               text=True).stdout.strip()
    except Exception:
        model = ""
    return {
        "system": platform.system(),
        "release": platform.release(),
        "machine": platform.machine(),
        "processor": platform.processor() or model,
        "python": platform.python_version(),
    }


def render(engine, baseline, e2e, info, samples, nseries, nqueries):
    lines = []
    lines.append("# cprometheus — benchmark results\n")
    lines.append("Measured on this machine, no network access (all servers bind 127.0.0.1).\n")
    lines.append(f"- Machine: {info['system']} {info['release']} ({info['machine']}), "
                 f"{info['processor'] or 'Apple Silicon'}")
    lines.append(f"- Python baseline: CPython {info['python']}")
    lines.append(f"- Workload: {samples:,} exposition samples across {nseries} series "
                 f"({int(engine['exposition_bytes']):,} bytes), {nqueries} query iterations per query")
    lines.append("- C+ compiler: `c+ 0.3.3-alpha`, `--release --sanitize=none` (default safe mode kept)\n")
    lines.append("Reproduce: `python3 benchmarks/cprometheus/bench.py --write`\n")
    lines.append("## Parser throughput\n")
    lines.append("| Implementation | Samples/s | Throughput | Time for workload |")
    lines.append("| --- | ---: | ---: | ---: |")
    lines.append(f"| **cprometheus (C+)** | **{engine['parse_samples_per_sec']:,.0f}** | "
                 f"**{engine['parse_mb_per_sec']:.2f} MB/s** | {engine['parse_ms']:.1f} ms |")
    lines.append(f"| Python reference parser | {baseline['samples_per_sec']:,.0f} | "
                 f"{baseline['mb_per_sec']:.2f} MB/s | {baseline['median_ms']:.1f} ms |")
    speed = engine["parse_samples_per_sec"] / baseline["samples_per_sec"] if baseline["samples_per_sec"] else 0
    lines.append("")
    lines.append(f"C+ parser is **{speed:.2f}x** the Python reference parser here "
                 f"(median of 3 runs each).")
    lines.append("")
    lines.append("## TSDB ingestion (in-process append)\n")
    lines.append("| Metric | Value |")
    lines.append("| --- | ---: |")
    lines.append(f"| Samples appended | {samples:,} |")
    lines.append(f"| Series interned | {int(engine['append_series'])} |")
    lines.append(f"| Append rate | **{engine['append_samples_per_sec']:,.0f} samples/s** "
                 f"({engine['append_ms']:.1f} ms) |")
    lines.append("")
    lines.append("## PromQL query latency (in-process, engine only)\n")
    lines.append("| Query | Avg µs/query | Best µs/query | Result size |")
    lines.append("| --- | ---: | ---: | ---: |")
    for q in engine["queries"]:
        lines.append(f"| `{q['query']}` | {q['avg_us']:.1f} | {q['best_us']:.1f} | {q['result_size']} |")
    lines.append("")
    lines.append("## End-to-end (HTTP API on 127.0.0.1)\n")
    lines.append("| Metric | Value |")
    lines.append("| --- | ---: |")
    lines.append(f"| First scrape after launch | {e2e['first_scrape_ms']:.1f} ms |")
    lines.append(f"| Instant selector query (round trip) | {e2e['query_selector']['avg_ms']:.2f} ms avg "
                 f"({e2e['query_selector']['p50_ms']:.2f} ms p50, {e2e['query_selector']['min_ms']:.2f} ms min) |")
    lines.append(f"| `sum by (job)` query | {e2e['query_sum_by']['avg_ms']:.2f} ms avg |")
    lines.append(f"| `rate(...[1m])` query | {e2e['query_rate']['avg_ms']:.2f} ms avg |")
    lines.append(f"| `query_range` ({e2e['range_points']} points) | {e2e['range_avg_ms']:.2f} ms avg |")
    lines.append(f"| Server RSS after workload | {e2e['rss_mb']:.1f} MB |")
    lines.append(f"| `parse` CLI on 10,000 samples (incl. process start) | {e2e['cli_parse_10k_ms']:.1f} ms |")
    lines.append("")
    lines.append("## Notes\n")
    lines.append("- The Python baseline is a simple line/regex reference parser of the same "
                 "grammar subset (`float()` + label regex), not a production Prometheus parser.")
    lines.append("- No Prometheus server binary (`prometheus`/`promtool`) is installed on this "
                 "machine, so the comparison is against the Python reference only.")
    lines.append("- `query_range` timing includes an HTTP connection per request (the server "
                 "closes connections after each response).")
    lines.append("")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--samples", type=int, default=200000)
    ap.add_argument("--series", type=int, default=500)
    ap.add_argument("--queries", type=int, default=200)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()
    ensure_binary()
    nseries = min(args.series, 1024)
    per_series = max(2, args.samples // nseries)
    samples = nseries * per_series
    print(f"engine benchmark: {samples} samples / {nseries} series / {args.queries} query iterations...")
    engine = measure_engine(samples, nseries, args.queries)
    print("python baseline...")
    baseline = measure_python_baseline(samples, nseries, per_series)
    print("end-to-end HTTP...")
    e2e = measure_e2e()
    info = machine_info()
    report = render(engine, baseline, e2e, info, samples, nseries, args.queries)
    data = {"engine": engine, "python_baseline": baseline, "e2e": e2e, "machine": info}
    print(json.dumps(data, indent=2))
    if args.write:
        RESULTS.write_text(report)
        print(f"wrote {RESULTS}")
    else:
        print("\n" + report)


if __name__ == "__main__":
    main()
