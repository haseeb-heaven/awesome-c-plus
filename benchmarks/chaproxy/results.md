# chaproxy benchmark results

Measured on **Apple M2 (macOS arm64)**, C+ `0.3.3-alpha` release build
(`--release --default --no-werror --sanitize=none`), 2026-12-26.
Reproduce with `python3 benchmarks/chaproxy/bench.py` (writes `results.json`).

The benchmark runs three repeats of each workload and reports the median run.
The machine was shared with other build jobs during the measurement, so the
absolute numbers move between runs (observed range: direct 3.8k–6.4k req/s,
chaproxy 1.7k–2.4k req/s, TCP relay 66–650 MiB/s); the table below is the
saved `results.json` from the last run.

## HTTP reverse proxy vs direct upstream

Workload: 8 keep-alive client threads × 250 `GET /bench` requests (2000
requests) against a Python HTTP upstream that echoes a small JSON document.
The baseline talks to the same upstream directly over a keep-alive connection;
the proxy run balances over two copies of that upstream.

| Scenario | req/s | p50 ms | p95 ms | p99 ms | errors |
| --- | ---: | ---: | ---: | ---: | ---: |
| direct upstream (baseline) | 5611.8 | 0.601 | 2.419 | 4.316 | 0 |
| chaproxy, round-robin over 2 upstreams | 1769.4 | 1.333 | 7.286 | 79.365 | 0 |

chaproxy is **3.17× slower** than the direct baseline on this workload. The
overhead is the proxy itself (HTTP/1.1 parse, header rewrite, response framing)
plus the extra loopback hop; upstream connections are pooled and reused
(`upstream_keepalive` is on by default), so the gap is not connection setup.
It is still slower than nginx-class proxies, which do this work with sendfile
and a smaller parse path.

Binary size: **218,568 bytes**. RSS after the HTTP run: **5,808 KB**
(verified with `ps -o rss=`).

## Failover cost

4 keep-alive clients × 100 requests. "Healthy single upstream" serves one
healthy upstream. "Dead-first with retries" puts a closed port first in the
round-robin pool with `retries 1`: every request that lands on the dead
upstream fails to connect and is retried on the live one, and the proxy still
answers every request with 200.

| Scenario | req/s | p95 ms | retries recorded |
| --- | ---: | ---: | ---: |
| healthy single upstream | 3611.8 | 1.812 | 0 |
| dead upstream + live upstream, `retries 1` | 761.9 | 35.461 | 660 / 1200 requests |

## TCP relay throughput

16 MiB echo round-trip over one connection (256 KiB blocks), median of three
runs, against a Python echo server:

| Path | Throughput | Time | Bytes echoed |
| --- | ---: | ---: | ---: |
| direct to echo server | 296.1 MiB/s | 0.054 s | 16,777,216 |
| through chaproxy (TCP mode) | 276.3 MiB/s | 0.058 s | 16,777,216 |

TCP mode adds ~7 % overhead on this loopback echo workload; RSS while relaying
16 MiB: 7,600 KB.

## Health checks

Covered by the end-to-end suite (`tests/chaproxy/test_chaproxy_health.py`):
an upstream returning HTTP 500 is ejected after two failed probes
(`unhealthy_threshold 2`) and receives no traffic; when it starts answering
200 again it is restored after two passing probes (`healthy_threshold 2`).
Probes run on the same poll loop as traffic, so they never block requests.
