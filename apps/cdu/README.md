# cdu — Modern C+ port of Blood `bdu` 0.1.3

`cdu` is a disk-usage analyzer written in Modern C+ that follows Blood's `bdu 0.1.3`
command line and output. It scans directory trees (apparent or on-disk block sizes, hardlink
deduplication), prints ranked views and a compact JSON summary, and matches the Blood binary's
bytes.

![cdu terminal session](../../docs/screenshots/cdu/session.png)

## Why C+

The port is 135 KB against the Blood original's 1.35 MB and matches its output digest on the
benchmark corpus with about two-thirds of the resident memory. The scanner is built from C+
classes (`BduOptions`, `BduScanner`, `EntryTable`, `InodeSet`) plus the shared
`cli_common.hp` helpers.

## Build and run

```sh
bash apps/cdu/build.sh            # macOS / Linux -> bin/cdu, dist/cdu-macos-arm64
apps/cdu/bin/cdu -a -h src        # ranked view, apparent sizes, human units
```

Windows: `build.ps1` builds `bin/cdu.exe` with the C+ Windows SDK (not run on Windows here).

## Usage

```sh
cdu -a -h src            # apparent sizes, human-readable ranked view
cdu --json src           # compact structured JSON summary
cdu --flat -a .          # single ranked list of dirs and files
cdu -a -s -c .           # GNU du style totals plus grand total
cdu -d 2 .               # limit depth
cdu --min-bytes 1M .     # only entries >= 1 MiB
cdu -E '*.log' -a .      # exclude glob
```

**Sizes and totals:** `-a/--apparent`, `-b`, `-k`, `-m`, `-B/--block-size`,
`-s/--summarize`, `-c/--total`, `-S/--separate-dirs`, `--inodes`, `--time`,
`-h/--human-readable`, `--si`.

**Filtering and traversal:** `-d/--max-depth`, `--min-bytes`, `-t` (threshold, signed),
`-E/--exclude`, `-l/--count-links`, `-H`/`-L`/`-P`, `-x/--one-file-system`,
`--exclude-caches`, `--exclude-kernfs`, `-r/--read-only`, `--no-tui`, `-j/--threads`
(accepted; the summarize path walks subtrees in parallel).

**Output:** default ranked view, `--flat`, `--json`, `--paths-only`, `-0/--print0`,
`--top`, `--sort size|name|count`, `-h/--help`, `-V/--version`.

Not supported (exit 2 with a message): `--tree`, `--by-ext`, `-o/--export-json`,
`-f/--import-file`, and the interactive TUI.

## Tests

```sh
python3 -m pytest tests/cdu -q
```

Runs the shared `tests/cli-ports/run_cli_tests.sh` suite with `ONLY=cdu` (106 end-to-end checks
covering apparent/disk sizes, hardlink dedupe, thresholds, JSON output and escaping, human
units, symlinks, permission failures and error paths) and checks the version line.

## The original it ports

[anomalyco/blood — apps/bdu](https://github.com/anomalyco/blood/tree/dev/apps/bdu), release
`bdu 0.1.3` (published macOS-arm64 binary used as the comparison baseline).

## Fidelity

Ported: apparent and block-size accounting, hardlink deduplication, `-s`/`-c` GNU-style lines,
the ranked/JSON/paths views, filtering and exit codes.

Gaps: no interactive TUI or deletion, no `--tree`, `--by-ext`, ncdu import/export; only the summarize path runs subtrees in parallel
(`-j` is accepted).

## Benchmark

Digest-checked against Blood `bdu 0.1.3` on the same generated corpus by
`benchmarks/cli-ports/bench.py`: both binaries produce the same SHA-256 output before timing
(see [`benchmarks/cdu/results.md`](../../benchmarks/cdu/results.md) and the combined
[`benchmarks/cli-ports/results.md`](../../benchmarks/cli-ports/results.md)).

| Binary | Bytes |
| --- | ---: |
| Blood bdu 0.1.3 (`bdu`) | 1,351,088 |
| C+ `cdu` | 136,832 (0.10x) |

Workload: `bdu --apparent -s tree` — output SHA-256
`79dbf964ea5b9466b3b62bc1bc1631a78a5469b9f724c57bb4e32dd0e85e495f` (identical for Blood and C+).

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 10.12 ms | 8.92 ms | 1.13x faster |
| Peak RSS | 3,488 KiB | 2,112 KiB | 0.61x |
| Binary size | 1,351,088 bytes | 136,832 bytes | 0.10x |

Measured on this Apple Silicon MacBook Pro (macOS arm64), median of 41 end-to-end process runs (host was sharing CPU with other builds, so sub-millisecond work differences are noise-dominated).
