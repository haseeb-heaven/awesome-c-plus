#!/usr/bin/env python3
"""Reproducible benchmark for cnginx vs Python's stdlib HTTP server.

Measures, on this machine:
  * static keep-alive throughput (small file, 1 and 8 connections)
  * large-file throughput (100 KiB, 8 connections)
  * gzip-encoded response throughput (64 KiB text)
  * reverse-proxy passthrough throughput (cginx -> origin)
  * spawn -> first-response latency and idle RSS

Usage: python3 benchmarks/cnginx/bench.py [--seconds 2.0] [--json out.json]

Both servers serve the same directory over the same loopback interface; the
client is the same Python keep-alive http.client loop for every run.
"""
import argparse
import http.client
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cnginx" / "bin" / "cnginx"
DIST = ROOT / "apps" / "cnginx" / "dist" / "cnginx-macos-arm64"


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def wait_port(port, proc, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        if proc.poll() is not None:
            raise RuntimeError("server exited: " + (proc.stderr.read() or b"").decode(errors="replace"))
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return
        except OSError:
            time.sleep(0.02)
    raise RuntimeError("port did not open")


def make_site(root: Path):
    (root / "small.html").write_text("<html><body><h1>hello</h1>" + "x" * 1000 + "</body></html>")
    (root / "big.bin").write_bytes(b"\xa5" * (100 * 1024))
    (root / "text.txt").write_text(("The quick brown fox jumps over the lazy dog. " * 1400))
    (root / "index.html").write_text("<h1>home</h1>")


class Load:
    def __init__(self, port, path, conns, seconds, headers=None, body_check=True, timeout=10):
        self.port = port
        self.path = path
        self.conns = conns
        self.seconds = seconds
        self.headers = headers or {}
        self.body_check = body_check
        self.timeout = timeout
        self.count = 0
        self.bytes = 0
        self.errors = 0
        self.stop_flag = False
        self.lock = threading.Lock()
        self.ready = threading.Barrier(conns)
        self.threads = [threading.Thread(target=self._worker) for _ in range(conns)]

    def _worker(self):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=self.timeout)
        local_n = 0
        local_b = 0
        try:
            self.ready.wait()
            while not self.stop_flag:
                c.request("GET", self.path, headers=self.headers)
                r = c.getresponse()
                data = r.read()
                if r.status != 200:
                    with self.lock:
                        self.errors += 1
                    break
                local_n += 1
                local_b += len(data)
        except Exception:
            with self.lock:
                self.errors += 1
        finally:
            c.close()
            with self.lock:
                self.count += local_n
                self.bytes += local_b

    def run(self):
        for t in self.threads:
            t.start()
        t0 = time.time()
        time.sleep(self.seconds)
        self.stop_flag = True
        for t in self.threads:
            t.join()
        dt = time.time() - t0
        return {
            "conns": self.conns,
            "requests": self.count,
            "req_per_s": round(self.count / dt, 1),
            "mb_per_s": round(self.bytes / dt / (1024 * 1024), 2),
            "errors": self.errors,
            "elapsed": round(dt, 3),
        }


class QuietHandler(SimpleHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a):
        pass


def start_python_server(root: Path, port: int):
    handler = lambda *a, **kw: QuietHandler(*a, directory=str(root), **kw)  # noqa: E731
    httpd = ThreadingHTTPServer(("127.0.0.1", port), handler)
    httpd.daemon_threads = True
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    return httpd


def rss_kb(pid):
    try:
        out = subprocess.run(["ps", "-o", "rss=", "-p", str(pid)], capture_output=True, text=True, check=True).stdout.strip()
        return int(out.split()[0])
    except Exception:
        return -1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=2.0)
    ap.add_argument("--json", default="")
    args = ap.parse_args()
    if not BIN.exists():
        subprocess.run(["bash", str(ROOT / "apps" / "cnginx" / "build.sh")], check=True, cwd=ROOT / "apps" / "cnginx")

    tmp = Path(tempfile.mkdtemp(prefix="cnginx-bench-"))
    site = tmp / "site"
    site.mkdir()
    make_site(site)
    port = free_port()
    py_port = free_port()
    up_port = free_port()
    conf = tmp / "cnginx.conf"
    conf.write_text(f"""
worker_processes 4;
events {{ worker_connections 256; }}
http {{
  gzip on;
  gzip_min_length 256;
  gzip_level 6;
  gzip_types text/plain text/html application/json;
  access_log off;
  keepalive_timeout 30s;
  upstream origin {{ server 127.0.0.1:{py_port}; }}
  server {{
    listen 127.0.0.1:{port};
    root {site};
    location /proxy/ {{ proxy_pass http://origin/; }}
  }}
}}
""")
    proc = subprocess.Popen([str(BIN), "-c", str(conf)], cwd=str(tmp), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    t_start = time.time()
    wait_port(port, proc)
    first = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    first.request("GET", "/small.html")
    first.getresponse().read()
    first.close()
    cold_start_ms = (time.time() - t_start) * 1000.0
    time.sleep(0.3)
    idle_rss = rss_kb(proc.pid)

    pyhttpd = start_python_server(site, py_port)
    results = {"cnginx": {}, "python_http_server": {}}

    def run_suite(server_port, key):
        r = {}
        r["small_1conn"] = Load(server_port, "/small.html", 1, args.seconds).run()
        r["small_8conn"] = Load(server_port, "/small.html", 8, args.seconds).run()
        r["small_64conn"] = Load(server_port, "/small.html", 64, args.seconds).run()
        r["large_100k_8conn"] = Load(server_port, "/big.bin", 8, args.seconds).run()
        if key == "cnginx":
            r["gzip_text_8conn"] = Load(server_port, "/text.txt", 8, args.seconds, {"Accept-Encoding": "gzip"}).run()
            r["proxy_passthrough_8conn"] = Load(server_port, "/proxy/small.html", 8, args.seconds).run()
        results[key] = r

    run_suite(port, "cnginx")
    run_suite(py_port, "python_http_server")

    results["meta"] = {
        "spawn_to_first_response_ms": round(cold_start_ms, 1),
        "idle_rss_kb": idle_rss,
        "binary_bytes": DIST.stat().st_size if DIST.exists() else BIN.stat().st_size,
        "nginx_installed": shutil.which("nginx") is not None,
        "seconds_per_run": args.seconds,
    }
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
    pyhttpd.shutdown()
    shutil.rmtree(tmp, ignore_errors=True)

    print(json.dumps(results, indent=2))
    if args.json:
        Path(args.json).write_text(json.dumps(results, indent=2))
    # compact comparison table
    print("\n| workload | cnginx req/s | Python req/s | ratio |")
    print("| --- | ---: | ---: | ---: |")
    for k in ["small_1conn", "small_8conn", "small_64conn", "large_100k_8conn"]:
        c = results["cnginx"][k]["req_per_s"]
        p = results["python_http_server"][k]["req_per_s"]
        print(f"| {k} | {c:,.0f} | {p:,.0f} | {c / p:.2f}x |")
    for k in ["gzip_text_8conn", "proxy_passthrough_8conn"]:
        print(f"| {k} | {results['cnginx'][k]['req_per_s']:,.0f} | n/a | n/a |")


if __name__ == "__main__":
    main()
