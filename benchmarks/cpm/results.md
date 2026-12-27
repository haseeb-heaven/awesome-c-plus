# cpm benchmark results

Measured on this machine with `python3 benchmarks/cpm/bench.py` (default:
250-package registry with 3 versions each, 7 runs, medians).

- Host: Haseeb's MacBook Pro — Apple M2 (8 cores), 8 GB RAM, macOS 27.2.1 arm64
- Compiler: C+ 0.4.0-alpha, `--release --default --no-sanitize`
- Binary: `apps/cpm/bin/cpm`, 175,040 bytes
- Date: 2026-12-27

## Headline: dependency resolution

`cpm resolve` is compared end to end against `benchmarks/cpm/reference_resolver.py`,
a small Python implementation of the same backtracking resolver (same index,
same semver ranges, same result — the benchmark asserts both produce identical
version maps). Both are invoked as fresh subprocesses, so process startup, JSON
index parsing, resolution and lockfile writing are all included.

| Workload | Original — Python reference (s) | C+ cpm (s) | Verdict |
| --- | ---: | ---: | --- |
| Resolve 250-package registry (750 versions, 250 resolved, 7-run median) | 0.0464 | 0.00940 | C+ faster 4.9x |

Run-to-run spread (7 runs each):

| Run | cpm (s) | reference (s) |
| ---: | ---: | ---: |
| 1 | 0.00920 | 0.0600 |
| 2 | 0.00819 | 0.0538 |
| 3 | 0.0128 | 0.0403 |
| 4 | 0.00940 | 0.0464 |
| 5 | 0.00968 | 0.0492 |
| 6 | 0.0140 | 0.0420 |
| 7 | 0.00896 | 0.0405 |

The synthetic registry is a DAG: every package depends on the previous one with
`^1.0.0`, and every fifth package adds a second constraint
`>=1.0.0, <2.0.0` on the package two steps back. The root manifest requires the
top six packages, which resolves all 250. cpm's win comes from doing the JSON
parse, semver matching, backtracking search and lockfile write in native code
with no interpreter start-up.

## Secondary: package packing

`cpm pack` builds a deterministic `.tar.gz` (ustar + gzip) of a synthetic
package (121 files: `cplus.json`, 60 `.cp` sources, 60 headers) and is compared
with system `tar -czf` on the same files:

| Workload | Baseline `tar -czf` (s) | C+ cpm (s) | Notes |
| --- | ---: | ---: | --- |
| Pack 121 files | 0.0682 | 0.0101 | cpm writes ustar headers directly and gzips in-process |

cpm's archive is smaller here (7,972 B vs 14,449 B) because the synthetic
files are highly repetitive and cpm writes no extended pax headers or
directory entries; this is a like-for-like functional pack, not a claim about
arbitrary inputs.

## What the numbers include

- **resolve**: process start-up, reading `index.json` (250 packages × 3
  versions = 750 entries), semver range parsing, backtracking search with
  transitive dependencies, writing `cplus.lock` with integrity hashes.
- **pack**: process start-up, reading 121 files, building ustar headers and
  padding, gzip compression, SHA-256 of the finished archive.

## Reproduce

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
apps/cpm/build.sh --release
python3 benchmarks/cpm/bench.py            # human-readable table
python3 benchmarks/cpm/bench.py --json out.json
```
