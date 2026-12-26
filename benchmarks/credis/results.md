# credis benchmark results

Measured on Haseeb's MacBook Pro (Apple Silicon, arm64, macOS 27.2.1) on
2026-12-26 with `python3 benchmarks/credis/bench.py`. Both servers were driven
by the **same** official `redis-benchmark` binary with identical flags:

```
redis-benchmark -t set,get,incr,lpush,lpop,sadd,hset,zadd \
                -n 100000 -c 50 -P 16 -q
```

Reference server: `redis-server 8.12.2` (Homebrew). credis 1.0.0.
Numbers are the **median of 3 full runs**; each run measured both servers
back-to-back. The device was under heavy external load during the runs (load
average 40–60 on 10 cores, other C+ builds running), so absolute throughput is
lower than on an idle machine and run-to-run variance is high. Ratios are the
meaningful column.

## redis-benchmark (100k requests per workload, 50 clients, 16-deep pipelining)

| Workload | credis (ops/s) | redis-server (ops/s) | credis / redis |
| --- | ---: | ---: | ---: |
| SET | 116414 | 205761 | 0.57x |
| GET | 126743 | 152439 | 0.83x |
| INCR | 89286 | 146843 | 0.61x |
| LPUSH | 96432 | 180180 | 0.54x |
| LPOP | 110619 | 102459 | 1.08x |
| SADD | 78186 | 114943 | 0.68x |
| HSET | 82237 | 100100 | 0.82x |
| ZADD | 125471 | 138889 | 0.90x |

credis is **slower** than redis-server on most workloads (0.54x–0.90x); `LPOP`
came out ahead by 8% in this noisy run, which is within the run-to-run spread.
Both servers are single-event-loop and the gap is the expected cost of a
scalar `poll()` loop with a per-command function pointer dispatch and no
epoll/kqueue batching, versus Redis's tuned event loop.

## Single-connection Python probe

A pure-Python client on one connection: 2000 sequential PING round-trips
(median / p95 in microseconds) and 20k SETs sent 1024-deep pipelined.

| Metric | credis | redis-server |
| --- | ---: | ---: |
| PING median latency (µs) | 22.33 | 25.40 |
| PING p95 latency (µs) | 104.21 | 189.67 |
| pipelined SET (ops/s) | 344839 | 175805 |

At tiny payloads/single connection the two are indistinguishable — both are
dominated by syscall round-trips inside the same event loop. The pipelined SET
number favours credis in this loaded run; on a quieter pass the same probe
measured redis faster (1.0–1.7M ops/s vs 0.5–0.6M ops/s), so treat this row as
noise-dominated, not a claim.

## How to reproduce

```bash
# from the repository root (needs redis-server + redis-benchmark for the comparison)
python3 benchmarks/credis/bench.py
python3 benchmarks/credis/bench.py --n 200000 --clients 50 --pipeline 32 --json out.json
```

`bench.py` starts credis on an ephemeral port (and a throwaway redis-server if
the tools are installed), runs the comparison above, then the Python latency
probe, and stops both servers. If `redis-benchmark` or `redis-server` is not
installed it prints only the credis latency probe and skips the comparative
table.

## Functional conformance (in addition to speed)

`tests/credis/test_redis_cli.py` sends the same command stream to credis and to
redis-server 8.12.2 (strings, lists, hashes, sets, sorted sets, keyspace,
transactions, expiry, error replies) and compares every reply; all differential
suites pass on this machine.
