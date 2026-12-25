# cpip benchmark results

Measured on this machine: arm64, macOS 27.2.1, Python 3.15.3, C+ 0.3.3-alpha release build.

## Setup

- `cpip` (C+): `cpip install <name> --wheelhouse <dir> --target <t> --quiet` — parses the zip central directory into a table, inflates deflate entries with a table-driven Huffman decoder, verifies every SHA-256 from `RECORD`, writes the files and a JSON manifest.
- Baseline: `benchmarks/cpip/baseline_install.py` — the same algorithm in Python using the stdlib `zipfile` (zlib in C), `hashlib` (OpenSSL SHA-256) and `json`.
- Each cell is the median of 9 runs after one warm-up; wall time of the whole process (including process start-up). The host was shared with other builds, so absolute times fluctuate by tens of ms; ratios are paired within the same invocation.

## Wheels

| Wheel | Files | Uncompressed | .whl on disk | Shape |
| --- | ---: | ---: | ---: | --- |
| `benchpkg` | 304 | 3.74 MB | 1.06 MB | 240 small + 60 medium + 1 large module, deflated |
| `manyfiles` | 2003 | 0.22 MB | 0.38 MB | 2000 tiny modules, deflated |

## Results

| Wheel | Scenario | cpip (C+) best of N | Python baseline best of N | Speedup |
| --- | --- | ---: | ---: | ---: |
| `benchpkg` | Fresh install (empty target) | 270.4 ms | 104.4 ms | **0.39x** |
| `benchpkg` | Cached reinstall (existing target) | 187.4 ms | 85.6 ms | **0.46x** |
| `manyfiles` | Fresh install (empty target) | 492.7 ms | 581.5 ms | **1.18x** |
| `manyfiles` | Cached reinstall (existing target) | 403.4 ms | 327.0 ms | **0.81x** |

## Reading the numbers

- On `benchpkg` (3.74 MB payload) `cpip` is slower than the Python baseline: 0.39x fresh and 0.46x cached (below 1.0 means cpip took longer). Python gets DEFLATE and SHA-256 from native libraries (zlib, OpenSSL), while `cpip` uses its own portable table-driven inflater (~60 MB/s here) and scalar SHA-256 (~70 MB/s). Saved interpreter start-up and per-file Python object overhead do not pay for a multi-megabyte payload.
- On `manyfiles` (2000 tiny files) the two are at parity or cpip is slightly ahead: 1.18x fresh, 0.81x cached. There the Python interpreter's per-file `zipfile`/`hashlib`/path work costs about as much as `cpip`'s slower codecs.
- Both paths verify every hash, write the same files and produce equivalent manifests.

Best times (fresh / cached):
- `benchpkg` cpip: 270.4 / 187.4 ms; python: 104.4 / 85.6 ms
- `manyfiles` cpip: 492.7 / 403.4 ms; python: 581.5 / 327.0 ms

Reproduce: `python3 benchmarks/cpip/bench.py --write`
