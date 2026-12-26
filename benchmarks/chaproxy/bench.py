#!/usr/bin/env python3
"""chaproxy benchmark: measured on this machine (Apple Silicon, arm64).

Scenarios
  1. HTTP reverse proxy throughput + latency (keep-alive client) through
     chaproxy (2-upstream weighted round-robin) vs talking to the Python
     upstream directly (baseline, also keep-alive).
  2. HTTP failover cost: the first upstream refuses connections, retries=1;
     same request stream compared with an all-healthy pool.
  3. TCP relay throughput: 16 MiB echo round-trip through chaproxy TCP mode
     vs the echo server directly.
  4. Footprint: release binary size and chaproxy RSS while serving.

Run from this folder:  python3 bench.py   (writes results.json)
"""
import http.client
import json
import os
import socket
import statistics
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tests", "chaproxy"))
import helpers as H  # noqa: E402

BIN = H.BIN


def median_run(runs):
    """Pick the median run by throughput so a single noisy repeat does not
    dominate the reported number."""
    ordered = sorted(runs, key=lambda r: r["req_per_s"])
    return ordered[len(ordered) // 2]


def percentile(values, p):
    if not values:
        return 0.0
    ordered = sorted(values)
    k = (len(ordered) - 1) * (p / 100.0)
    f = int(k)
    c = min(f + 1, len(ordered) - 1)
    if f == c:
        return ordered[f]
    return ordered[f] + (ordered[c] - ordered[f]) * (k - f)


def http_load(port, path, nclients, nreq, warmup=25):
    """Keep-alive client threads; returns requests/s and latency percentiles."""
    latencies = [0.0] * (nclients * nreq)
    errors = [0]
    lock = threading.Lock()

    def worker(idx):
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        local = []
        try:
            for _ in range(warmup):
                conn.request("GET", path)
                resp = conn.getresponse()
                resp.read()
            for i in range(nreq):
                t0 = time.perf_counter()
                conn.request("GET", path)
                resp = conn.getresponse()
                resp.read()
                dt = (time.perf_counter() - t0) * 1000.0
                if resp.status != 200:
                    with lock:
                        errors[0] += 1
                local.append(dt)
        except Exception:
            with lock:
                errors[0] += 1
        finally:
            conn.close()
        with lock:
            latencies[idx * nreq:(idx + 1) * nreq] = local

    threads = [threading.Thread(target=worker, args=(i,)) for i in range(nclients)]
    start = time.perf_counter()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    elapsed = time.perf_counter() - start
    total = nclients * nreq
    return {
        "requests": total,
        "errors": errors[0],
        "elapsed_s": round(elapsed, 3),
        "req_per_s": round(total / elapsed, 1),
        "p50_ms": round(percentile(latencies, 50), 3),
        "p95_ms": round(percentile(latencies, 95), 3),
        "p99_ms": round(percentile(latencies, 99), 3),
        "mean_ms": round(statistics.mean(latencies), 3),
    }


class BenchEcho:
    """Minimal blocking echo server (no per-chunk prefix) for the TCP bench."""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(16)
        self.port = self.sock.getsockname()[1]
        self.addr = "127.0.0.1:%d" % self.port
        self._stop = False
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        self.sock.settimeout(0.2)
        while not self._stop:
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            threading.Thread(target=self._echo, args=(conn,), daemon=True).start()

    def _echo(self, conn):
        try:
            while True:
                data = conn.recv(262144)
                if not data:
                    break
                conn.sendall(data)
        except OSError:
            pass
        finally:
            conn.close()

    def close(self):
        self._stop = True
        try:
            self.sock.close()
        except OSError:
            pass


def tcp_roundtrip(port, payload, block=262144, timeout=30):
    s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
    try:
        s.settimeout(timeout)
        received = [0]

        def reader():
            while received[0] < len(payload):
                data = s.recv(block)
                if not data:
                    break
                received[0] += len(data)

        t = threading.Thread(target=reader)
        t.start()
        start = time.perf_counter()
        view = memoryview(payload)
        for off in range(0, len(payload), block):
            s.sendall(view[off:off + block])
        t.join()
        elapsed = time.perf_counter() - start
        return received[0], elapsed
    finally:
        s.close()


def rss_kb(pid):
    try:
        out = subprocess.check_output(["ps", "-o", "rss=", "-p", str(pid)], text=True)
        return int(out.strip())
    except Exception:
        return -1


def main():
    H.ensure_built()
    results = {"binary_bytes": os.path.getsize(BIN), "cpu": "Apple Silicon arm64"}
    try:
        results["cpu_model"] = subprocess.check_output(
            ["sysctl", "-n", "machdep.cpu.brand_string"], text=True).strip()
    except Exception:
        results["cpu_model"] = "unknown"

    up_a = H.Upstream("a")
    up_b = H.Upstream("b")

    # ---- 1. HTTP proxy vs direct upstream --------------------------------
    nclients, nreq = 8, 250
    repeats = 3
    direct = median_run([http_load(up_a.port, "/bench", nclients, nreq)
                         for _ in range(repeats)])

    port = H.free_port()
    stats_port = H.free_port()
    cfg = H.make_config(
        port,
        [{"name": "app", "servers": [up_a.addr, up_b.addr]}],
        stats_port=stats_port,
        extra_lines=["health_check_interval_ms 0"])
    proxy = H.ProxyProc(cfg, port=port)
    try:
        proxied = median_run([http_load(port, "/bench", nclients, nreq)
                              for _ in range(repeats)])
        proxied_rss = rss_kb(proxy.proc.pid)
    finally:
        proxy.stop()
    results["http_direct"] = direct
    results["http_proxy_2upstreams"] = proxied
    results["http_slowdown"] = round(proxied["elapsed_s"] / direct["elapsed_s"], 2)
    results["proxy_rss_kb_after_http_bench"] = proxied_rss

    # ---- 2. failover cost -------------------------------------------------
    live = H.Upstream("live")
    dead = H.dead_port()
    port2 = H.free_port()
    stats2 = H.free_port()
    cfg2 = H.make_config(
        port2,
        [{"name": "app", "servers": ["127.0.0.1:%d" % dead, live.addr]}],
        retries=1, stats_port=stats2,
        extra_lines=["health_check_interval_ms 0"])
    proxy2 = H.ProxyProc(cfg2, port=port2)
    try:
        failover = median_run([http_load(port2, "/bench", 4, 100, warmup=10)
                               for _ in range(repeats)])
        st = proxy2.stats(stats2)
        retries = st["requests"]["retries"]
    finally:
        proxy2.stop()
    port3 = H.free_port()
    cfg3 = H.make_config(
        port3, [{"name": "app", "servers": [live.addr]}], retries=1,
        extra_lines=["health_check_interval_ms 0"])
    proxy3 = H.ProxyProc(cfg3, port=port3)
    try:
        healthy = median_run([http_load(port3, "/bench", 4, 100, warmup=10)
                              for _ in range(repeats)])
    finally:
        proxy3.stop()
    results["failover_with_dead_first"] = failover
    results["healthy_single_upstream"] = healthy
    results["failover_retries_recorded"] = retries

    # ---- 3. TCP relay throughput -----------------------------------------
    echo = BenchEcho()
    port4 = H.free_port()
    cfg4 = H.make_config(
        port4, [{"name": "echo", "servers": [echo.addr]}], mode="tcp", routes=[],
        extra_lines=["health_check_interval_ms 0"])
    proxy4 = H.ProxyProc(cfg4, port=port4)
    payload = os.urandom(16 * 1024 * 1024)
    try:
        direct_runs = []
        proxy_runs = []
        n_direct = n_proxy = 0
        for _ in range(3):
            cnt, dt = tcp_roundtrip(echo.port, payload)
            n_direct = cnt
            direct_runs.append(dt)
            cnt, dp = tcp_roundtrip(port4, payload)
            n_proxy = cnt
            proxy_runs.append(dp)
        direct_runs.sort()
        proxy_runs.sort()
        t_direct = direct_runs[1]
        t_proxy = proxy_runs[1]
        tcp_rss = rss_kb(proxy4.proc.pid)
    finally:
        proxy4.stop()
        echo.close()
    mib = len(payload) / (1024.0 * 1024.0)
    results["tcp_relay"] = {
        "payload_mib": round(mib, 1),
        "direct_mib_per_s": round(mib / t_direct, 1),
        "proxy_mib_per_s": round(mib / t_proxy, 1),
        "direct_seconds": round(t_direct, 3),
        "proxy_seconds": round(t_proxy, 3),
        "direct_bytes_echoed": n_direct,
        "proxy_bytes_echoed": n_proxy,
        "proxy_rss_kb": tcp_rss,
    }

    up_a.close()
    up_b.close()
    live.close()

    with open(os.path.join(HERE, "results.json"), "w") as f:
        json.dump(results, f, indent=2)

    print("chaproxy benchmark (%s)" % results["cpu_model"])
    print("binary: %d bytes" % results["binary_bytes"])
    print()
    print("HTTP (8 keep-alive clients x 250 requests, /bench JSON echo)")
    print("  %-26s %9s %8s %8s %8s %8s" % ("scenario", "req/s", "p50 ms", "p95 ms",
                                             "p99 ms", "errors"))
    for label, r in (("direct upstream", direct), ("chaproxy rr 2 upstreams", proxied)):
        print("  %-26s %9.1f %8.3f %8.3f %8.3f %8d" % (
            label, r["req_per_s"], r["p50_ms"], r["p95_ms"], r["p99_ms"], r["errors"]))
    print("  slowdown vs direct: %.2fx   proxy RSS after run: %d KB" % (
        results["http_slowdown"], proxied_rss))
    print()
    print("Failover (4 clients x 100 requests, dead upstream + live upstream)")
    print("  healthy single upstream : %8.1f req/s  p95 %.3f ms" % (
        healthy["req_per_s"], healthy["p95_ms"]))
    print("  dead-first with retries : %8.1f req/s  p95 %.3f ms  (retries recorded: %d)" % (
        failover["req_per_s"], failover["p95_ms"], retries))
    print()
    print("TCP relay (16 MiB echo round-trip)")
    print("  direct : %7.1f MiB/s (%s)" % (results["tcp_relay"]["direct_mib_per_s"],
                                          results["tcp_relay"]["direct_seconds"]))
    print("  proxy  : %7.1f MiB/s (%s)   RSS %d KB" % (
        results["tcp_relay"]["proxy_mib_per_s"], results["tcp_relay"]["proxy_seconds"],
        tcp_rss))
    print()
    print("wrote", os.path.join(HERE, "results.json"))


if __name__ == "__main__":
    main()
