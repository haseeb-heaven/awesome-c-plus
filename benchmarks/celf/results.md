# celf benchmarks

Measured on this Apple Silicon MacBook Pro (Apple M2, macOS 27.2.1 arm64) with
`python3 benchmarks/celf/bench.py`, 21 runs per command (11 for the writer and
`--selftest`). Wall time is the median of end-to-end process runs around the
release binary; the machine was shared with other build jobs, so the min–max
spread is shown alongside the median. Nothing here is estimated.

- Binary: `apps/celf/bin/celf` — 167,528 bytes (release)
- Fixture: `tests/celf/fixtures/uq-linux-x86_64` — 796,136 bytes, a real Linux
  CI build from this repository: x86-64 PIE, dynamically linked, 44 sections,
  15 segments, 1,922 `.symtab` symbols, 221 `.dynsym` symbols, 1,283 relocations.
- Throughput = fixture size / median time (process start-up included).

| Command | Median ms | Min–Max ms | Throughput |
| --- | ---: | ---: | ---: |
| `header` | 11.81 | 6.49–28.10 | 67.4 MB/s |
| `info` | 9.20 | 6.01–18.97 | 86.5 MB/s |
| `sections` | 9.43 | 6.79–18.15 | 84.4 MB/s |
| `segments` | 9.54 | 6.68–67.17 | 83.4 MB/s |
| `symbols` | 9.19 | 7.46–37.34 | 86.6 MB/s |
| `symbols --dyn` | 8.51 | 5.62–23.57 | 93.6 MB/s |
| `relocs` | 9.21 | 6.57–46.95 | 86.4 MB/s |
| `relocs --dyn` | 8.39 | 5.02–20.65 | 94.9 MB/s |
| `dynamic` | 12.96 | 5.80–30.69 | 61.4 MB/s |
| `notes` | 16.34 | 6.31–46.93 | 48.7 MB/s |
| `strings --min 8` | 32.51 | 20.76–78.71 | 24.5 MB/s |
| `dump .text 4 KiB` | 9.52 | 6.71–22.52 | 83.6 MB/s |
| `lookup main` | 7.67 | 5.90–21.98 | 103.8 MB/s |
| `check` | 11.72 | 5.44–23.90 | 67.9 MB/s |

Writer and self-test:

| Operation | Median ms | Output |
| --- | ---: | --- |
| `write exec --arch x86_64` | 9.38 | 4,656-byte static ELF64 executable |
| `write obj --arch x86_64` | 9.34 | 832-byte relocatable object |
| `--selftest` | 17.87 | 33 checks |

## Peak RSS (`wait4` rusage, KiB)

| Process | Peak RSS |
| --- | ---: |
| `celf header` | 2,576 |
| `celf symbols` | 2,944 |
| `celf relocs` | 2,896 |
| `celf check` | 2,576 |
| `objdump -h` (baseline) | 3,408 |

## Baseline comparison

The baseline is the system Apple LLVM `objdump` (21.0.0) on the same fixture,
listed with the same section header table.

| Metric | `objdump -h` | `celf sections` | `celf` / baseline |
| --- | ---: | ---: | ---: |
| Median wall time | 87.14 ms | 9.43 ms | 0.11x (faster) |
| Peak RSS | 3,408 KiB | 2,576 KiB (header parse; sections uses ~2.9 MiB) | 0.76–0.85x |
| Binary size | 200,560 bytes | 167,528 bytes | 0.84x |

`file(1)` identified the same fixture in 82.97 ms median (55.32–138.01 ms) on
this shared machine; `celf info` reports the format, type, machine,
interpreter, needed libraries and table counts in 9.20 ms.

Both `objdump` and `file` are large general-purpose tools; the comparison is
about this class of inspection work on one ELF, not a claim that celf replaces
them. `celf` is **slower** than `file` only for plain `strings` scans of the
whole 796 KB file (24.5 MB/s), because it scans byte-by-byte through the entire
file rather than using vectorised search.
