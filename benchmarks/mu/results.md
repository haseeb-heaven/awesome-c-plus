# mu benchmark results

Binary: `dist/mu/mu-macos-arm64`, built with `c+ build src/main.cp --release --no-werror`.

| Metric | mu (C+ release) | Python baseline |
| --- | ---: | ---: |
| Binary size | 140,432 B (137.1 KiB) | n/a (needs python3 + stdlib) |
| Cold start `--version` (median of 40) | 5.86 ms | 20.00 ms (`python3 -c pass`) |
| Cold start `--mock -p hi` end-to-end (median of 40) | 5.95 ms | 21.82 ms (equivalent Python script) |
| Cold start p95 | 6.71 ms | 25.88 ms |
| Mock stream 24 KB reply | 29.0 ms (0.8 MiB/s of text) | 21.3 ms |
| Peak RSS (one-shot mock) | 12048 KB | 13024 KB |

Measured with `python3 benchmarks/mu/bench.py` on Darwin arm64 (27.2.0), Python 3.15.3, 8 logical CPUs.

Notes:

- Cold start is wall time of a full subprocess run (fork/exec, dynamic link, program, exit).
- The mock source exercises the real SSE parser and token writer; it does not open sockets.
- Python baseline `py_mu_equiv.py` streams the same mock reply in 4-byte writes with no SSE parsing.
- Every timing is the median of 40 runs after warm caches.
