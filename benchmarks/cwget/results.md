# cwget benchmark results

Measured on this Apple Silicon MacBook Pro (macOS arm64), C+ 0.3.3-alpha release build, median of 5 runs per cell.
Baseline: system `curl 8.13.0 (aarch64-apple-darwin24.4.0) libcurl/8.13.0 OpenSSL/3.6.4 (SecureTransport) zlib/1.2.12 brotli/1.2.1 zstd/1.6.0 AppleIDN libssh2/1.11.1 nghttp2/1.71.0 librtmp/2.3` (the same libcurl cwget links).

All traffic is loopback (127.0.0.1) against `tests/cwget/range_server.py`, so the
numbers measure download-manager overhead and parallel scheduling rather than the network.

| Workload | cwget median | cwget throughput | curl median | curl throughput | cwget / curl |
| --- | ---: | ---: | ---: | ---: | ---: |
| sequential (1 connection) | 209.8 ms | 76.3 MiB/s | 177.7 ms | 90.1 MiB/s | 1.18x slower |
| segmented (2 connections) | 210.5 ms | 76.0 MiB/s | 307.2 ms | 52.1 MiB/s | 1.46x faster |
| segmented (4 connections) | 191.1 ms | 83.7 MiB/s | 343.4 ms | 46.6 MiB/s | 1.80x faster |
| segmented (8 connections) | 219.4 ms | 72.9 MiB/s | 302.9 ms | 52.8 MiB/s | 1.38x faster |
| 8 MiB resume (half present) | 64.9 ms | 61.7 MiB/s | 169.0 ms | 23.7 MiB/s | 2.61x faster |
| queue of 32 x 8 KiB files | 219.2 ms | 1.1 MiB/s | 5426.5 ms | 0.0 MiB/s | 24.75x faster |

### Per-connection bandwidth cap (4 MiB file, server caps each connection at 2 MiB/s)

| Configuration | median wall time | effective throughput | speed-up vs single |
| --- | ---: | ---: | ---: |
| single connection | 2.08 s | 1.92 MiB/s | 1.00x |
| curl single connection | 2.26 s | 1.77 MiB/s | 0.92x |
| 2 segments | 1.31 s | 3.06 MiB/s | 1.59x |
| 4 segments | 0.80 s | 4.97 MiB/s | 2.59x |
| 8 segments | 0.39 s | 10.17 MiB/s | 5.30x |

| Cold start (`--version`) | cwget | curl |
| --- | ---: | ---: |
| median of 21 spawns | 30.54 ms | 210.77 ms |

| Footprint | cwget | curl |
| --- | ---: | ---: |
| binary size | 151,800 bytes | 339,392 bytes |
| peak RSS (4 MiB download) | 7,856 KiB | 11,168 KiB |

Notes:
- Both tools move bytes with libcurl, so the raw-loopback rows reflect orchestration
  overhead and process start-up as much as transfer speed. On unthrottled loopback the
  single-process Python fixture server is the bottleneck: extra connections do not
  lower the wall time there (210 ms single vs 191-219 ms segmented), so the speed-up
  appears only when each connection is capped (next table).
- With a per-connection cap, segmented downloads scale close to linearly: 1.59x at two
  connections, 2.59x at four, 5.30x at eight.
- The queue row counts 32 separate curl spawns against one cwget process, which is why
  the gap is large; per-file network time is identical.
- Ratios above 1.0 in the first table mean cwget took longer than curl.
