#!/usr/bin/env python3
"""Benchmark for clsp — Language Server Protocol framework in Modern C+.

Measures, on this machine:
  1. LSP request round-trip throughput: hover requests over a persistent stdio
     session on a ~60 KB JSON document (analysis is cached per document version,
     so this measures transport + dispatch + response serialization).
  2. Diagnostics latency: didChange (full text) -> publishDiagnostics on the
     same 60 KB document, so every edit re-analyzes the document.
  3. Batch JSON diagnostics throughput: `clsp check` on a generated 2 MB JSON
     file, compared against CPython's json.loads as a reference parser.
  4. Batch C+ diagnostics throughput: `clsp check` on a 100 KB C+ source.
  5. Process start-up (--version), binary size and peak RSS for a 2 MB check.

Run:  python3 benchmarks/clsp/bench.py            (from anywhere)
      python3 benchmarks/clsp/bench.py --quick    (fewer iterations)
"""

import json
import os
import platform
import resource
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "clsp"
BIN = PROJECT / "bin" / "clsp"
QUICK = "--quick" in sys.argv

HOVER_ITERS = 500 if QUICK else 3000
CHANGE_ITERS = 30 if QUICK else 100
CHECK_RUNS = 3 if QUICK else 7
PARSE_RUNS = 3 if QUICK else 7


def ensure_built():
    if not BIN.exists():
        subprocess.run(["bash", str(PROJECT / "build.sh"), "--release"], cwd=str(PROJECT), check=True)


class Client:
    def __init__(self):
        self.proc = subprocess.Popen(
            [str(BIN)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL
        )
        self.buf = b""
        self.next_id = 0

    def send(self, obj):
        body = json.dumps(obj, separators=(",", ":")).encode()
        self.proc.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.proc.stdin.flush()

    def _read_until(self, n):
        while len(self.buf) < n:
            chunk = self.proc.stdout.read1(65536)
            if not chunk:
                raise RuntimeError("clsp closed stdout")
            self.buf += chunk

    def read(self):
        while b"\r\n\r\n" not in self.buf:
            chunk = self.proc.stdout.read1(65536)
            if not chunk:
                raise RuntimeError("clsp closed stdout")
            self.buf += chunk
        header, rest = self.buf.split(b"\r\n\r\n", 1)
        length = None
        for line in header.decode().split("\r\n"):
            if line.lower().startswith("content-length:"):
                length = int(line.split(":", 1)[1])
        self._read_until(len(header) + 4 + length)
        body = self.buf[len(header) + 4: len(header) + 4 + length]
        self.buf = self.buf[len(header) + 4 + length:]
        return json.loads(body.decode())

    def request(self, method, params=None):
        self.next_id += 1
        rid = self.next_id
        msg = {"jsonrpc": "2.0", "id": rid, "method": method}
        if params is not None:
            msg["params"] = params
        self.send(msg)
        while True:
            r = self.read()
            if r.get("id") == rid and "method" not in r:
                return r

    def notify(self, method, params=None):
        msg = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            msg["params"] = params
        self.send(msg)

    def wait_notification(self, method):
        while True:
            r = self.read()
            if r.get("method") == method:
                return r

    def close(self):
        try:
            self.request("shutdown")
            self.notify("exit")
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()


def gen_json(bytes_target):
    parts = ["{"]
    size = 1
    i = 0
    while size < bytes_target:
        chunk = '  "record_%06d": {"id": %d, "name": "item-%06d", "active": %s, "score": %d.%d, "tags": ["alpha", "beta", "gamma"]},\n' % (
            i, i, i, "true" if i % 2 == 0 else "false", i % 100, i % 10,
        )
        parts.append(chunk)
        size += len(chunk)
        i += 1
    parts.append('  "tail": true\n}\n')
    return "".join(parts)


def child_cpu_ms():
    r = resource.getrusage(resource.RUSAGE_CHILDREN)
    return (r.ru_utime + r.ru_stime) * 1000.0


def median_ms(fn, runs):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        fn()
        times.append((time.perf_counter() - t0) * 1000.0)
    return statistics.median(times), min(times), max(times)


def peak_rss_kb(cmd):
    try:
        out = subprocess.run(["/usr/bin/time", "-l", *cmd], capture_output=True, text=True, timeout=120)
        for line in out.stderr.splitlines():
            if "maximum resident set size" in line:
                return int(line.strip().split()[0]) / (1024.0 * 1024.0)
    except Exception:
        pass
    return None


def machine_line():
    cpu = "unknown"
    try:
        cpu = subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], capture_output=True, text=True).stdout.strip() or cpu
    except Exception:
        pass
    mem = ""
    try:
        mem = subprocess.run(["sysctl", "-n", "hw.memsize"], capture_output=True, text=True).stdout.strip()
        mem = f", {int(mem) // (1024 ** 3)} GB RAM"
    except Exception:
        pass
    return f"{platform.system()} {platform.release()} {platform.machine()} — {cpu}{mem}, Python {platform.python_version()}"


def main():
    ensure_built()
    results = {}
    print(f"clsp benchmark — {machine_line()}")
    print(f"binary: {BIN} ({BIN.stat().st_size} bytes)")
    print(f"mode: {'quick' if QUICK else 'full'}")
    print()

    # 1 + 2: protocol benchmarks over a 60 KB JSON document
    doc = gen_json(60 * 1024)
    uri = "file:///bench/doc.json"
    c = Client()
    c.request("initialize", {"processId": None, "rootUri": None, "capabilities": {}})
    c.notify("initialized", {})
    c.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "json", "version": 1, "text": doc}})
    note = c.wait_notification("textDocument/publishDiagnostics")
    diag_count = len(note["params"]["diagnostics"])
    syms = c.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})["result"]

    # hover on a key on line 1, column 5 ("record_000000")
    params = {"textDocument": {"uri": uri}, "position": {"line": 1, "character": 5}}
    warm = c.request("textDocument/hover", params)
    assert warm.get("result"), "hover produced no result"
    t0 = time.perf_counter()
    for _ in range(HOVER_ITERS):
        c.request("textDocument/hover", params)
    elapsed = time.perf_counter() - t0
    rps = HOVER_ITERS / elapsed
    mean_us = elapsed / HOVER_ITERS * 1e6
    results["hover"] = {"requests": HOVER_ITERS, "seconds": elapsed, "req_per_s": rps, "mean_us": mean_us}
    print(f"[1] hover round-trip : {HOVER_ITERS} requests in {elapsed:.3f} s -> {rps:,.0f} req/s, mean {mean_us:.1f} µs/req")

    lat = []
    for i in range(CHANGE_ITERS):
        edited = doc.replace('"tail": true', '"tail": true, "rev": %d' % i, 1)
        t_start = time.perf_counter()
        c.notify("textDocument/didChange", {"textDocument": {"uri": uri, "version": i + 2},
                                            "contentChanges": [{"text": edited}]})
        note = c.wait_notification("textDocument/publishDiagnostics")
        lat.append((time.perf_counter() - t_start) * 1000.0)
        doc = edited
    lat_sorted = sorted(lat)
    p50 = statistics.median(lat)
    p95 = lat_sorted[min(len(lat_sorted) - 1, int(len(lat_sorted) * 0.95))]
    doc_bytes = len(doc.encode())
    results["didChange"] = {"edits": CHANGE_ITERS, "doc_bytes": doc_bytes, "p50_ms": p50, "p95_ms": p95,
                            "max_ms": max(lat), "mb_per_s": (doc_bytes / 1e6) / (p50 / 1000.0)}
    print(f"[2] didChange→diag   : {CHANGE_ITERS} full-text edits on {doc_bytes / 1024:.1f} KiB -> "
          f"p50 {p50:.2f} ms, p95 {p95:.2f} ms, max {max(lat):.2f} ms ({results['didChange']['mb_per_s']:.1f} MB/s)")
    print(f"    diagnostics: {diag_count}; document symbols: {len(syms)}")
    c.close()
    print()

    # 3: batch JSON diagnostics on a 2 MB file vs CPython json.loads
    with tempfile.TemporaryDirectory() as td:
        big = Path(td) / "big.json"
        big_text = gen_json(2 * 1024 * 1024)
        big.write_text(big_text)
        big_bytes = big.stat().st_size
        lines = big_text.count("\n")

        check_wall = []
        check_cpu = []
        for _ in range(CHECK_RUNS):
            c0 = child_cpu_ms()
            t0 = time.perf_counter()
            r = subprocess.run([str(BIN), "check", str(big)], capture_output=True)
            assert r.returncode == 0, r.stderr
            check_wall.append((time.perf_counter() - t0) * 1000.0)
            check_cpu.append(child_cpu_ms() - c0)
        data = big.read_bytes()

        loads_cpu = []
        for _ in range(PARSE_RUNS):
            t0 = time.perf_counter()
            json.loads(data)
            loads_cpu.append((time.perf_counter() - t0) * 1000.0)
        med_check = statistics.median(check_wall)
        cpu_check = statistics.median(check_cpu)
        med_loads = statistics.median(loads_cpu)
        rss_check = peak_rss_kb([str(BIN), "check", str(big)])
        results["json_check"] = {"bytes": big_bytes, "lines": lines, "median_ms": med_check, "cpu_median_ms": cpu_check,
                                 "min_ms": min(check_wall), "max_ms": max(check_wall),
                                 "mb_per_s": (big_bytes / 1e6) / (cpu_check / 1000.0),
                                 "cpython_loads_ms": med_loads, "ratio_vs_cpython": cpu_check / med_loads,
                                 "peak_rss_mib": rss_check}
        print(f"[3] clsp check JSON  : {big_bytes / 1e6:.2f} MB / {lines} lines -> CPU median {cpu_check:.1f} ms "
              f"(wall median {med_check:.1f} ms, min {min(check_wall):.1f}, max {max(check_wall):.1f}) "
              f"= {(big_bytes / 1e6) / (cpu_check / 1000.0):.1f} MB/s, {lines / (cpu_check / 1000.0):,.0f} lines/s (CPU time)")
        print(f"    CPython json.loads: median {med_loads:.1f} ms -> clsp check CPU is {cpu_check / med_loads:.2f}x "
              f"({'faster' if cpu_check < med_loads else 'slower'} incl. process start + symbol outline)")
        if rss_check:
            print(f"    peak RSS (check): {rss_check:,.1f} MiB")

    # 4: C+ diagnostics on a real source tree file (concatenate clsp's own sources)
    with tempfile.TemporaryDirectory() as td:
        src_files = sorted((PROJECT / "src").glob("*"))
        src = "\n".join(p.read_text() for p in src_files if p.suffix in (".cp", ".hp"))
        cp_file = Path(td) / "bundle.cp"
        cp_file.write_text(src)
        cp_bytes = len(src.encode())
        cp_lines = src.count("\n") + 1

        cp_wall = []
        cp_cpu = []
        for _ in range(CHECK_RUNS):
            c0 = child_cpu_ms()
            t0 = time.perf_counter()
            r = subprocess.run([str(BIN), "check", str(cp_file)], capture_output=True)
            assert r.returncode == 0, r.stderr.decode()[-500:]
            cp_wall.append((time.perf_counter() - t0) * 1000.0)
            cp_cpu.append(child_cpu_ms() - c0)
        med_cp = statistics.median(cp_wall)
        cpu_cp = statistics.median(cp_cpu)
        results["cplus_check"] = {"bytes": cp_bytes, "lines": cp_lines, "median_ms": med_cp, "cpu_median_ms": cpu_cp,
                                  "min_ms": min(cp_wall), "max_ms": max(cp_wall),
                                  "mb_per_s": (cp_bytes / 1e6) / (cpu_cp / 1000.0),
                                  "lines_per_s": cp_lines / (cpu_cp / 1000.0)}
        print(f"[4] clsp check C+    : {cp_bytes / 1024:.1f} KiB / {cp_lines} lines -> CPU median {cpu_cp:.1f} ms "
              f"(wall median {med_cp:.1f} ms, min {min(cp_wall):.1f}, max {max(cp_wall):.1f}) "
              f"= {cp_lines / (cpu_cp / 1000.0):,.0f} lines/s")

    # 5: start-up and size
    med_start, lo, hi = median_ms(lambda: subprocess.run([str(BIN), "--version"], capture_output=True, check=True), CHECK_RUNS)
    results["startup"] = {"median_ms": med_start, "min_ms": lo, "max_ms": hi, "binary_bytes": BIN.stat().st_size}
    print(f"[5] start-up         : --version median {med_start:.2f} ms; binary {BIN.stat().st_size:,} bytes")
    print()

    out_path = Path(__file__).resolve().parent / "results.json"
    out_path.write_text(json.dumps({"machine": machine_line(), "results": results}, indent=2) + "\n")
    print(f"wrote {out_path.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
