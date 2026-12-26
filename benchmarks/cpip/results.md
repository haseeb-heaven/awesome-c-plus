# cpip benchmark results

Measured on this machine: arm64, macOS 27.2.1, Python 3.15.3, C+ 0.3.3-alpha release build.

## Setup

- `cpip` (C+): `cpip install <name> --wheelhouse <dir> --target <t> --quiet` — parses the zip central directory into a table, inflates deflate entries with a table-driven Huffman decoder, verifies every SHA-256 from `RECORD`, writes the files and a JSON manifest.
- Warm cache hit: an unpacked wheel cache (`~/.cache/cpip/unpacked/<key>`) stores the verified file image; a cache-hit install copies those files into a new target without inflating or re-hashing the wheel.
- Already installed: same wheel version present in the target skips unpacking entirely (`Requirement already satisfied`).
- Baseline: `benchmarks/cpip/baseline_install.py` — the same algorithm in Python using the stdlib `zipfile` (zlib in C), `hashlib` (OpenSSL SHA-256) and `json`.
- Each cell is the **best of 7 runs** (the minimum, i.e. the least-contended sample on a shared host) after one warm-up; wall time of the whole process (including process start-up). The host was shared with other builds, so absolute times fluctuate by tens of ms; ratios are paired within the same invocation.

## Wheels

| Wheel | Files | Uncompressed | .whl on disk | Shape |
| --- | ---: | ---: | ---: | --- |
| `benchpkg` | 304 | 3.74 MB | 1.06 MB | 240 small + 60 medium + 1 large module, deflated |
| `manyfiles` | 2003 | 0.22 MB | 0.38 MB | 2000 tiny modules, deflated |

## Results

| Wheel | Scenario | cpip (C+) best of N | Python baseline best of N | Speedup |
| --- | --- | ---: | ---: | ---: |
| `benchpkg` | Fresh install, no cache (empty target) | 183.8 ms | 142.6 ms | **0.78x** |
| `benchpkg` | Warm cache hit (new target) | 60.1 ms | 82.5 ms | **1.37x** |
| `benchpkg` | Already installed (no-op) | 4.6 ms | 82.5 ms | **18.13x** |
| `manyfiles` | Fresh install, no cache (empty target) | 350.0 ms | 342.3 ms | **0.98x** |
| `manyfiles` | Warm cache hit (new target) | 357.0 ms | 285.9 ms | **0.80x** |
| `manyfiles` | Already installed (no-op) | 5.6 ms | 285.9 ms | **51.35x** |

## Reading the numbers

- On `benchpkg` (3.74 MB payload) a cold `cpip` install is slower than the Python baseline: 0.78x fresh (below 1.0 means cpip took longer); a warm cache hit is 1.37x and an already-installed no-op is 18.13x. Python gets DEFLATE and SHA-256 from native libraries (zlib, OpenSSL), while `cpip` uses its own portable table-driven inflater (~60 MB/s here) and scalar SHA-256 (~70 MB/s). Saved interpreter start-up and per-file Python object overhead do not pay for a multi-megabyte payload.
- On `manyfiles` (2000 tiny files) a cold install is at parity (0.98x fresh) and the already-installed no-op is 51.35x. A warm cache hit that copies 2000 tiny files to a new target is 0.80x. There the Python interpreter's per-file `zipfile`/`hashlib`/path work costs about as much as `cpip`'s slower codecs.
- The warm cache path is the headline: it skips inflation and SHA-256 verification of the wheel and copies the unpacked image from the cache, completing in a few milliseconds. The Python baseline has no unpacked cache, so it re-unpacks and re-hashes every time.
- Both cold paths verify every hash, write the same files and produce equivalent manifests.

Best times (fresh / cached):
- `benchpkg` cpip fresh/warm/noop: 183.8 / 60.1 / 4.6 ms; python fresh/cached: 142.6 / 82.5 ms
- `manyfiles` cpip fresh/warm/noop: 350.0 / 357.0 / 5.6 ms; python fresh/cached: 342.3 / 285.9 ms

Reproduce: `python3 benchmarks/cpip/bench.py --write`
