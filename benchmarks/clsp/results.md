# clsp — LSP framework benchmark

Measured on this Apple Silicon MacBook Pro (Darwin 27.2.0 arm64 — Apple M2, 8 GB RAM) with the
C+ v0.3.3-alpha `--release` build (`apps/clsp/bin/clsp`, **218,040 bytes**, `--sanitize=none`,
`--default` mode). Script: [`bench.py`](bench.py) (`python3 benchmarks/clsp/bench.py`), raw
output: [`results.json`](results.json).

The machine runs several concurrent workstreams, so *wall* medians drift between runs. The
stable figures are the **CPU-time medians** (child user+sys time via
`getrusage(RUSAGE_CHILDREN)`) for batch `check`; protocol numbers are medians from the recorded
run below. Every number here is from that run, not an estimate.

## Headline numbers

| Workload | Measured result |
| --- | --- |
| LSP `textDocument/hover` round-trip (3,000 requests over one stdio session, 61 KiB JSON doc, cached analysis) | **6,318 req/s**, mean 158 µs per request |
| `textDocument/didChange` (full text) → `publishDiagnostics` on 61.1 KiB JSON (100 edits, re-analysis each time) | p50 **7.51 ms**, p95 63.6 ms (8.3 MB/s at p50) |
| `clsp check` on 2.10 MB / 16,950-line generated JSON (push diagnostics + symbol outline) | CPU median **126.9 ms** (wall median 389.7 ms, min 238.7, max 547.6) = **16.5 MB/s**, 133,595 lines/s; peak RSS **84.3 MiB** |
| CPython 3.15 `json.loads` on the same 2.10 MB file (reference parser) | median **91.0 ms** → clsp `check` is **1.39x slower** (includes process start, duplicate-key scan and the symbol/key outline) |
| `clsp check` on 174.3 KiB / 4,973-line C+ source (concatenated `apps/clsp/src/*`) | CPU median **11.2 ms** (wall median 18.2 ms) = **443k lines/s**, 15.9 MB/s |
| Process start-up (`clsp --version`) | median **6.2 ms** (wall, shared machine) |

## Method

- **Protocol benchmarks** run one persistent `clsp` process over real `Content-Length` stdio
  framing: `initialize`, `didOpen` a generated 60 KiB JSON document, then the measured requests.
  Hover hits a key whose analysis is computed once and cached per document version, so the
  number measures the framework fast path (framing, JSON-RPC dispatch, JSON parse/serialize,
  response write) rather than re-analysis.
- **`didChange` benchmark** changes one field per edit and waits for the
  `textDocument/publishDiagnostics` notification; that path re-parses and rebuilds the symbol
  and key index for the whole document on every edit (full sync, plus one generated edit).
- **Batch `check` benchmarks** time the real process end to end. Because the lab machine is
  shared, CPU time (`ru_utime + ru_stime` of the child) is reported as the stable metric next to
  the wall median and range.
- **CPython baseline** is `json.loads` on the same bytes, measured in-process (median of 7
  runs). It is a parsing reference only — CPython's parser builds a DOM but does not produce
  diagnostics, a symbol outline or hover metadata.

## Notes and honest limits

- The JSON analyzer builds key references, node paths and a symbol outline (capped at 5,000
  symbols) eagerly so hover/definition/references are O(document) lookups without a second
  pass. On the 2.10 MB file that is 152k key references and 228k node references and most of
  the 84 MiB peak RSS.
- clsp `check` is **slower** than CPython `json.loads` on JSON (1.39x in the recorded run) and
  does more work per byte; the C+ analyzer is a structural pass, not the C+ compiler, so the
  C+ throughput is not comparable to a compiler front-end.
- No LSP framework baseline exists in the showcase roadmap for clsp; the comparison above is
  the reference-parser comparison named in the project brief.
- Run-to-run variance on protocol latency follows machine load (hover throughput measured
  between 3,300 and 11,600 req/s across runs; 6,318 req/s is the recorded run).
