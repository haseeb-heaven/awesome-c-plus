# ctools — drop-in PATH shims and aliases in Modern C+ (port of Blood blood-tools 0.2.1)

ctools is a Modern C+ reimplementation of Blood blood-tools 0.2.1. It generates shell shim scripts and interactive-shell aliases for the Blood CLI suite and keeps the same fallback contract as the original.

![ctools terminal session](../../docs/screenshots/ctools/session.png)

## Why C+

This port is written in Modern C+ (.cp entry point plus .hp modules) and is compared with its
Blood original on the same generated corpus: both binaries must produce the same SHA-256 output
before being timed. The original is [anomalyco/blood — apps/blood-tools](https://github.com/anomalyco/blood/tree/dev/apps/blood-tools),
release blood-tools 0.2.1 (the published macOS-arm64 binary used as the comparison baseline).

## Build and run

```sh
bash apps/ctools/build.sh             # macOS / Linux -> bin/ctools, dist/ctools-macos-arm64
apps/ctools/bin/ctools --version
```

Windows: `build.ps1` builds `bin/ctools.exe` with the C+ Windows SDK (not run on Windows here).

## Tests

```sh
python3 -m pytest tests/ctools -q
```

The suite builds the binary if needed and runs `tests/ctools/suite.py` (end-to-end CLI cases, stdout
bytes and exit codes) plus `tests/ctools/differential.py` — byte-for-byte comparison with the Blood
original when it is present at `~/.capy/work/blood-bin/blood-tools-0.2.1/blood-tools`.

## Benchmark

Digest-checked against Blood blood-tools 0.2.1 on the same corpus by
benchmarks/cli-ports/bench.py: both binaries write the same shim files and print the same
bytes before timing (see [benchmarks/ctools/results.md](../../benchmarks/ctools/results.md) and
the combined [benchmarks/cli-ports/results.md](../../benchmarks/cli-ports/results.md)).

| Binary | Bytes |
| --- | ---: |
| Blood blood-tools 0.2.1 (blood-tools) | 369,648 |
| C+ ctools | 282,824 (0.77x) |

Workload: blood-tools shim --all --dir <fresh dir> — five shim files (awk du fd jq rg) written
with identical contents, true for Blood and C+.

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 52.51 ms | 9.55 ms | 0.18x faster |
| Peak RSS | 2,256 KiB | 1,776 KiB | 0.79x |
| Binary size | 369,648 bytes | 282,824 bytes | 0.77x |

Measured on this Apple Silicon MacBook Pro (macOS arm64), median of 25 end-to-end process runs.
Shim scripts are built once into a pre-sized buffer and written with a single POSIX
open/write/fchmod pass.

## Commands

- `init <zsh|bash|fish> [--only list] [--all]` — prints an interactive-shell
  snippet aliasing drop-ins. Default set: `rg fd du`; `--all` adds `jq awk`.
  Tool aliases accept both standard and Blood names (`rg`/`bgrep`,
  `fd`/`bfd`, `du`/`bdu`, `jq`/`bjq`, `awk`/`bawk`).
- `shim [tool...] [--all] [--no-fallback] [--dir DIR]` — installs executable
  shim scripts in `DIR` (default `~/.blood/shims`). With no tool arguments
  and no `--all`, installs the default set. `--no-fallback` writes shims
  that exec the Blood binary directly.
- `unshim [tool...] [--all] [--dir DIR]` — removes selected shims.
- `status [--json] [--dir DIR] [--log FILE]` — prints tools, tiers,
  installation detection (Blood binary on `PATH`), shim presence, and
  fallback counts read from the shim log (default
  `~/.local/state/blood/shim-fallback.log`).
- `-h/--help`, `-V/--version`.

## Shim behavior

Generated shims match Blood 0.2.1:

- Search `PATH` for the Blood binary and the real system tool, skipping the
  shim directory and other shim scripts.
- Run the Blood tool; fall back to the system tool when the Blood binary is
  missing or exits 2 (`jq` also falls back on 3).
- Suppress Blood stderr when a fallback answers; otherwise replay it.
- Append `timestamp tool=... blood=... reason=missing|exit2|exit3` to
  `BLOOD_SHIM_LOG` (or the default log path) on fallback.
- `BLOOD_SHIM_OFF=1` bypasses the Blood binary and runs the real tool.
- Exit 127 with a clear message when neither binary can be found.

## Limits and hardening

- `status --json` escapes `"` and `\` (and control characters) in the `dir`
  and `log` paths so unusual directory names still produce valid JSON.
- Missing/empty shim directories (`--dir=` or no `HOME`) report
  `no shim dir; set HOME or pass --dir` and exit 2, matching Blood; `unshim`
  on a non-directory reports `Not a directory`.
- `shim` replaces an existing symlink at the target name instead of writing
  through it, and rejects paths that would overflow `PATH_MAX`.
- A stdout write failure (`blood-tools --help 1>&-`) exits 1 like Blood.

## C+ features exercised

- Multi-file layout: `ctools.cp` plus an embedded template header
  (`shim_template.hp`) generated from the upstream shell scripts.
- Managed `string` used to assemble generated scripts with placeholder
  substitution.
- C interop for `FILE*`, `fwrite`, `stat`, `chmod`, `realpath`, `mkdir`,
  `access`, and `unlink`.
- Explicit nullable pointers (`nullptr`) and checked I/O return values under
  C+ diagnostics.

Measured results: 81 end-to-end tests pass (including generated-shim
fallback paths), 26/26 differential cases match Blood 0.2.1, line coverage
is 508/508 (100.00%), and `leaks --atExit` reports 0 leaked bytes.
