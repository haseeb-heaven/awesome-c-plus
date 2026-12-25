# ccurl benchmark results

Measured on **Darwin 27.2.0 arm64, 8 CPUs, arm** — ccurl 1.0.0 (OpenSSL 4.1.1 1 Dec 2026, zlib 1.2.12) (C+ 0.3.3-alpha release build) vs **curl 8.7.1 (x86_64-apple-darwin26.0) libcurl/8.7.1 (SecureTransport) LibreSSL/3.3.6 zlib/1.2.12 nghttp2/1.69.0** (baseline).
Method: `python3 benchmarks/ccurl/bench.py --runs 11` against the local `tests/ccurl/http_test_server.py` server on 127.0.0.1; each number is the median of the runs after 3 warm-ups. Both tools write the body to `/dev/null`.

| Workload | ccurl (C+) | curl (baseline) | ccurl / curl |
| --- | --- | --- | --- |
| Single request `/hello`, one CLI invocation (median) | **15.5 ms** (min 11.9, max 28.8) | **17.4 ms** (min 12.4, max 32.9) | 0.89x |
| Keep-alive batch, 100 requests in one process (total) | **36.8 ms** (0.37 ms/req) | **51.0 ms** (0.51 ms/req) | 0.72x |
| Download 16 MiB plain body | **29.9 ms**, 534 MB/s | **28.2 ms**, 567 MB/s | 1.06x |
| Gzip decode 4 MiB (`--compressed`) | **91.5 ms**, 44 MB/s | **56.3 ms**, 71 MB/s | 1.62x |
| HTTPS `/hello`, one CLI invocation (median, self-signed `-k`) | **23.8 ms** (min 14.9, max 51.4) | **55.6 ms** (min 26.2, max 307.4) | 0.43x |

Ratio is ccurl time / curl time (below 1.00 means ccurl is faster; above 1.00 means ccurl is slower).

## How to reproduce

```sh
cd apps/ccurl && ./build.sh
cd ../.. && python3 benchmarks/ccurl/bench.py --runs 15 --write
```

## Notes

- Both programs are separate OS processes per invocation, so single-request
  latency includes process start, dynamic linking (OpenSSL/zlib) and TCP setup.
- The keep-alive batch is where connection reuse shows: ccurl opens one TCP
  connection for all 100 requests; curl uses its own connection cache.
- Caveat: `/usr/bin/curl` on this machine is an **x86_64** build running under
  Rosetta 2 on Apple Silicon and uses the system SecureTransport backend, while
  ccurl is a native arm64 binary linking OpenSSL 4.1.1. The ccurl < curl ratios
  are therefore not a pure code-vs-code comparison; the per-invocation numbers
  (start-up + TLS context) are the ones most affected. Re-run against a native
  arm64 curl to compare like-for-like.
- TLS 1.3 handshake cost also differs by backend and is reported, not hidden.
- Numbers are from one Apple Silicon machine; treat ratios as indicative, not
  a general performance claim.

