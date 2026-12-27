# cfd — Modern C+ port of Blood `bfd` 0.1.5

`cfd` is an `fd`-compatible file finder written in Modern C+ that follows Blood's
`bfd 0.1.5` command line. It traverses directories, applies ignore files, filters by name,
extension, type, size, depth and modification time, and prints results the same way the Blood
binary does.

![cfd terminal session](../../docs/screenshots/cfd/session.png)

## Why C+

The port is 118 KB against the Blood original's 1.6 MB and matches its output digest on the
benchmark corpus with less than half the resident memory. Options, matching and traversal are
C+ classes (`BfdOptions`, `BfdMatcher`, `BfdFinder`) sharing `cli_common.hp` helpers.

## Build and run

```sh
bash apps/cfd/build.sh             # macOS / Linux -> bin/cfd, dist/cfd-macos-arm64
apps/cfd/bin/cfd 'main' src        # find files matching a pattern
```

Windows: `build.ps1` builds `bin/cfd.exe` with the C+ Windows SDK (not run on Windows here).

## Usage

```sh
cfd                            # every path under .
cfd 'fn main' compiler         # pattern, one root
cfd -e blood -t f              # files with a .blood extension
cfd -d 3 -t d                  # directories, three levels down
cfd -H -I -t f                 # hidden files, no ignore files
cfd -S +1m -t f                # files of at least 1 MB
cfd --changed-within 2h -e rs  # recently modified
cfd -0 -t f alpha .            # NUL-delimited output
```

**Matching:** regex by default with a literal fast path, `--exact`, `--regex`, `--literal`,
`-F/--fixed-strings`, `-i/--case-insensitive`, `-s/--case-sensitive`, `-g/--glob`,
`-p/--full-path`.

**Filters:** `-e/--extension` (repeatable), `-t/--type` (`f d l x e s p b c`, repeatable),
`-d/--max-depth`, `--min-depth`, `--exact-depth`, `-S/--size` (repeatable; `50b`, `+1k`,
`-2m`), `--changed-within` / `--changed-before` (`Ns`, `Nmin`, `Nh`, `Nd`, `Nw`,
`Nmo`, `Ny`), `-E/--exclude`, `-H/--hidden`, `-u/--unrestricted`, `-I/--no-ignore`,
`.gitignore` handling, `-L/--dereference`, `--no-follow`.

**Output:** `-0/--print0`, `-a/--absolute-path`, `--relative-path`, `-1`,
`--max-results`, `-q/--quiet`, `--has-results`, `--show-errors`, `-j/--threads`
(accepted; subtrees are walked in parallel automatically), `-h/--help`, `-V/--version`.

Exit codes: 0 after a search, 1 for `-q`/`--has-results` with no match, 2 for a bad command
line or an unsupported flag (for example `--format`, `-x`/`-X` exec, `--color`, `--owner`).

## Tests

```sh
python3 -m pytest tests/cfd -q
```

Runs the shared `tests/cli-ports/run_cli_tests.sh` suite with `ONLY=cfd` (116 end-to-end checks
over a fixture tree covering extensions, types, sizes, time filters, exclude globs, ignore
rules, print0, max results and error paths) and checks the version line.

## The original it ports

[anomalyco/blood — apps/bfd](https://github.com/anomalyco/blood/tree/dev/apps/bfd), release
`bfd 0.1.5` (published macOS-arm64 binary used as the comparison baseline).

## Fidelity

Ported: smart-case matching, literal fast path, the filter and output surface listed above,
`.gitignore` handling, symlink handling, and the exit-code contract.

Gaps: `-j` is accepted but directory subtrees are always walked in parallel (up to 8 workers); no `--format` template, `-x`/`-X`
exec, `--color` highlighting, `--hyperlink` or `--tracked` (those flags exit 2). Directory
apparent sizes are reported as 0 to match Blood; hardlinks are counted on first encounter.

## Benchmark

Digest-checked against Blood `bfd 0.1.5` on the same generated corpus by
`benchmarks/cli-ports/bench.py`: both binaries produce the same SHA-256 output before timing
(see [`benchmarks/cfd/results.md`](../../benchmarks/cfd/results.md) and the combined
[`benchmarks/cli-ports/results.md`](../../benchmarks/cli-ports/results.md)).

| Binary | Bytes |
| --- | ---: |
| Blood bfd 0.1.5 (`bfd`) | 1,599,088 |
| C+ `cfd` | 137,216 (0.09x) |

Workload: `bfd --type f --no-ignore file_.*\.log$ tree` (sorted stdout) — output SHA-256
`0a5670dd3704fa1d3161595953f85672b4ba6ed6f0e02971117c477427338d07` (identical for Blood and C+).

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 10.83 ms | 9.77 ms | 1.11x faster |
| Peak RSS | 4,000 KiB | 2,096 KiB | 0.52x |
| Binary size | 1,599,088 bytes | 137,216 bytes | 0.09x |

Measured on this Apple Silicon MacBook Pro (macOS arm64), median of 41 end-to-end process runs (host was sharing CPU with other builds, so sub-millisecond work differences are noise-dominated).
