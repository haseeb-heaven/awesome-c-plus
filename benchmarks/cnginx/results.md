# cnginx benchmark results

Measured on **Apple M2, macOS 27.2.1 (arm64)**, cnginx 1.0.0 built with
`c+ build --release` (C+ 0.3.3-alpha, v0.3.3-alpha release build, 188,360-byte
binary). Reproduce with:

```bash
python3 benchmarks/cnginx/bench.py --seconds 2.0
```

## Method

* Both servers serve the same temporary document root on `127.0.0.1` over
  loopback; `cnginx` runs 4 worker threads (`worker_processes 4`), gzip on.
* The client is Python's `http.client` with one keep-alive connection per
  client thread, 2 seconds per workload, errors counted. The same client code
  runs against every server, so the comparison is client-bound in the same way
  for both.
* Workloads: `small_1conn` / `small_8conn` / `small_64conn` fetch a 1 KiB
  `small.html`; `large_100k_8conn` streams a 100 KiB binary; `gzip_text_8conn`
  requests a 64 KiB text file with `Accept-Encoding: gzip`;
  `proxy_passthrough_8conn` goes through `proxy_pass` to a Python
  `ThreadingHTTPServer` origin.
* Baseline: Python 3.15 stdlib `http.server.ThreadingHTTPServer` serving the
  same directory. **nginx itself is not installed on this machine**
  (`shutil.which("nginx")` → `None`), so no nginx number is reported here.

## Throughput

| Workload | cnginx req/s | cnginx MB/s | Python req/s | Python MB/s | cnginx vs Python |
| --- | ---: | ---: | ---: | ---: | ---: |
| `small_1conn` (1 KiB, 1 conn) | 2,293 | 2.27 | 489 | 0.48 | 4.69x |
| `small_8conn` (1 KiB, 8 conns) | 4,500 | 4.46 | 1,970 | 1.95 | 2.28x |
| `small_64conn` (1 KiB, 64 conns) | 7,514 | 7.45 | 4,244 | 4.21 | 1.77x |
| `large_100k_8conn` (100 KiB, 8 conns) | 3,521 | 343.8 | 2,637 | 257.5 | 1.34x |
| `gzip_text_8conn` (64 KiB text → gzip) | 1,559 | 0.39 (compressed) | — | — | — |
| `proxy_passthrough_8conn` (cginx → origin) | 928 | 0.92 | — | — | — |

Raw request counts (2.0 s each): cnginx 4,665 / 9,190 / 16,795 / 7,142 /
3,251 / 1,874 with **0 errors**; Python 980 / 3,971 / 8,539 / 5,291.

## Startup, memory, size

| Metric | Value |
| --- | ---: |
| Spawn → first HTTP 200 | 68.0 ms |
| Idle RSS after first request (master + 4 workers) | 23,776 KB (23.2 MB) |
| Release binary size | 188,360 bytes |

## Reading the numbers

* On a single keep-alive connection cnginx is **4.7x faster** than the Python
  server; the gap narrows as client threads add their own Python overhead
  (1.8x at 64 connections), which is expected with a Python load generator.
* Large-file streaming reaches ~344 MB/s (send loop reading 64 KiB chunks from
  the file); Python's `SimpleHTTPRequestHandler` reaches ~258 MB/s.
* Gzip responses are compressed per request from the cached file read (no
  compressed cache), so 64 KiB text costs ~1.56k req/s on 8 connections.
* The proxy opens a fresh upstream connection per request (no upstream
  keep-alive pool yet), which is why passthrough is ~928 req/s.
* Numbers vary a few percent between runs; the table is one 2-second run per
  workload on an otherwise idle machine.
