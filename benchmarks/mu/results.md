# mu benchmark results

Binary: `dist/mu-macos-arm64`, built with `c+ build src/main.cp --release --no-werror`.

| Metric | mu (C+ release) | Python baseline |
| --- | ---: | ---: |
| Binary size | 318,416 B (311.0 KiB) | n/a (needs python3 + stdlib) |
| Cold start `--version` (median of 40) | 2.67 ms | 16.69 ms (`python3 -c pass`) |
| Cold start `--mock -p hi` end-to-end (median of 40) | 2.79 ms | 17.89 ms (equivalent Python script) |
| Cold start p95 | 3.52 ms | 27.66 ms |
| Mock stream 24 KB reply | 113.2 ms (0.2 MiB/s of text) | 16.9 ms |
| Peak RSS (one-shot mock) | 2032 KB | 12928 KB |

Measured with `python3 benchmarks/mu/bench.py` on Darwin arm64 (27.2.0), Python 3.15.3, 8 logical CPUs.

Notes:

- Cold start is wall time of a full subprocess run (fork/exec, dynamic link, program, exit).
- The mock source exercises the real SSE parser and token writer; it does not open sockets.
- Python baseline `py_mu_equiv.py` streams the same mock reply in 4-byte writes with no SSE parsing.
- Every timing is the median of 40 runs after warm caches.
